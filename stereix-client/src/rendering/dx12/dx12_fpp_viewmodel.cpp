#include "rendering/dx12/dx12_fpp_viewmodel.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/logger.h"
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <vector>
#include <cmath>
#include <cstring>
#include <algorithm>

using namespace DirectX;

namespace vrinject {

namespace {

struct ViewmodelVertex {
    float pos[3];
    float normal[3];
    float color[4];
};

struct alignas(4) ViewmodelRootConstants {
    XMFLOAT4X4 mvp;       // 16 DWORDs
    XMFLOAT4X4 modelRot;  // 16 DWORDs
    float      tint[4];   // 4 DWORDs
    float      handRig[4];// 4 DWORDs (x=trigger, y=grip, z=thumb, w=handSide -1/0/+1)
};

const char* kViewmodelHlsl = R"(
cbuffer Constants : register(b0) {
    float4x4 gMvp;
    float4x4 gModel;
    float4   gTint;
    float4   gHandRig;
};

struct VSIn {
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float4 col    : COLOR;
};

struct VSOut {
    float4 svPos  : SV_Position;
    float3 nrmW   : TEXCOORD0;
    float3 viewV  : TEXCOORD1;
    float4 col    : COLOR;
};

void RotateYZ(inout float3 p, inout float3 n, float3 pivot, float ang) {
    float s = sin(ang);
    float c = cos(ang);
    float dy = p.y - pivot.y;
    float dz = p.z - pivot.z;
    p.y = pivot.y + dy * c + dz * s;
    p.z = pivot.z - dy * s + dz * c;
    float ny = n.y * c + n.z * s;
    float nz = -n.y * s + n.z * c;
    n.y = ny;
    n.z = nz;
}

VSOut VSMain(VSIn i) {
    float3 p = i.pos;
    float3 n = i.normal;

    if (abs(gHandRig.w) > 0.5f) {
        float side = gHandRig.w; // -1 = left, +1 = right
        float inwardX = p.x * (-side);

        // Index finger curl driven by analog trigger (0..1)
        float wIndex = (1.0f - smoothstep(-0.042f, -0.022f, p.z)) *
                       smoothstep(-0.015f, -0.002f, p.y) *
                       (1.0f - smoothstep(0.014f, 0.026f, abs(p.x)));
        float distBoost = 1.0f + 0.65f * (1.0f - smoothstep(-0.095f, -0.060f, p.z));
        float angIndex = saturate(gHandRig.x) * 1.15f * wIndex * distBoost;
        if (angIndex > 0.001f) {
            RotateYZ(p, n, float3(0.0f, 0.006f, -0.030f), angIndex);
        }

        // Middle/Ring/Pinky curl driven by analog grip (0..1)
        float wGrip = (1.0f - smoothstep(-0.036f, -0.015f, p.z)) *
                      (1.0f - smoothstep(-0.014f, -0.004f, p.y));
        float angGrip = saturate(gHandRig.y) * 0.88f * wGrip;
        if (angGrip > 0.001f) {
            RotateYZ(p, n, float3(-side * 0.016f, -0.014f, -0.026f), angGrip);
        }

        // Thumb opposition curl driven by thumbstick/face touch (0..1)
        float wThumb = smoothstep(0.006f, 0.020f, p.y) *
                       smoothstep(0.014f, 0.028f, inwardX) *
                       (1.0f - smoothstep(-0.008f, 0.024f, p.z));
        float angThumb = saturate(gHandRig.z) * 0.78f * wThumb;
        if (angThumb > 0.001f) {
            float3 tPivot = float3(-side * 0.020f, 0.020f, -0.014f);
            float ts = sin(angThumb);
            float tc = cos(angThumb);
            float dx = p.x - tPivot.x;
            float dy = p.y - tPivot.y;
            float signX = -side;
            p.x = tPivot.x + dx * tc + dy * ts * (-signX);
            p.y = tPivot.y - dx * ts * (-signX) + dy * tc;
            n.y -= ts * 0.35f;
        }
        n = normalize(n);
    }

    VSOut o;
    o.svPos = mul(float4(p, 1.0f), gMvp);
    o.nrmW  = mul(float4(n, 0.0f), gModel).xyz;
    o.viewV = normalize(-mul(float4(p, 1.0f), gModel).xyz);
    o.col   = i.col;
    return o;
}

float4 PSMain(VSOut i) : SV_Target {
    float3 N = normalize(i.nrmW);
    float3 V = normalize(i.viewV);
    float3 keyDir = normalize(float3(0.35f, 0.85f, 0.40f));
    float3 fillDir = normalize(float3(-0.6f, 0.2f, -0.5f));

    float keyDiff = saturate(dot(N, keyDir)) * 0.72f;
    float fillDiff = saturate(dot(N, fillDir)) * 0.25f;
    float amb = 0.26f;

    float3 H = normalize(keyDir + V);
    float specPower = (i.col.a > 0.85f) ? 48.0f : 14.0f;
    float specStrength = (i.col.a > 0.85f) ? 0.65f : 0.14f;
    float spec = pow(saturate(dot(N, H)), specPower) * specStrength;

    float fresnel = pow(1.0f - saturate(dot(N, V)), 3.0f) * 0.16f;
    float3 lit = i.col.rgb * (amb + keyDiff + fillDiff) + float3(spec + fresnel, spec + fresnel * 0.9f, spec + fresnel * 0.85f);
    if (i.col.a > 0.95f) {
        lit += i.col.rgb * 0.55f;
    }
    lit *= gTint.rgb;
    return float4(saturate(lit), 1.0f);
}

float4 PSBeamMain(VSOut i) : SV_Target {
    float fade = saturate(i.col.a);
    fade *= fade;
    return float4(i.col.rgb * gTint.rgb, fade * gTint.a);
}
)";

void AppendTaperedFadeBeam(
    std::vector<ViewmodelVertex>& verts,
    std::vector<uint32_t>& indices,
    XMFLOAT4 rgba)
{
    constexpr int kSegments = 8;
    auto appendPlane = [&](bool horizontal) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        const XMFLOAT3 n = horizontal ? XMFLOAT3{0.0f, 1.0f, 0.0f} : XMFLOAT3{1.0f, 0.0f, 0.0f};
        for (int s = 0; s <= kSegments; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(kSegments);
            const float z = -t;
            const float r = 1.0f - 0.65f * t;
            const float a = rgba.w * (1.0f - t);
            const XMFLOAT3 p0 = horizontal ? XMFLOAT3{-r, 0.0f, z} : XMFLOAT3{0.0f, -r, z};
            const XMFLOAT3 p1 = horizontal ? XMFLOAT3{ r, 0.0f, z} : XMFLOAT3{0.0f,  r, z};
            verts.push_back({ {p0.x, p0.y, p0.z}, {n.x, n.y, n.z}, {rgba.x, rgba.y, rgba.z, a} });
            verts.push_back({ {p1.x, p1.y, p1.z}, {n.x, n.y, n.z}, {rgba.x, rgba.y, rgba.z, a} });
        }
        for (int s = 0; s < kSegments; ++s) {
            const uint32_t i0 = base + static_cast<uint32_t>(s * 2);
            indices.push_back(i0 + 0); indices.push_back(i0 + 1); indices.push_back(i0 + 3);
            indices.push_back(i0 + 0); indices.push_back(i0 + 3); indices.push_back(i0 + 2);
        }
    };
    appendPlane(true);
    appendPlane(false);
}

