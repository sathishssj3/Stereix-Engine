#include "rendering/dx12/dx12_fpp_viewmodel.h"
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
};

const char* kViewmodelHlsl = R"(
cbuffer Constants : register(b0) {
    float4x4 gMvp;
    float4x4 gModel;
    float4   gTint;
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

VSOut VSMain(VSIn i) {
    VSOut o;
    o.svPos = mul(float4(i.pos, 1.0f), gMvp);
    o.nrmW  = mul(float4(i.normal, 0.0f), gModel).xyz;
    o.viewV = normalize(-mul(float4(i.pos, 1.0f), gModel).xyz);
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
    lit *= gTint.rgb;
    return float4(saturate(lit), 1.0f);
}
)";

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
    m_indexBuffer.Reset();
    m_vertexBuffer.Reset();
    m_depthStencil.Reset();
    m_dsvHeap.Reset();
    m_rtvHeap.Reset();
    m_pso.Reset();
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
    LOG_INFO("[FPV] DX12FppViewmodelRenderer initialized (fmt=%d, leftTris=%u, rightTris=%u).",
             static_cast<int>(rtvFormat), m_leftIndexCount / 3, m_rightIndexCount / 3);
    return true;
}

bool DX12FppViewmodelRenderer::EnsurePipelineForFormat(ID3D12Device* device, DXGI_FORMAT rtvFormat) {
    if (m_pso && m_rootSig && m_rtvFormat == rtvFormat) return true;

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
            return false;
        }
        if (FAILED(device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&m_rootSig)))) {
            return false;
        }
    }

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
    if (FAILED(D3DCompile(kViewmodelHlsl, std::strlen(kViewmodelHlsl), nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob))) {
        return false;
    }
    if (FAILED(D3DCompile(kViewmodelHlsl, std::strlen(kViewmodelHlsl), nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &psBlob, &errBlob))) {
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
    psoDesc.RasterizerState.FrontCounterClockwise = FALSE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;

    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    psoDesc.DepthStencilState.DepthEnable = TRUE;
    psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    if (FAILED(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&m_pso)))) {
        return false;
    }
    m_rtvFormat = rtvFormat;
    return true;
}

bool DX12FppViewmodelRenderer::EnsureDepthStencil(ID3D12Device* device, UINT width, UINT height) {
    if (m_depthStencil && m_dsvWidth == width && m_dsvHeight == height) return true;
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
    bool authorized)
{
    if (!authorized || !device || !cmdList || !leftEye || !rightEye) return false;
    if (!posePacket.trackingValid || (posePacket.rawHeadPose.validFlags & 3u) != 3u) return false;
    auto isValidFov = [](const StereixFovTangents& f) {
        return std::isfinite(f.tanLeft) && std::isfinite(f.tanRight) &&
               std::isfinite(f.tanDown) && std::isfinite(f.tanUp) &&
               (f.tanRight > f.tanLeft + 0.05f) && (f.tanUp > f.tanDown + 0.05f);
    };
    if (!isValidFov(posePacket.eyeFovTan[0]) || !isValidFov(posePacket.eyeFovTan[1])) return false;
    D3D12_RESOURCE_DESC eyeDesc{};
    if (!dx12_seh::SafeGetResourceDesc(leftEye, eyeDesc)) return false;
    DXGI_FORMAT fmt = eyeDesc.Format;
    if (fmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) fmt = DXGI_FORMAT_B8G8R8A8_UNORM;

    if (!Initialize(device, fmt)) return false;
    if (!EnsureDepthStencil(device, static_cast<UINT>(eyeDesc.Width), eyeDesc.Height)) return false;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvL = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE rtvR = rtvL;
    rtvR.ptr += m_rtvInc;
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
    rtvDesc.Format = fmt;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(leftEye, &rtvDesc, rtvL);
    device->CreateRenderTargetView(rightEye, &rtvDesc, rtvR);
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

    // Compute relative transforms for left/right hands:
    // Tracked OpenXR controllers relative to headPose; ergonomic samurai idle stance fallback otherwise.
    XMMATRIX headWorld = MatrixFromPose(posePacket.rawHeadPose);
    XMMATRIX headInv = XMMatrixInverse(nullptr, headWorld);
    const float swayY = std::sin(timeSeconds * 1.9f) * 0.0045f;
    const float swayX = std::cos(timeSeconds * 1.1f) * 0.0030f;

    XMMATRIX leftModel =
        XMMatrixRotationRollPitchYaw(0.18f, 0.25f, -0.14f) *
        XMMatrixTranslation(-0.22f + swayX, -0.22f + swayY, -0.44f);
    if (posePacket.hands[0].isTracked && (posePacket.hands[0].gripPose.validFlags & 3u) == 3u) {
        XMMATRIX gripHead = MatrixFromPose(posePacket.hands[0].gripPose) * headInv;
        leftModel = gripHead;
    }

    XMMATRIX rightModel =
        XMMatrixRotationRollPitchYaw(0.08f, -0.28f, 0.16f) *
        XMMatrixTranslation(0.20f - swayX, -0.23f + swayY, -0.41f);
    if (posePacket.hands[1].isTracked && (posePacket.hands[1].gripPose.validFlags & 3u) == 3u) {
        XMMATRIX gripHead = MatrixFromPose(posePacket.hands[1].gripPose) * headInv;
        rightModel = gripHead;
    }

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

        auto drawLimb = [&](const XMMATRIX& model, uint32_t idxStart, uint32_t idxCount) {
            ViewmodelRootConstants rc{};
            XMStoreFloat4x4(&rc.mvp, XMMatrixTranspose(model * vpMat));
            XMStoreFloat4x4(&rc.modelRot, XMMatrixTranspose(model));
            rc.tint[0] = 0.88f; rc.tint[1] = 0.90f; rc.tint[2] = 0.92f; rc.tint[3] = 1.0f;
            cmdList->SetGraphicsRoot32BitConstants(0, sizeof(ViewmodelRootConstants) / 4, &rc, 0);
            cmdList->DrawIndexedInstanced(idxCount, 1, idxStart, 0, 0);
        };

        drawLimb(leftModel, m_leftIndexStart, m_leftIndexCount);
        drawLimb(rightModel, m_rightIndexStart, m_rightIndexCount);

        D3D12_RESOURCE_BARRIER toUav{};
        toUav.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toUav.Transition.pResource = eyes[eye];
        toUav.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toUav.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        toUav.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmdList->ResourceBarrier(1, &toUav);
    }

    return true;
}

} // namespace vrinject
