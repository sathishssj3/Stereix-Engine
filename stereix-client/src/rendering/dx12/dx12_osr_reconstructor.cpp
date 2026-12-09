#include "rendering/dx12/dx12_osr_reconstructor.h"
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/logger.h"
#include <cstring>

#if __has_include("osr_stereo_cs_dx12.h")
#include "osr_stereo_cs_dx12.h"
#define STEREIX_HAS_PRECOMPILED_OSR_DX12 1
#else
#define STEREIX_HAS_PRECOMPILED_OSR_DX12 0
#endif

namespace vrinject {

DX12OsrReconstructor::~DX12OsrReconstructor() {
    Shutdown();
}

bool DX12OsrReconstructor::Initialize(ID3D12Device* device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!device) return false;
    m_device = device;

    D3D12_DESCRIPTOR_RANGE ranges[3] = {};
    // b0: CBV
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    ranges[0].NumDescriptors = 1;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    // t0..t3: SrcColor, SrcDepth, HistoryColor, HistoryDepth
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[1].NumDescriptors = 4;
    ranges[1].BaseShaderRegister = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    // u0..u3: SplatDepthKey, SplatColorPacked, OutLeftEye, OutRightEye
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[2].NumDescriptors = 4;
    ranges[2].BaseShaderRegister = 0;
    ranges[2].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER params[3] = {};
    for (int i = 0; i < 3; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i].DescriptorTable.NumDescriptorRanges = 1;
        params[i].DescriptorTable.pDescriptorRanges = &ranges[i];
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }

    D3D12_STATIC_SAMPLER_DESC samplers[2] = {};
    // s0: Linear clamp for color sampling
    samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    samplers[0].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[0].ShaderRegister = 0;
    samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    // s1: Point clamp for exact depth sampling (zero silhouette edge bleeding)
    samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    samplers[1].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[1].ShaderRegister = 1;
    samplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 3;
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = 2;
    rsDesc.pStaticSamplers = samplers;

    Microsoft::WRL::ComPtr<ID3DBlob> sigBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
    if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob))) {
        return false;
    }
    if (FAILED(device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&m_rootSig)))) {
        return false;
    }

#if STEREIX_HAS_PRECOMPILED_OSR_DX12
    D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = m_rootSig.Get();
    psoDesc.CS = { g_osr_stereo_DX12, sizeof(g_osr_stereo_DX12) };
    HRESULT hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&m_pso));
    if (FAILED(hr)) {
        LOG_WARN("DX12OsrReconstructor: Failed to create OSR compute PSO (hr=0x%08X).", static_cast<unsigned>(hr));
        return false;
    }

    // Ring-buffered descriptor heap (3 frames * 16 descriptors: 8 CBV + 4 SRV + 4 UAV)
    m_descriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.NumDescriptors = MAX_FRAMES_IN_FLIGHT * DESCRIPTORS_PER_FRAME;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_cbvSrvUavHeap)))) {
        m_pso.Reset();
        return false;
    }
    m_cbvSrvUavHeap->SetName(L"Stereix_OsrDescriptorHeap");

    // Upload CBV buffer: 3 frames * 8 passes * 256 bytes = 6 KB
    D3D12_HEAP_PROPERTIES uploadProps{};
    uploadProps.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC cbDesc{};
    cbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    cbDesc.Width = static_cast<UINT64>(MAX_FRAMES_IN_FLIGHT) * CBVS_PER_FRAME * sizeof(DX12OsrShaderConstants);
    cbDesc.Height = 1;
    cbDesc.DepthOrArraySize = 1;
    cbDesc.MipLevels = 1;
    cbDesc.Format = DXGI_FORMAT_UNKNOWN;
    cbDesc.SampleDesc.Count = 1;
    cbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(
            &uploadProps, D3D12_HEAP_FLAG_NONE, &cbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_constantBuffer))) ||
        FAILED(m_constantBuffer->Map(0, nullptr, &m_mappedConstantBuffer))) {
        m_cbvSrvUavHeap.Reset();
        m_pso.Reset();
        return false;
    }
    m_constantBuffer->SetName(L"Stereix_OsrConstantBuffer");

    // Create all 24 static CBV descriptors upfront (3 frames * 8 CBV slots)
    const D3D12_GPU_VIRTUAL_ADDRESS gpuBase = m_constantBuffer->GetGPUVirtualAddress();
    const D3D12_CPU_DESCRIPTOR_HANDLE heapStart = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot) {
        for (uint32_t c = 0; c < CBVS_PER_FRAME; ++c) {
            D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{};
            cbv.BufferLocation = gpuBase + static_cast<UINT64>(slot * CBVS_PER_FRAME + c) * sizeof(DX12OsrShaderConstants);
            cbv.SizeInBytes = sizeof(DX12OsrShaderConstants);
            D3D12_CPU_DESCRIPTOR_HANDLE h = heapStart;
            h.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME + c) * m_descriptorSize;
            device->CreateConstantBufferView(&cbv, h);
        }
    }

    // 1x1 fallback history textures so t2/t3 SRVs are always valid when HistoryValid==0
    D3D12_HEAP_PROPERTIES defaultProps{};
    defaultProps.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC histDesc{};
    histDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    histDesc.Width = 1;
    histDesc.Height = 1;
    histDesc.DepthOrArraySize = 1;
    histDesc.MipLevels = 1;
    histDesc.SampleDesc.Count = 1;
    histDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    histDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    device->CreateCommittedResource(&defaultProps, D3D12_HEAP_FLAG_NONE, &histDesc,
                                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_fallbackHistoryColor));
    histDesc.Format = DXGI_FORMAT_R32_FLOAT;
    device->CreateCommittedResource(&defaultProps, D3D12_HEAP_FLAG_NONE, &histDesc,
                                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_fallbackHistoryDepth));

    LOG_INFO("DX12OsrReconstructor: Tier 3 OSR compute PSO + ring-buffered descriptors initialized.");
    return true;