void AppendOrientedBox(
    std::vector<ViewmodelVertex>& verts,
    std::vector<uint32_t>& indices,
    XMFLOAT3 center,
    XMFLOAT3 halfExt,
    XMFLOAT3 eulerRad,
    XMFLOAT4 rgba)
{
    XMMATRIX rot = XMMatrixRotationRollPitchYaw(eulerRad.x, eulerRad.y, eulerRad.z);
    XMMATRIX xf = XMMatrixScaling(halfExt.x, halfExt.y, halfExt.z) * rot * XMMatrixTranslation(center.x, center.y, center.z);

    struct FaceDef { XMFLOAT3 n; XMFLOAT3 corners[4]; };
    static const FaceDef faces[6] = {
        { { 0, 0,  1}, { {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1} } },
        { { 0, 0, -1}, { { 1,-1,-1}, {-1,-1,-1}, {-1, 1,-1}, { 1, 1,-1} } },
        { { 1, 0,  0}, { { 1,-1, 1}, { 1,-1,-1}, { 1, 1,-1}, { 1, 1, 1} } },
        { {-1, 0,  0}, { {-1,-1,-1}, {-1,-1, 1}, {-1, 1, 1}, {-1, 1,-1} } },
        { { 0, 1,  0}, { {-1, 1, 1}, { 1, 1, 1}, { 1, 1,-1}, {-1, 1,-1} } },
        { { 0,-1,  0}, { {-1,-1,-1}, { 1,-1,-1}, { 1,-1, 1}, {-1,-1, 1} } }
    };

    for (const auto& f : faces) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        XMVECTOR wn = XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&f.n), rot));
        XMFLOAT3 wnf{};
        XMStoreFloat3(&wnf, wn);
        for (int c = 0; c < 4; ++c) {
            XMVECTOR wp = XMVector3TransformCoord(XMLoadFloat3(&f.corners[c]), xf);
            XMFLOAT3 wpf{};
            XMStoreFloat3(&wpf, wp);
            verts.push_back({ {wpf.x, wpf.y, wpf.z}, {wnf.x, wnf.y, wnf.z}, {rgba.x, rgba.y, rgba.z, rgba.w} });
        }
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    }
}

XMMATRIX BuildProjectionFromTan(const StereixFovTangents& f, float zn, float zf) {
    const float l = f.tanLeft * zn;
    const float r = f.tanRight * zn;
    const float b = f.tanDown * zn;
    const float t = f.tanUp * zn;
    if (std::fabs(r - l) < 1e-4f || std::fabs(t - b) < 1e-4f) {
        return XMMatrixPerspectiveFovRH(XMConvertToRadians(90.0f), 1.0f, zn, zf);
    }
    return XMMatrixPerspectiveOffCenterRH(l, r, b, t, zn, zf);
}

XMMATRIX MatrixFromPose(const StereixPose6DOF& p) {
    XMVECTOR q = XMVector4Normalize(XMVectorSet(p.qx, p.qy, p.qz, p.qw));
    return XMMatrixRotationQuaternion(q) * XMMatrixTranslation(p.px, p.py, p.pz);
}

} // namespace

DX12FppViewmodelRenderer::~DX12FppViewmodelRenderer() {
    Shutdown();
}