#else
    LOG_WARN("DX12OsrReconstructor: Precompiled osr_stereo_cs_dx12.h not available; Tier 3 OSR inactive.");
    return false;
#endif
}

bool DX12OsrReconstructor::EnsureScratchResources(uint32_t width, uint32_t height, DX12FenceManager* fenceManager) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_device || width == 0 || height == 0) return false;
    if (m_splatDepthKey && m_splatColorPacked && m_width == width && m_height == height) {
        return true;
    }

    if (fenceManager && (m_splatDepthKey || m_splatColorPacked)) {
        const uint64_t val = fenceManager->GetLastSignaledValue();
        if (val > 0) {
            fenceManager->WaitForFenceValue(val);
        }
        if (m_splatDepthKey) fenceManager->DeferRelease(m_splatDepthKey, val);
        if (m_splatColorPacked) fenceManager->DeferRelease(m_splatColorPacked, val);
        fenceManager->ProcessDeferredReleases();
    }

    m_splatDepthKey.Reset();
    m_splatColorPacked.Reset();
    m_width = 0;
    m_height = 0;

    D3D12_HEAP_PROPERTIES heapProps{};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_UINT;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    if (FAILED(m_device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
            IID_PPV_ARGS(&m_splatDepthKey)))) {
        return false;
    }
    m_splatDepthKey->SetName(L"Stereix_OsrSplatDepthKey");

    if (FAILED(m_device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
            IID_PPV_ARGS(&m_splatColorPacked)))) {
        m_splatDepthKey.Reset();
        return false;
    }
    m_splatColorPacked->SetName(L"Stereix_OsrSplatColorPacked");

    m_width = width;
    m_height = height;
    return true;
}

void DX12OsrReconstructor::ReleaseScratchResources(DX12FenceManager* fenceManager) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_splatDepthKey && !m_splatColorPacked) {
        m_width = 0;
        m_height = 0;
        return;
    }

    const uint32_t prevW = m_width;
    const uint32_t prevH = m_height;
    if (fenceManager) {
        const uint64_t val = fenceManager->GetLastSignaledValue();
        if (val > 0) {
            fenceManager->WaitForFenceValue(val);
        }
        if (m_splatDepthKey) fenceManager->DeferRelease(m_splatDepthKey, val);
        if (m_splatColorPacked) fenceManager->DeferRelease(m_splatColorPacked, val);
        fenceManager->ProcessDeferredReleases();
    }

    m_splatDepthKey.Reset();
    m_splatColorPacked.Reset();
    m_width = 0;
    m_height = 0;

    const double mb = (static_cast<double>(prevW) * static_cast<double>(prevH) * 8.0) / (1024.0 * 1024.0);
    LOG_INFO("[OSR-VRAM] Released OSR scratch UAVs (%ux%u, ~%.1f MB dedicated VRAM reclaimed).",
             prevW, prevH, mb);
}