void DX12FppViewmodelRenderer::Shutdown() {
    if (m_depthStencil) {
        Dx12DescriptorTracker::Get().UnmarkInternalDepthResource(m_depthStencil.Get());
    }
    m_indexBuffer.Reset();
    m_vertexBuffer.Reset();
    m_depthStencil.Reset();
    m_dsvHeap.Reset();
    m_rtvHeap.Reset();
    m_pso.Reset();
    m_beamPso.Reset();
    m_rootSig.Reset();
    m_rtvFormat = DXGI_FORMAT_UNKNOWN;
    m_dsvWidth = 0;
    m_dsvHeight = 0;
    m_initialized = false;
}

bool DX12FppViewmodelRenderer::Initialize(ID3D12Device* device, DXGI_FORMAT rtvFormat) {
    if (!device) return false;
    if (m_initialized && m_rtvFormat == rtvFormat) return true;

    if (!m_rtvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 2;
        if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_rtvHeap)))) return false;
        m_rtvInc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }
    if (!m_dsvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hd.NumDescriptors = 1;
        if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_dsvHeap)))) return false;
    }

    if (!EnsurePipelineForFormat(device, rtvFormat)) return false;
    if (!BuildGeometry(device)) return false;

    m_initialized = true;
    LOG_INFO("[FPV] DX12FppViewmodelRenderer initialized (fmt=%d, leftTris=%u, rightTris=%u, menuLeftTris=%u, menuRightTris=%u).",
             static_cast<int>(rtvFormat),
             m_leftIndexCount / 3, m_rightIndexCount / 3,
             m_menuLeftIndexCount / 3, m_menuRightIndexCount / 3);
    return true;
}

bool DX12FppViewmodelRenderer::EnsurePipelineForFormat(ID3D12Device* device, DXGI_FORMAT rtvFormat) {
    if (m_pso && m_beamPso && m_rootSig && m_rtvFormat == rtvFormat) return true;

    if (!m_rootSig) {
        D3D12_ROOT_PARAMETER param{};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        param.Constants.ShaderRegister = 0;
        param.Constants.Num32BitValues = sizeof(ViewmodelRootConstants) / 4;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = 1;
        rsDesc.pParameters = &param;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        Microsoft::WRL::ComPtr<ID3DBlob> sigBlob, errBlob;
        if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob))) {
            LOG_WARN("[FPV] DX12FppViewmodelRenderer: D3D12SerializeRootSignature failed.");
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&m_rootSig)))) {
            LOG_WARN("[FPV] DX12FppViewmodelRenderer: CreateRootSignature failed.");
            return false;
        }
    }

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
    if (FAILED(D3DCompile(kViewmodelHlsl, std::strlen(kViewmodelHlsl), nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob))) {
        LOG_WARN("[FPV] DX12FppViewmodelRenderer: VSMain D3DCompile failed: %s",
                 errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
        return false;
    }
    if (FAILED(D3DCompile(kViewmodelHlsl, std::strlen(kViewmodelHlsl), nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &psBlob, &errBlob))) {
        LOG_WARN("[FPV] DX12FppViewmodelRenderer: PSMain D3DCompile failed: %s",
                 errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
        return false;
    }

    D3D12_INPUT_ELEMENT_DESC il[3] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = m_rootSig.Get();
    psoDesc.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    psoDesc.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    psoDesc.InputLayout = { il, 3 };
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.SampleDesc.Count = 1;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = rtvFormat;
    psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;

    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    psoDesc.RasterizerState.FrontCounterClockwise = TRUE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;

    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    psoDesc.DepthStencilState.DepthEnable = TRUE;
    psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    if (FAILED(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&m_pso)))) {
        LOG_WARN("[FPV] DX12FppViewmodelRenderer: CreateGraphicsPipelineState failed (rtvFmt=%d).", static_cast<int>(rtvFormat));
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> psBeamBlob;
    if (FAILED(D3DCompile(kViewmodelHlsl, std::strlen(kViewmodelHlsl), nullptr, nullptr, nullptr, "PSBeamMain", "ps_5_0", 0, 0, &psBeamBlob, &errBlob))) {
        LOG_WARN("[FPV] DX12FppViewmodelRenderer: PSBeamMain D3DCompile failed: %s",
                 errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
        return false;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC beamPsoDesc = psoDesc;
    beamPsoDesc.PS = { psBeamBlob->GetBufferPointer(), psBeamBlob->GetBufferSize() };
    beamPsoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    beamPsoDesc.DepthStencilState.DepthEnable = TRUE;
    beamPsoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    beamPsoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    auto& rtBlend = beamPsoDesc.BlendState.RenderTarget[0];
    rtBlend.BlendEnable = TRUE;
    rtBlend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    rtBlend.DestBlend = D3D12_BLEND_ONE;
    rtBlend.BlendOp = D3D12_BLEND_OP_ADD;
    rtBlend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    rtBlend.DestBlendAlpha = D3D12_BLEND_ONE;
    rtBlend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    rtBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateGraphicsPipelineState(&beamPsoDesc, IID_PPV_ARGS(&m_beamPso)))) {
        LOG_WARN("[FPV] DX12FppViewmodelRenderer: CreateGraphicsPipelineState(beam) failed (rtvFmt=%d).", static_cast<int>(rtvFormat));
        return false;
    }
    m_rtvFormat = rtvFormat;
    return true;
}