bool DX12OsrReconstructor::Dispatch(
    ID3D12GraphicsCommandList* cmdList,
    uint32_t frameSlot,
    ID3D12Resource* srcColor,
    DXGI_FORMAT colorSrvFmt,
    ID3D12Resource* srcDepth,
    DXGI_FORMAT depthSrvFmt,
    ID3D12Resource* outLeftEye,
    ID3D12Resource* outRightEye,
    DXGI_FORMAT eyeUavFmt,
    uint32_t eyeWidth,
    uint32_t eyeHeight,
    const DX12OsrDispatchParams& params,
    DX12FenceManager* fenceManager,
    ID3D12Resource* uiOverlay,
    DXGI_FORMAT uiOverlaySrvFmt)
{
    if (!cmdList || !IsReady() || !srcColor || !srcDepth || !outLeftEye || !outRightEye || eyeWidth == 0 || eyeHeight == 0) {
        return false;
    }
    if (!EnsureScratchResources(eyeWidth, eyeHeight, fenceManager)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_splatDepthKey || !m_splatColorPacked || !m_cbvSrvUavHeap || !m_mappedConstantBuffer) {
        return false;
    }

    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    const D3D12_CPU_DESCRIPTOR_HANDLE cpuStart = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    const D3D12_GPU_DESCRIPTOR_HANDLE gpuStart = m_cbvSrvUavHeap->GetGPUDescriptorHandleForHeapStart();
    const SIZE_T slotBase = static_cast<SIZE_T>(slot) * DESCRIPTORS_PER_FRAME;

    auto cpuAt = [&](SIZE_T idx) -> D3D12_CPU_DESCRIPTOR_HANDLE {
        D3D12_CPU_DESCRIPTOR_HANDLE h = cpuStart;
        h.ptr += (slotBase + idx) * m_descriptorSize;
        return h;
    };
    auto gpuAt = [&](SIZE_T idx) -> D3D12_GPU_DESCRIPTOR_HANDLE {
        D3D12_GPU_DESCRIPTOR_HANDLE h = gpuStart;
        h.ptr += static_cast<UINT64>(slotBase + idx) * m_descriptorSize;
        return h;
    };

    // Update SRVs: t0=SrcColor, t1=SrcDepth, t2=HistoryColor (fallback), t3=HistoryDepth (fallback)
    D3D12_SHADER_RESOURCE_VIEW_DESC colorSrv{};
    colorSrv.Format = colorSrvFmt;
    colorSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    colorSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    colorSrv.Texture2D.MipLevels = 1;
    if (!dx12_seh::SafeCreateShaderResourceView(m_device.Get(), srcColor, &colorSrv, cpuAt(8))) {
        return false;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC depthSrv{};
    depthSrv.Format = depthSrvFmt;
    depthSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    depthSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    depthSrv.Texture2D.MipLevels = 1;
    if (!dx12_seh::SafeCreateShaderResourceView(m_device.Get(), srcDepth, &depthSrv, cpuAt(9))) {
        return false;
    }

    const bool hasUiOverlay = (uiOverlay != nullptr && uiOverlaySrvFmt != DXGI_FORMAT_UNKNOWN && params.uiOverlayMode != 0u);
    D3D12_SHADER_RESOURCE_VIEW_DESC histColorSrv{};
    histColorSrv.Format = hasUiOverlay ? uiOverlaySrvFmt : DXGI_FORMAT_R8G8B8A8_UNORM;
    histColorSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    histColorSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    histColorSrv.Texture2D.MipLevels = 1;
    if (!dx12_seh::SafeCreateShaderResourceView(
            m_device.Get(),
            hasUiOverlay ? uiOverlay : m_fallbackHistoryColor.Get(),
            &histColorSrv,
            cpuAt(10))) {
        if (!hasUiOverlay ||
            !dx12_seh::SafeCreateShaderResourceView(m_device.Get(), m_fallbackHistoryColor.Get(), &histColorSrv, cpuAt(10))) {
            return false;
        }
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC histDepthSrv{};
    histDepthSrv.Format = DXGI_FORMAT_R32_FLOAT;
    histDepthSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    histDepthSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    histDepthSrv.Texture2D.MipLevels = 1;
    if (!dx12_seh::SafeCreateShaderResourceView(m_device.Get(), m_fallbackHistoryDepth.Get(), &histDepthSrv, cpuAt(11))) {
        return false;
    }

    // Update UAVs: u0=SplatDepthKey, u1=SplatColorPacked, u2=OutLeftEye, u3=OutRightEye
    D3D12_UNORDERED_ACCESS_VIEW_DESC scratchUav{};
    scratchUav.Format = DXGI_FORMAT_R32_UINT;
    scratchUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    if (!dx12_seh::SafeCreateUnorderedAccessView(m_device.Get(), m_splatDepthKey.Get(), nullptr, &scratchUav, cpuAt(12)) ||
        !dx12_seh::SafeCreateUnorderedAccessView(m_device.Get(), m_splatColorPacked.Get(), nullptr, &scratchUav, cpuAt(13))) {
        return false;
    }

    D3D12_UNORDERED_ACCESS_VIEW_DESC eyeUav{};
    eyeUav.Format = eyeUavFmt;
    eyeUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    if (!dx12_seh::SafeCreateUnorderedAccessView(m_device.Get(), outLeftEye, nullptr, &eyeUav, cpuAt(14)) ||
        !dx12_seh::SafeCreateUnorderedAccessView(m_device.Get(), outRightEye, nullptr, &eyeUav, cpuAt(15))) {
        return false;
    }

    // Populate all 8 CBVs (2 eyes * 4 passes) in this ring slot
    auto* cbBase = static_cast<uint8_t*>(m_mappedConstantBuffer) +
                   static_cast<size_t>(slot * CBVS_PER_FRAME) * sizeof(DX12OsrShaderConstants);
    for (uint32_t eye = 0; eye < 2; ++eye) {
        const float* fovTan = (eye == 0) ? params.leftEyeFovTan : params.rightEyeFovTan;
        const float eyeSign = (eye == 0) ? -1.0f : 1.0f;
        for (uint32_t pass = 0; pass < 4; ++pass) {
            DX12OsrShaderConstants c{};
            c.width = eyeWidth;
            c.height = eyeHeight;
            c.passIndex = pass;
            c.eyeIndex = eye;
            for (int k = 0; k < 4; ++k) c.eyeFovTan[k] = fovTan[k];
            c.gameTanHalfFovX = params.gameTanHalfFovX;
            c.gameTanHalfFovY = params.gameTanHalfFovY;
            c.halfIpdMeters = params.halfIpdMeters;
            c.eyeSign = eyeSign;
            c.nearPlane = params.nearPlane;
            c.farPlane = params.farPlane;
            c.depthStrength = params.depthStrength;
            c.isReversedZ = params.isReversedZ ? 1u : 0u;
            c.contrast = params.contrast;
            c.saturation = params.saturation;
            c.brightness = params.brightness;
            c.srgbCorrection = params.srgbCorrection ? 1u : 0u;
            c.historyValid = 0u;
            c.hudDistance = params.hudDistance;
            c.vignetteRadius = params.vignetteRadius;
            c.vignetteFeather = params.vignetteFeather;
            c.gameAspect = params.gameAspect;
            c.menuModeWeight = params.menuModeWeight;
            c.horizontalPanBias = params.horizontalPanBias;
            c.floatingHudEnabled = params.floatingHudEnabled ? 1u : 0u;
            c.hudOpacity = params.hudOpacity;
            c.hudScale = params.hudScale;
            c.uiOverlayMode = hasUiOverlay ? params.uiOverlayMode : 0u;
            c.uiOverlayAspect = params.uiOverlayAspect;
            c.menuDistance = params.menuDistance;
            c.menuYawDelta = params.menuYawDelta;
            c.menuPitchDelta = params.menuPitchDelta;
            c.hudCurvature = params.hudCurvature;
            c.uiPanelCurvedMenu = params.uiPanelCurvedMenu ? 1u : 0u;
            c.laserActive = params.laserActive ? 1u : 0u;
            c.laserOriginX = params.laserOrigin[0];
            c.laserOriginY = params.laserOrigin[1];
            c.laserOriginZ = params.laserOrigin[2];
            c.laserHitX = params.laserHit[0];
            c.laserHitY = params.laserHit[1];
            c.laserHitZ = params.laserHit[2];
            c.hudPresentationMode = params.hudPresentationMode;
            c.hudYawDelta = params.hudYawDelta;
            c.hudPitchDelta = params.hudPitchDelta;
            c.hudVerticalOffset = params.hudVerticalOffset;
            c.hudHorizontalOffset = params.hudHorizontalOffset;
            c.hudBrightnessCap = params.hudBrightnessCap;
            c.subtitleOpacity = params.subtitleOpacity;
            c.subtitleDistance = params.subtitleDistance;
            c.subtitleScale = params.subtitleScale;
            c.subtitleVerticalOffset = params.subtitleVerticalOffset;
            c.objectiveOpacity = params.objectiveOpacity;
            c.objectiveDistance = params.objectiveDistance;
            c.objectiveScale = params.objectiveScale;
            c.objectiveHorizontalOffset = params.objectiveHorizontalOffset;
            c.objectiveVerticalOffset = params.objectiveVerticalOffset;
            c.modalOpacity = params.modalOpacity;
            c.outputDitherScale = params.outputDitherScale;
            c.debugFlags = params.debugFlags;

            std::memcpy(cbBase + static_cast<size_t>(eye * 4 + pass) * sizeof(DX12OsrShaderConstants),
                        &c, sizeof(DX12OsrShaderConstants));
        }
    }

    // Bind heap, root signature, PSO, SRV table, and UAV table
    ID3D12DescriptorHeap* heaps[] = { m_cbvSrvUavHeap.Get() };
    cmdList->SetDescriptorHeaps(1, heaps);
    cmdList->SetComputeRootSignature(m_rootSig.Get());
    cmdList->SetPipelineState(m_pso.Get());
    cmdList->SetComputeRootDescriptorTable(1, gpuAt(8));
    cmdList->SetComputeRootDescriptorTable(2, gpuAt(12));

    const UINT groupsX = (eyeWidth + 7u) / 8u;
    const UINT groupsY = (eyeHeight + 7u) / 8u;

    D3D12_RESOURCE_BARRIER scratchBarriers[2] = {};
    scratchBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    scratchBarriers[0].UAV.pResource = m_splatDepthKey.Get();
    scratchBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    scratchBarriers[1].UAV.pResource = m_splatColorPacked.Get();

    for (uint32_t eye = 0; eye < 2; ++eye) {
        ID3D12Resource* eyeRes = (eye == 0) ? outLeftEye : outRightEye;
        D3D12_RESOURCE_BARRIER eyeBarrier{};
        eyeBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        eyeBarrier.UAV.pResource = eyeRes;

        // Pass 0: Clear scratch buffers
        cmdList->SetComputeRootDescriptorTable(0, gpuAt(eye * 4 + 0));
        if (!dx12_seh::SafeDispatchCompute(cmdList, groupsX, groupsY, 1) ||
            !dx12_seh::SafeRecordResourceBarriers(cmdList, 2, scratchBarriers)) {
            return false;
        }

        // Pass 1: Forward depth-aware scatter splat (InterlockedMin)
        cmdList->SetComputeRootDescriptorTable(0, gpuAt(eye * 4 + 1));
        if (!dx12_seh::SafeDispatchCompute(cmdList, groupsX, groupsY, 1) ||
            !dx12_seh::SafeRecordResourceBarriers(cmdList, 2, scratchBarriers)) {
            return false;
        }

        // Pass 2: Resolve splatted pixels + background-biased hole fill
        cmdList->SetComputeRootDescriptorTable(0, gpuAt(eye * 4 + 2));
        if (!dx12_seh::SafeDispatchCompute(cmdList, groupsX, groupsY, 1) ||
            !dx12_seh::SafeRecordResourceBarriers(cmdList, 2, scratchBarriers) ||
            !dx12_seh::SafeRecordResourceBarriers(cmdList, 1, &eyeBarrier)) {
            return false;
        }

        // Pass 3: Edge-aware seam polish on filled disocclusion pixels
        cmdList->SetComputeRootDescriptorTable(0, gpuAt(eye * 4 + 3));
        if (!dx12_seh::SafeDispatchCompute(cmdList, groupsX, groupsY, 1) ||
            !dx12_seh::SafeRecordResourceBarriers(cmdList, 1, &eyeBarrier)) {
            return false;
        }
    }

    return true;
}

void DX12OsrReconstructor::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_constantBuffer && m_mappedConstantBuffer) {
        m_constantBuffer->Unmap(0, nullptr);
        m_mappedConstantBuffer = nullptr;
    }
    m_constantBuffer.Reset();
    m_cbvSrvUavHeap.Reset();
    m_fallbackHistoryDepth.Reset();
    m_fallbackHistoryColor.Reset();
    m_splatColorPacked.Reset();
    m_splatDepthKey.Reset();
    m_pso.Reset();
    m_rootSig.Reset();
    m_device.Reset();
    m_width = 0;
    m_height = 0;
}

} // namespace vrinject