bool DX12FppViewmodelRenderer::EnsureDepthStencil(ID3D12Device* device, UINT width, UINT height) {
    if (m_depthStencil && m_dsvWidth == width && m_dsvHeight == height) return true;
    if (m_depthStencil) {
        Dx12DescriptorTracker::Get().UnmarkInternalDepthResource(m_depthStencil.Get());
    }
    m_depthStencil.Reset();

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.SampleDesc.Count = 1;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE cv{};
    cv.Format = DXGI_FORMAT_D32_FLOAT;
    cv.DepthStencil.Depth = 1.0f;

    if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&m_depthStencil)))) {
        return false;
    }
    Dx12DescriptorTracker::Get().MarkInternalDepthResource(m_depthStencil.Get());
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = DXGI_FORMAT_D32_FLOAT;
    dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(m_depthStencil.Get(), &dsv, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
    m_dsvWidth = width;
    m_dsvHeight = height;
    return true;
}

bool DX12FppViewmodelRenderer::BuildGeometry(ID3D12Device* device) {
    if (m_vertexBuffer && m_indexBuffer) return true;

    std::vector<ViewmodelVertex> verts;
    std::vector<uint32_t> indices;

    const XMFLOAT4 kSkin(0.62f, 0.45f, 0.35f, 0.25f);
    const XMFLOAT4 kArmorDark(0.14f, 0.14f, 0.16f, 0.45f);
    const XMFLOAT4 kCrimsonCord(0.42f, 0.09f, 0.08f, 0.35f);
    const XMFLOAT4 kGoldAccent(0.68f, 0.52f, 0.22f, 0.92f);
    const XMFLOAT4 kBladeSteel(0.66f, 0.70f, 0.75f, 0.96f);
    const XMFLOAT4 kBladeEdge(0.88f, 0.92f, 0.96f, 0.99f);
    const XMFLOAT4 kTsukaWrap(0.11f, 0.10f, 0.12f, 0.30f);

    // ── LEFT ARM + SAMURAI GAUNTLET (local hand origin = palm/knuckles) ────────
    m_leftIndexStart = 0;
    AppendOrientedBox(verts, indices, { 0.00f, -0.02f,  0.14f }, { 0.036f, 0.034f, 0.105f }, { -0.08f, 0.0f, 0.0f }, kArmorDark);
    AppendOrientedBox(verts, indices, { 0.00f, -0.01f,  0.11f }, { 0.039f, 0.012f, 0.055f }, { -0.08f, 0.0f, 0.0f }, kCrimsonCord);
    AppendOrientedBox(verts, indices, { 0.00f,  0.002f, 0.05f }, { 0.034f, 0.016f, 0.045f }, { 0.0f, 0.0f, 0.0f }, kGoldAccent);
    AppendOrientedBox(verts, indices, { 0.00f,  0.00f,  0.00f }, { 0.035f, 0.016f, 0.040f }, { 0.05f, 0.0f, 0.0f }, kSkin);
    // Thumb + 4 relaxed fingers
    AppendOrientedBox(verts, indices, { 0.038f, 0.005f, -0.022f }, { 0.012f, 0.012f, 0.026f }, { 0.15f, -0.35f, 0.0f }, kSkin);
    for (int f = 0; f < 4; ++f) {
        float fx = -0.024f + f * 0.016f;
        AppendOrientedBox(verts, indices, { fx, -0.005f, -0.052f }, { 0.007f, 0.008f, 0.024f }, { -0.35f, 0.0f, 0.0f }, kSkin);
    }
    m_leftIndexCount = static_cast<uint32_t>(indices.size()) - m_leftIndexStart;

    // ── RIGHT ARM + HAND + KATANA (local hand origin = tsuka grip) ────────────
    m_rightIndexStart = static_cast<uint32_t>(indices.size());
    AppendOrientedBox(verts, indices, { 0.00f, -0.02f,  0.14f }, { 0.036f, 0.034f, 0.105f }, { -0.08f, 0.0f, 0.0f }, kArmorDark);
    AppendOrientedBox(verts, indices, { 0.00f, -0.01f,  0.11f }, { 0.039f, 0.012f, 0.055f }, { -0.08f, 0.0f, 0.0f }, kCrimsonCord);
    AppendOrientedBox(verts, indices, { 0.00f,  0.00f,  0.00f }, { 0.034f, 0.020f, 0.036f }, { 0.0f, 0.0f, 0.0f }, kSkin);
    // Gripping knuckles
    AppendOrientedBox(verts, indices, { -0.024f, 0.012f, -0.016f }, { 0.014f, 0.014f, 0.030f }, { 0.0f, 0.0f, 0.35f }, kSkin);
    // Tsuka hilt
    AppendOrientedBox(verts, indices, { 0.00f, 0.010f, 0.025f }, { 0.013f, 0.017f, 0.125f }, { -0.58f, 0.0f, 0.0f }, kTsukaWrap);
    AppendOrientedBox(verts, indices, { 0.00f, -0.052f, 0.130f }, { 0.015f, 0.018f, 0.010f }, { -0.58f, 0.0f, 0.0f }, kGoldAccent);
    // Tsuba circular handguard
    AppendOrientedBox(verts, indices, { 0.00f, 0.072f, -0.068f }, { 0.038f, 0.038f, 0.006f }, { -0.58f, 0.0f, 0.0f }, kGoldAccent);
    // Curved Nagasa katana blade segmented forward-upward
    for (int s = 0; s < 5; ++s) {
        const float t = static_cast<float>(s);
        const float pitch = -0.58f + t * 0.035f;
        const float zPos = -0.140f - t * 0.112f;
        const float yPos =  0.120f + t * 0.078f;
        const float taperW = 0.011f - t * 0.0012f;
        AppendOrientedBox(verts, indices, { 0.00f, yPos, zPos }, { 0.0032f, taperW, 0.060f }, { pitch, 0.0f, 0.0f }, kBladeSteel);
        AppendOrientedBox(verts, indices, { 0.00f, yPos + taperW * 0.45f, zPos }, { 0.0016f, 0.0035f, 0.060f }, { pitch, 0.0f, 0.0f }, kBladeEdge);
    }
    m_rightIndexCount = static_cast<uint32_t>(indices.size()) - m_rightIndexStart;

    // ── MUSASHI ARTICULATED POINTING VR HANDS (Left bare+kimono, Right Oni dragon gauntlet) ──
    auto appendMusashiHand = [&](const MusashiPackedVertex* packedVerts, size_t vertCount,
                                 const uint16_t* packedIndices, size_t indexCount,
                                 uint32_t& outStart, uint32_t& outCount) {
        const uint32_t baseVert = static_cast<uint32_t>(verts.size());
        outStart = static_cast<uint32_t>(indices.size());
        verts.reserve(verts.size() + vertCount);
        indices.reserve(indices.size() + indexCount);
        for (size_t i = 0; i < vertCount; ++i) {
            const auto& pv = packedVerts[i];
            verts.push_back({
                { static_cast<float>(pv.px) * 0.0001f, static_cast<float>(pv.py) * 0.0001f, static_cast<float>(pv.pz) * 0.0001f },
                { static_cast<float>(pv.nx) / 127.0f, static_cast<float>(pv.ny) / 127.0f, static_cast<float>(pv.nz) / 127.0f },
                { static_cast<float>(pv.r) / 255.0f,  static_cast<float>(pv.g) / 255.0f,  static_cast<float>(pv.b) / 255.0f, static_cast<float>(pv.a) / 255.0f }
            });
        }
        for (size_t i = 0; i < indexCount; ++i) {
            indices.push_back(baseVert + static_cast<uint32_t>(packedIndices[i]));
        }
        outCount = static_cast<uint32_t>(indices.size()) - outStart;
    };

    appendMusashiHand(
        kMusashiLeftVerts, sizeof(kMusashiLeftVerts) / sizeof(kMusashiLeftVerts[0]),
        kMusashiLeftIndices, sizeof(kMusashiLeftIndices) / sizeof(kMusashiLeftIndices[0]),
        m_menuLeftIndexStart, m_menuLeftIndexCount);
    appendMusashiHand(
        kMusashiRightVerts, sizeof(kMusashiRightVerts) / sizeof(kMusashiRightVerts[0]),
        kMusashiRightIndices, sizeof(kMusashiRightIndices) / sizeof(kMusashiRightIndices[0]),
        m_menuRightIndexStart, m_menuRightIndexCount);

    // ── UNIT LASER BEAM & RETICLE DOT PRIMITIVES (short tapered fade beam from fingertip) ──
    m_beamCoreIndexStart = static_cast<uint32_t>(indices.size());
    AppendTaperedFadeBeam(verts, indices, { 0.94f, 0.97f, 1.00f, 0.92f });
    m_beamCoreIndexCount = static_cast<uint32_t>(indices.size()) - m_beamCoreIndexStart;

    m_beamHaloIndexStart = static_cast<uint32_t>(indices.size());
    AppendTaperedFadeBeam(verts, indices, { 0.28f, 0.68f, 1.00f, 0.45f });
    m_beamHaloIndexCount = static_cast<uint32_t>(indices.size()) - m_beamHaloIndexStart;

    m_beamDotIndexStart = static_cast<uint32_t>(indices.size());
    AppendOrientedBox(verts, indices, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, { 1.00f, 0.92f, 0.68f, 0.90f });
    AppendOrientedBox(verts, indices, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, { 0.785398f, 0.785398f, 0.0f }, { 1.00f, 0.92f, 0.68f, 0.90f });
    m_beamDotIndexCount = static_cast<uint32_t>(indices.size()) - m_beamDotIndexStart;

    D3D12_HEAP_PROPERTIES up{};
    up.Type = D3D12_HEAP_TYPE_UPLOAD;
    const UINT vbBytes = static_cast<UINT>(verts.size() * sizeof(ViewmodelVertex));
    const UINT ibBytes = static_cast<UINT>(indices.size() * sizeof(uint32_t));

    D3D12_RESOURCE_DESC vd{};
    vd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    vd.Width = vbBytes;
    vd.Height = 1; vd.DepthOrArraySize = 1; vd.MipLevels = 1; vd.SampleDesc.Count = 1;
    vd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &vd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_vertexBuffer)))) {
        return false;
    }
    void* mapped = nullptr;
    if (FAILED(m_vertexBuffer->Map(0, nullptr, &mapped)) || !mapped) return false;
    std::memcpy(mapped, verts.data(), vbBytes);
    m_vertexBuffer->Unmap(0, nullptr);
    m_vbView = { m_vertexBuffer->GetGPUVirtualAddress(), vbBytes, sizeof(ViewmodelVertex) };

    D3D12_RESOURCE_DESC id{};
    id = vd;
    id.Width = ibBytes;
    if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &id, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_indexBuffer)))) {
        return false;
    }
    if (FAILED(m_indexBuffer->Map(0, nullptr, &mapped)) || !mapped) return false;
    std::memcpy(mapped, indices.data(), ibBytes);
    m_indexBuffer->Unmap(0, nullptr);
    m_ibView = { m_indexBuffer->GetGPUVirtualAddress(), ibBytes, DXGI_FORMAT_R32_UINT };

    return true;
}

bool DX12FppViewmodelRenderer::Render(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12Resource* leftEye,
    ID3D12Resource* rightEye,
    const VrFramePosePacket& posePacket,
    float timeSeconds,
    bool authorized,
    ViewmodelRenderMode mode,
    const MenuHandBeams* menuBeams,
    const HandRigVisualFrame* handRigOverride)
{
    if (!authorized || !device || !cmdList || !leftEye || !rightEye) return false;
    if (!posePacket.trackingValid || (posePacket.rawHeadPose.validFlags & 3u) != 3u) return false;
    auto isValidFov = [](const StereixFovTangents& f) {
        return std::isfinite(f.tanLeft) && std::isfinite(f.tanRight) &&
               std::isfinite(f.tanDown) && std::isfinite(f.tanUp) &&
               (f.tanRight > f.tanLeft + 0.05f) && (f.tanUp > f.tanDown + 0.05f);
    };
    if (!isValidFov(posePacket.eyeFovTan[0]) || !isValidFov(posePacket.eyeFovTan[1])) return false;

    const bool calHeadValid = (posePacket.calibratedHeadPose.validFlags & 3u) == 3u;
    const XMMATRIX headWorld = MatrixFromPose(posePacket.rawHeadPose);
    const XMMATRIX headInv = XMMatrixInverse(nullptr, headWorld);
    const XMMATRIX calHeadWorld = MatrixFromPose(calHeadValid ? posePacket.calibratedHeadPose : posePacket.rawHeadPose);
    const XMMATRIX calHeadInv = XMMatrixInverse(nullptr, calHeadWorld);

    bool hasLeftPose = false;
    bool hasRightPose = false;
    XMMATRIX leftModel = XMMatrixIdentity();
    XMMATRIX rightModel = XMMatrixIdentity();

    if (mode == ViewmodelRenderMode::MenuHands) {
        auto pickHandPose = [&](uint32_t idx, const VrHandPoseState& hand, StereixPose6DOF& outPose) -> bool {
            if (handRigOverride && handRigOverride->enabled) {
                const auto& hv = handRigOverride->hands[idx];
                if (!hv.visible || hv.alpha <= 0.05f) return false;
                if ((hv.rigPose.validFlags & 3u) == 3u) {
                    outPose = hv.rigPose;
                    return true;
                }
            }
            if (!hand.isTracked) return false;
            if ((hand.aimPose.validFlags & 3u) == 3u) {
                outPose = hand.aimPose;
                return true;
            }
            if ((hand.gripPose.validFlags & 3u) == 3u) {
                outPose = hand.gripPose;
                return true;
            }
            return false;
        };
        StereixPose6DOF lPose{}, rPose{};
        if (pickHandPose(0u, posePacket.hands[0], lPose)) {
            leftModel = MatrixFromPose(lPose) * calHeadInv;
            hasLeftPose = true;
        }
        if (pickHandPose(1u, posePacket.hands[1], rPose)) {
            rightModel = MatrixFromPose(rPose) * calHeadInv;
            hasRightPose = true;
        }
        if (!hasLeftPose && !hasRightPose) {
            return false;
        }
    } else {
        const float swayY = std::sin(timeSeconds * 1.9f) * 0.0045f;
        const float swayX = std::cos(timeSeconds * 1.1f) * 0.0030f;

        leftModel =
            XMMatrixRotationRollPitchYaw(0.18f, 0.25f, -0.14f) *
            XMMatrixTranslation(-0.22f + swayX, -0.22f + swayY, -0.44f);
        if (posePacket.hands[0].isTracked && (posePacket.hands[0].gripPose.validFlags & 3u) == 3u) {
            leftModel = MatrixFromPose(posePacket.hands[0].gripPose) * calHeadInv;
        }

        rightModel =
            XMMatrixRotationRollPitchYaw(0.08f, -0.28f, 0.16f) *
            XMMatrixTranslation(0.20f - swayX, -0.23f + swayY, -0.41f);
        if (posePacket.hands[1].isTracked && (posePacket.hands[1].gripPose.validFlags & 3u) == 3u) {
            rightModel = MatrixFromPose(posePacket.hands[1].gripPose) * calHeadInv;
        }
        hasLeftPose = true;
        hasRightPose = true;
    }

    D3D12_RESOURCE_DESC eyeDesc{};
    if (!dx12_seh::SafeGetResourceDesc(leftEye, eyeDesc)) return false;
    DXGI_FORMAT fmt = eyeDesc.Format;
    if (fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    else if (fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    else if (fmt == DXGI_FORMAT_R10G10B10A2_TYPELESS) fmt = DXGI_FORMAT_R10G10B10A2_UNORM;
    else if (fmt == DXGI_FORMAT_R16G16B16A16_TYPELESS) fmt = DXGI_FORMAT_R16G16B16A16_FLOAT;

    if (!Initialize(device, fmt)) return false;
    if (!EnsureDepthStencil(device, static_cast<UINT>(eyeDesc.Width), eyeDesc.Height)) return false;

    const uint32_t leftStart = (mode == ViewmodelRenderMode::MenuHands) ? m_menuLeftIndexStart : m_leftIndexStart;
    const uint32_t leftCount = (mode == ViewmodelRenderMode::MenuHands) ? m_menuLeftIndexCount : m_leftIndexCount;
    const uint32_t rightStart = (mode == ViewmodelRenderMode::MenuHands) ? m_menuRightIndexStart : m_rightIndexStart;
    const uint32_t rightCount = (mode == ViewmodelRenderMode::MenuHands) ? m_menuRightIndexCount : m_rightIndexCount;
    const bool drawLeft = hasLeftPose && (leftCount > 0u);
    const bool drawRight = hasRightPose && (rightCount > 0u);
    if (!drawLeft && !drawRight) {
        return false;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvL = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE rtvR = rtvL;
    rtvR.ptr += m_rtvInc;
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = fmt;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(leftEye, &rtvDesc, rtvL);
    device->CreateRenderTargetView(rightEye, &rtvDesc, rtvR);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

    const UINT w = static_cast<UINT>(eyeDesc.Width);
    const UINT h = eyeDesc.Height;
    D3D12_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f };
    D3D12_RECT scissor{ 0, 0, static_cast<LONG>(w), static_cast<LONG>(h) };

    ID3D12Resource* eyes[2] = { leftEye, rightEye };
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2] = { rtvL, rtvR };

    for (int eye = 0; eye < 2; ++eye) {
        D3D12_RESOURCE_BARRIER toRtv{};
        toRtv.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toRtv.Transition.pResource = eyes[eye];
        toRtv.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        toRtv.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toRtv.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList->ResourceBarrier(1, &toRtv);

        cmdList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        cmdList->OMSetRenderTargets(1, &rtvs[eye], FALSE, &dsv);
        cmdList->RSSetViewports(1, &vp);
        cmdList->RSSetScissorRects(1, &scissor);
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetPipelineState(m_pso.Get());
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &m_vbView);
        cmdList->IASetIndexBuffer(&m_ibView);

        // Compute per-eye view matrix strictly in head-local space (zero double head translation/rotation)
        const XMMATRIX eyeInHead = MatrixFromPose(posePacket.rawEyePose[eye]) * headInv;
        XMMATRIX eyeView = XMMatrixInverse(nullptr, eyeInHead);
        if (!posePacket.trackingValid) {
            const float halfIpd = (eye == 0) ? -0.032f : 0.032f;
            eyeView = XMMatrixTranslation(-halfIpd, 0.0f, 0.0f);
        }
        const XMMATRIX eyeProj = BuildProjectionFromTan(posePacket.eyeFovTan[eye], 0.03f, 6.0f);
        const XMMATRIX vpMat = eyeView * eyeProj;

        auto drawLimb = [&](const XMMATRIX& model, uint32_t idxStart, uint32_t idxCount,
                            float trig, float grip, float thumb, float handSide, uint32_t handIdx) {
            ViewmodelRootConstants rc{};
            XMStoreFloat4x4(&rc.mvp, XMMatrixTranspose(model * vpMat));
            XMStoreFloat4x4(&rc.modelRot, XMMatrixTranspose(model));
            if (handRigOverride && handRigOverride->enabled && handIdx < 2u) {
                const auto& hv = handRigOverride->hands[handIdx];
                rc.tint[0] = hv.tintRgb[0];
                rc.tint[1] = hv.tintRgb[1];
                rc.tint[2] = hv.tintRgb[2];
                rc.tint[3] = (std::min)(1.0f, (std::max)(0.0f, hv.alpha));
            } else {
                rc.tint[0] = 0.88f; rc.tint[1] = 0.90f; rc.tint[2] = 0.92f; rc.tint[3] = 1.0f;
            }
            rc.handRig[0] = trig; rc.handRig[1] = grip; rc.handRig[2] = thumb; rc.handRig[3] = handSide;
            cmdList->SetGraphicsRoot32BitConstants(0, sizeof(ViewmodelRootConstants) / 4, &rc, 0);
            cmdList->DrawIndexedInstanced(idxCount, 1, idxStart, 0, 0);
        };

        static float s_smoothRig[2][3] = { {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f} };
        if (eye == 0) {
            constexpr float kRigAlpha = 0.35f;
            for (int h = 0; h < 2; ++h) {
                const bool useRigOv = (handRigOverride && handRigOverride->enabled && handRigOverride->hands[h].visible);
                const float tgt[3] = {
                    useRigOv ? handRigOverride->hands[h].triggerCurl : posePacket.hands[h].trigger,
                    useRigOv ? handRigOverride->hands[h].gripCurl    : posePacket.hands[h].grip,
                    useRigOv ? handRigOverride->hands[h].thumbCurl   : posePacket.hands[h].thumb
                };
                for (int c = 0; c < 3; ++c) {
                    const float v = std::isfinite(tgt[c]) ? (std::min)(1.0f, (std::max)(0.0f, tgt[c])) : 0.0f;
                    s_smoothRig[h][c] += (v - s_smoothRig[h][c]) * kRigAlpha;
                }
            }
        }

        const float rigSideL = (mode == ViewmodelRenderMode::MenuHands) ? -1.0f : 0.0f;
        const float rigSideR = (mode == ViewmodelRenderMode::MenuHands) ?  1.0f : 0.0f;
        if (drawLeft) {
            drawLimb(leftModel, leftStart, leftCount,
                     s_smoothRig[0][0], s_smoothRig[0][1], s_smoothRig[0][2], rigSideL, 0u);
        }
        if (drawRight) {
            drawLimb(rightModel, rightStart, rightCount,
                     s_smoothRig[1][0], s_smoothRig[1][1], s_smoothRig[1][2], rigSideR, 1u);
        }

        if (mode == ViewmodelRenderMode::MenuHands && menuBeams && m_beamPso &&
            m_beamCoreIndexCount > 0u && m_beamHaloIndexCount > 0u && m_beamDotIndexCount > 0u) {
            cmdList->SetPipelineState(m_beamPso.Get());

            auto drawBeam = [&](const MenuHandBeamDesc& b) {
                if (!b.active || !b.isPrimaryPointer) return;
                const XMVECTOR A = XMVectorSet(b.origin[0], b.origin[1], b.origin[2], 1.0f);
                const XMVECTOR B = XMVectorSet(b.hit[0], b.hit[1], b.hit[2], 1.0f);
                const XMVECTOR delta = B - A;
                const float len = XMVectorGetX(XMVector3Length(delta));
                if (!std::isfinite(len) || len < 0.02f) return;

                // Orient local -Z from screen hit B back toward fingertip A (bright at screen, fades away toward hand)
                const XMVECTOR fwdToScreen = delta / len;
                const XMVECTOR toHand = -fwdToScreen;
                const XMVECTOR refUp = (std::fabs(XMVectorGetY(toHand)) < 0.95f)
                    ? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
                    : XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
                const XMVECTOR right = XMVector3Normalize(XMVector3Cross(toHand, refUp));
                const XMVECTOR up = XMVector3Cross(right, toHand);
                const XMVECTOR back = -toHand;

                XMMATRIX rot{};
                rot.r[0] = XMVectorSetW(right, 0.0f);
                rot.r[1] = XMVectorSetW(up, 0.0f);
                rot.r[2] = XMVectorSetW(back, 0.0f);
                rot.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                const XMMATRIX transB = XMMatrixTranslationFromVector(B);

                auto drawPart = [&](const XMMATRIX& model, uint32_t idxStart, uint32_t idxCount,
                                    float r, float g, float bl, float a) {
                    ViewmodelRootConstants rc{};
                    XMStoreFloat4x4(&rc.mvp, XMMatrixTranspose(model * vpMat));
                    XMStoreFloat4x4(&rc.modelRot, XMMatrixTranspose(model));
                    rc.tint[0] = r; rc.tint[1] = g; rc.tint[2] = bl; rc.tint[3] = a;
                    cmdList->SetGraphicsRoot32BitConstants(0, sizeof(ViewmodelRootConstants) / 4, &rc, 0);
                    cmdList->DrawIndexedInstanced(idxCount, 1, idxStart, 0, 0);
                };

                // Screen-to-hand pointer ray (<= 55 cm): starts crisp at screen dot B, fades smoothly to 0 toward hand A
                const float visLen = (std::min)(len, 0.55f);
                drawPart(XMMatrixScaling(0.0038f, 0.0038f, visLen) * rot * transB,
                         m_beamHaloIndexStart, m_beamHaloIndexCount, 0.55f, 0.80f, 1.00f, 0.50f);
                drawPart(XMMatrixScaling(0.0014f, 0.0014f, visLen) * rot * transB,
                         m_beamCoreIndexStart, m_beamCoreIndexCount, 1.00f, 1.00f, 1.00f, 0.92f);

                // Crisp single active-pointer impact reticle dot on menu panel
                drawPart(XMMatrixScaling(0.013f, 0.013f, 0.013f) * transB,
                         m_beamDotIndexStart, m_beamDotIndexCount, 0.96f, 0.84f, 0.55f, 0.45f);
                drawPart(XMMatrixScaling(0.0055f, 0.0055f, 0.0055f) * transB,
                         m_beamDotIndexStart, m_beamDotIndexCount, 1.00f, 0.98f, 0.92f, 0.95f);
            };

            drawBeam(menuBeams->left);
            drawBeam(menuBeams->right);
        }

        D3D12_RESOURCE_BARRIER toUav{};
        toUav.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toUav.Transition.pResource = eyes[eye];
        toUav.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toUav.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        toUav.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList->ResourceBarrier(1, &toUav);
    }

    if (mode == ViewmodelRenderMode::MenuHands) {
        static bool s_loggedMenuHands = false;
        if (!s_loggedMenuHands) {
            s_loggedMenuHands = true;
            LOG_INFO("[MENU-HANDS] First stereoscopic 3D VR hands rendered (left=%d, right=%d, beamL=%d, beamR=%d, fmt=%d, size=%ux%u).",
                     drawLeft ? 1 : 0, drawRight ? 1 : 0,
                     (menuBeams && menuBeams->left.active) ? 1 : 0,
                     (menuBeams && menuBeams->right.active) ? 1 : 0,
                     static_cast<int>(fmt), w, h);
        }
    }

    return true;
}

} // namespace vrinject
