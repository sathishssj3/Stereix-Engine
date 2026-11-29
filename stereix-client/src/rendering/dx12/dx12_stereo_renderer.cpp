#include "rendering/dx12/dx12_stereo_renderer.h"
#include "rendering/dx12/imgui_dx12_integration.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "core/overlay_manager.h"
#include "core/logger.h"
#include <algorithm>
#include <iostream>
#include <cassert>

namespace vrinject {

static bool SafeGetResourceDesc(ID3D12Resource* res, D3D12_RESOURCE_DESC& outDesc) {
    if (!res) return false;
    __try {
        outDesc = res->GetDesc();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static int GetDX12CopyFormatFamily(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_UINT:
        case DXGI_FORMAT_R8G8B8A8_SNORM:
        case DXGI_FORMAT_R8G8B8A8_SINT:
            return 1;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return 2;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_UINT:
            return 3;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_UNORM:
            return 4;
        default:
            return 0;
    }
}

static bool SafeCopyDX12Texture(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* dst, ID3D12Resource* src) {
    if (!cmdList || !dst || !src) return false;
    D3D12_RESOURCE_DESC dstDesc = {};
    D3D12_RESOURCE_DESC srcDesc = {};
    if (!SafeGetResourceDesc(dst, dstDesc) || !SafeGetResourceDesc(src, srcDesc)) {
        return false;
    }
    const int dstFam = GetDX12CopyFormatFamily(dstDesc.Format);
    const int srcFam = GetDX12CopyFormatFamily(srcDesc.Format);
    const bool formatCompatible = (dstDesc.Format == srcDesc.Format) || (dstFam != 0 && dstFam == srcFam);
    if (!formatCompatible) {
        static bool s_loggedMismatch = false;
        if (!s_loggedMismatch) {
            LOG_WARN("DX12StereoRenderer: Skipping incompatible CopyResource (src fmt=%d, dst fmt=%d) to avoid D3D12 device loss (MED-11).",
                     static_cast<int>(srcDesc.Format), static_cast<int>(dstDesc.Format));
            s_loggedMismatch = true;
        }
        return false;
    }

    if (dstDesc.Width == srcDesc.Width && dstDesc.Height == srcDesc.Height &&
        dstDesc.Dimension == srcDesc.Dimension && dstDesc.SampleDesc.Count == srcDesc.SampleDesc.Count) {
        cmdList->CopyResource(dst, src);
        return true;
    }

    // Compatible format family with differing dimensions: use CopyTextureRegion clamped to overlap
    const UINT copyW = static_cast<UINT>((std::min)(dstDesc.Width, srcDesc.Width));
    const UINT copyH = (std::min)(dstDesc.Height, srcDesc.Height);
    if (copyW == 0 || copyH == 0) return false;

    D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
    dstLoc.pResource = dst;
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
    srcLoc.pResource = src;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    D3D12_BOX srcBox = {0, 0, 0, copyW, copyH, 1};
    cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &srcBox);
    return true;
}

uint32_t DX12StereoRenderer::PrepareNextFrameSlot(DX12FenceManager* fenceManager) {
    std::lock_guard<std::mutex> lock(m_mutex);
    uint32_t slot = (m_currentFrameIndex++) % MAX_FRAMES_IN_FLIGHT;
    if (fenceManager && m_frameFences[slot] != 0) {
        fenceManager->WaitForFenceValue(m_frameFences[slot]);
        m_frameFences[slot] = 0;
    }
    m_preparedSlotIndex = slot;
    m_hasPreparedSlot = true;
    return slot;
}

DX12StereoRenderer::~DX12StereoRenderer() {
    Shutdown();
}

bool DX12StereoRenderer::Initialize(ID3D12Device* device) {
    if (!device) return false;

    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_commandAllocators[i])))) {
            return false;
        }
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_commandAllocators[i].Get(), nullptr, IID_PPV_ARGS(&m_commandLists[i])))) {
            return false;
        }
        // Command list starts in recording state, close it immediately since we reset it per frame
        m_commandLists[i]->Close();

        // Zero-stall 16-point interior UI alpha probe readback buffer (8 KB per slot, 512-byte D3D12 placement stride)
        D3D12_HEAP_PROPERTIES rbProps{};
        rbProps.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rbDesc{};
        rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rbDesc.Width = UI_PROBE_SAMPLE_COUNT * UI_PROBE_SAMPLE_STRIDE;
        rbDesc.Height = 1;
        rbDesc.DepthOrArraySize = 1;
        rbDesc.MipLevels = 1;
        rbDesc.Format = DXGI_FORMAT_UNKNOWN;
        rbDesc.SampleDesc.Count = 1;
        rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(
                &rbProps, D3D12_HEAP_FLAG_NONE, &rbDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&m_uiProbeReadback[i])))) {
            m_uiProbeReadback[i].Reset();
        }
        m_uiProbePending[i] = false;
    }

    return true;
}

void DX12StereoRenderer::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fppViewmodel.reset();
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_commandLists[i].Reset();
        m_commandAllocators[i].Reset();
        m_uiProbeReadback[i].Reset();
        m_uiProbePending[i] = false;
    }
    m_lastUiOpaqueSamples = 0;
    m_lastUiSolidSamples = 0;
    m_lastUiProbeValid = false;
}

bool DX12StereoRenderer::GetLastUiAlphaCoverage(uint32_t& outOpaqueSamples, uint32_t& outSolidSamples, uint32_t& outTotalSamples) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    outOpaqueSamples = m_lastUiOpaqueSamples;
    outSolidSamples = m_lastUiSolidSamples;
    outTotalSamples = UI_PROBE_SAMPLE_COUNT;
    return m_lastUiProbeValid;
}

bool DX12StereoRenderer::RenderStereo(
    ID3D12CommandQueue* gameQueue,
    DX12StereoResourceManager* resourceManager,
    DX12PipelineStateCache* psoCache,
    DX12ResourceStateTracker* stateTracker,
    DX12FenceManager* fenceManager,
    const CameraSnapshot& cam,
    const DepthSnapshot& depth,
    ID3D12Resource* oxrLeftDest,
    ID3D12Resource* oxrRightDest,
    bool shouldAttemptStereo,
    ID3D12Resource* uiMask,
    ID3D12Resource* oxrHudDest,
    DX12GpuProfiler* gpuProfiler,
    DX12DredDiagnostics* dredDiagnostics,
    DX12OsrReconstructor* osrReconstructor,
    const DX12OsrDispatchParams* osrParams,
    bool* outOsrExecuted,
    bool renderFppViewmodel,
    const VrFramePosePacket* fppPosePacket) 
{
    if (outOsrExecuted) *outOsrExecuted = false;
    if (!gameQueue || !resourceManager || !psoCache || !stateTracker || !fenceManager) return false;

    // Synchronization Contract (Single Queue Assertion)
    // The dispatch MUST submit to the game's queue to guarantee FIFO ordering
    ID3D12CommandQueue* mainQueue = Dx12LifecycleManager::Get().GetMainQueue();
    if (mainQueue && gameQueue == mainQueue) {
        m_isDegraded = false;
    } else if (mainQueue && gameQueue != mainQueue) {
        std::cerr << "CRITICAL ERROR: StereoRenderer dispatch queue does not match LifecycleManager MainQueue." << std::endl;
        m_isDegraded = true;
    }
    
    std::lock_guard<std::mutex> lock(m_mutex);

    // Frame Sequence: consume prepared slot (already fence-waited before descriptor update) or advance safely
    uint32_t frameIndex = 0;
    if (m_hasPreparedSlot) {
        frameIndex = m_preparedSlotIndex;
        m_hasPreparedSlot = false;
    } else {
        frameIndex = (m_currentFrameIndex++) % MAX_FRAMES_IN_FLIGHT;
        if (m_frameFences[frameIndex] != 0) {
            fenceManager->WaitForFenceValue(m_frameFences[frameIndex]);
        }
    }

    // Consume completed zero-stall 16-point UI alpha probe from this already-fenced frame slot
    if (m_uiProbePending[frameIndex] && m_uiProbeReadback[frameIndex]) {
        D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(UI_PROBE_SAMPLE_COUNT * UI_PROBE_SAMPLE_STRIDE) };
        void* mapped = nullptr;
        if (SUCCEEDED(m_uiProbeReadback[frameIndex]->Map(0, &readRange, &mapped)) && mapped) {
            const auto* bytes = static_cast<const uint8_t*>(mapped);
            uint32_t opaqueOrDim = 0;
            uint32_t solid = 0;
            for (uint32_t s = 0; s < UI_PROBE_SAMPLE_COUNT; ++s) {
                const uint8_t alpha = bytes[static_cast<size_t>(s) * static_cast<size_t>(UI_PROBE_SAMPLE_STRIDE) + 3u];
                if (alpha >= 48u) ++opaqueOrDim;
                if (alpha >= 200u) ++solid;
            }
            D3D12_RANGE writtenRange{ 0, 0 };
            m_uiProbeReadback[frameIndex]->Unmap(0, &writtenRange);
            m_lastUiOpaqueSamples = opaqueOrDim;
            m_lastUiSolidSamples = solid;
            m_lastUiProbeValid = true;
        }
        m_uiProbePending[frameIndex] = false;
    }

    m_commandAllocators[frameIndex]->Reset();
    ID3D12GraphicsCommandList* cmdList = m_commandLists[frameIndex].Get();
    cmdList->Reset(m_commandAllocators[frameIndex].Get(), nullptr);

    ID3D12Resource* camTex = (cam.IsValid() && cam.resourceIdentity.nativeHandle) ? 
        reinterpret_cast<ID3D12Resource*>(cam.resourceIdentity.nativeHandle) : 
        Dx12LifecycleManager::Get().GetBackBuffer();
    if (!camTex) {
        camTex = Dx12LifecycleManager::Get().GetBackBuffer();
    }

    ID3D12Resource* depthTex = (depth.IsValid() && depth.identity.nativeHandle) ? 
        reinterpret_cast<ID3D12Resource*>(depth.identity.nativeHandle) : 
        camTex;
    
    if (!camTex) {
        cmdList->Close();
        return true;
    }

    bool isBackBuffer = (camTex == Dx12LifecycleManager::Get().GetBackBuffer());
    D3D12_RESOURCE_STATES camInitialState = D3D12_RESOURCE_STATE_COMMON;
    if (isBackBuffer) {
        camInitialState = D3D12_RESOURCE_STATE_PRESENT;
    } else {
        D3D12_RESOURCE_STATES trackedCamState = D3D12_RESOURCE_STATE_COMMON;
        if (DX12BarrierBridge::TryGetTrackedResourceState(camTex, 0, trackedCamState)) {
            camInitialState = trackedCamState;
        } else {
            D3D12_RESOURCE_DESC camDesc = {};
            if (SafeGetResourceDesc(camTex, camDesc) &&
                (camDesc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0) {
                camInitialState = D3D12_RESOURCE_STATE_RENDER_TARGET;
            } else {
                camInitialState = D3D12_RESOURCE_STATE_COMMON;
            }
        }
    }

    // Check PSO availability once, before recording any commands
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    gameQueue->GetDevice(IID_PPV_ARGS(&device));
    bool hasPso = false;
    ID3D12RootSignature* rootSig = nullptr;
    ID3D12PipelineState* pso = nullptr;
    if (device) {
        rootSig = psoCache->GetStereoRootSignature(device.Get());
        pso = psoCache->GetStereoPSO(device.Get());
        hasPso = (rootSig != nullptr && pso != nullptr);
    }

    ID3D12Resource* leftEye = resourceManager->GetLeftEyeTexture();
    ID3D12Resource* rightEye = resourceManager->GetRightEyeTexture();

    // Verify depth texture is legally accessible as an SRV AND has a known, non-split-barrier state
    // (eliminates blind ForceResourceState(DEPTH_WRITE) that causes DXGI_ERROR_DEVICE_REMOVED / 0x887A002B).
    bool isDepthShaderReadable = false;
    D3D12_RESOURCE_STATES depthObservedState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    bool hasKnownDepthState = false;
    if (depthTex && depthTex != camTex) {
        D3D12_RESOURCE_DESC dDesc = {};
        if (SafeGetResourceDesc(depthTex, dDesc)) {
            bool denyShader = (dDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
            bool isTypelessOrFloat = (
                dDesc.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
                dDesc.Format == DXGI_FORMAT_R32_TYPELESS ||
                dDesc.Format == DXGI_FORMAT_R24G8_TYPELESS ||
                dDesc.Format == DXGI_FORMAT_R16_TYPELESS ||
                dDesc.Format == DXGI_FORMAT_R32_FLOAT ||
                dDesc.Format == DXGI_FORMAT_R16_UNORM
            );
            isDepthShaderReadable = (!denyShader && isTypelessOrFloat);
        }
        if (isDepthShaderReadable) {
            hasKnownDepthState = DX12BarrierBridge::TryGetTrackedResourceState(depthTex, 0, depthObservedState);
        }
    }

    bool isStereoValid = !m_isDegraded && shouldAttemptStereo && hasPso && leftEye && rightEye &&
                         (cam.IsValid() && depth.IsValid() && cam.resourceIdentity.nativeHandle && depth.identity.nativeHandle) &&
                         isDepthShaderReadable && hasKnownDepthState;

    bool canRunShader = (hasPso && leftEye && rightEye && camTex);
    if (!canRunShader) {
        if (camTex && oxrLeftDest && oxrRightDest) {
            stateTracker->ForceResourceState(camTex, camInitialState);
            stateTracker->TransitionResource(camTex, D3D12_RESOURCE_STATE_COPY_SOURCE);
            stateTracker->ForceResourceState(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COPY_DEST);
            stateTracker->ForceResourceState(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COPY_DEST);
            stateTracker->FlushBarriers(cmdList);

            SafeCopyDX12Texture(cmdList, oxrLeftDest, camTex);
            SafeCopyDX12Texture(cmdList, oxrRightDest, camTex);

            stateTracker->TransitionResource(camTex, camInitialState);
            stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->FlushBarriers(cmdList);
        }
        cmdList->Close();
        ID3D12CommandList* ppCommandLists[] = { cmdList };
        gameQueue->ExecuteCommandLists(1, ppCommandLists);
        m_frameFences[frameIndex] = fenceManager->Signal(gameQueue);
        return false;
    }

    if (gpuProfiler) {
        gpuProfiler->BeginPass(cmdList, frameIndex);
    }

    stateTracker->ForceResourceState(camTex, camInitialState);
    stateTracker->TransitionResource(camTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    const bool transitionedDepth = isStereoValid && depthTex && depthTex != camTex && hasKnownDepthState;
    if (transitionedDepth) {
        stateTracker->ForceResourceState(depthTex, depthObservedState);
        stateTracker->TransitionResource(depthTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    // Inspect optional verified transparent UI RT (used for in-shader stereo 3D HUD fallback and/or 16-pt alpha probe)
    bool uiStateTracked = false;
    bool uiTransitionedToSrv = false;
    D3D12_RESOURCE_STATES uiInitialState = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_DESC uiDesc{};
    bool uiDescOk = false;
    DXGI_FORMAT uiSrvFmt = DXGI_FORMAT_UNKNOWN;
    bool uiSrvIsSrgb = false;
    const bool uiIsOwnedSnapshot = (uiMask != nullptr) && DX12UiSurfaceBridge::IsOwnedUiSnapshotResource(uiMask);
    if (uiMask && uiMask != camTex &&
        (uiIsOwnedSnapshot || DX12BarrierBridge::TryGetTrackedResourceState(uiMask, 0, uiInitialState))) {
        if (uiIsOwnedSnapshot) {
            uiInitialState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        uiStateTracked = true;
        uiDescOk = SafeGetResourceDesc(uiMask, uiDesc);
        if (uiDescOk && uiDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
            uiDesc.Width >= 16u && uiDesc.Height >= 16u && uiDesc.SampleDesc.Count == 1u &&
            (uiDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) == 0) {
            switch (uiDesc.Format) {
                case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                    uiSrvFmt = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                    uiSrvIsSrgb = true;
                    break;
                case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                    uiSrvFmt = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                    uiSrvIsSrgb = true;
                    break;
                case DXGI_FORMAT_R8G8B8A8_UNORM:
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    uiSrvFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
                    break;
                case DXGI_FORMAT_B8G8R8A8_UNORM:
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    uiSrvFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
                    break;
                default:
                    break;
            }
        }
    }

    const bool wantOsrUi = (isStereoValid && transitionedDepth && osrReconstructor && osrParams &&
                            osrReconstructor->IsReady() && osrParams->uiOverlayMode != 0u);
    const bool wantReprojUi = resourceManager->HasActiveUiOverlay();
    const bool wantShaderUiOverlay = (wantOsrUi || wantReprojUi) &&
                                     uiStateTracked && uiSrvFmt != DXGI_FORMAT_UNKNOWN;
    if (wantShaderUiOverlay) {
        stateTracker->ForceResourceState(uiMask, uiInitialState);
        stateTracker->TransitionResource(uiMask, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        uiTransitionedToSrv = true;
    }

    stateTracker->TransitionResource(leftEye, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    stateTracker->TransitionResource(rightEye, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    stateTracker->FlushBarriers(cmdList);

    UINT eyeW = resourceManager->GetWidth();
    UINT eyeH = resourceManager->GetHeight();
    if (eyeW == 0) eyeW = 1920;
    if (eyeH == 0) eyeH = 1080;

    bool osrDispatched = false;
    if (isStereoValid && transitionedDepth && osrReconstructor && osrParams && osrReconstructor->IsReady()) {
        D3D12_RESOURCE_DESC camDesc = {};
        D3D12_RESOURCE_DESC depthDesc = {};
        D3D12_RESOURCE_DESC eyeDesc = {};
        if (SafeGetResourceDesc(camTex, camDesc) &&
            SafeGetResourceDesc(depthTex, depthDesc) &&
            SafeGetResourceDesc(leftEye, eyeDesc)) {
            DXGI_FORMAT colorSrvFmt = camDesc.Format;
            switch (colorSrvFmt) {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:    colorSrvFmt = DXGI_FORMAT_R8G8B8A8_UNORM; break;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:    colorSrvFmt = DXGI_FORMAT_B8G8R8A8_UNORM; break;
                case DXGI_FORMAT_R10G10B10A2_TYPELESS: colorSrvFmt = DXGI_FORMAT_R10G10B10A2_UNORM; break;
                case DXGI_FORMAT_R16G16B16A16_TYPELESS: colorSrvFmt = DXGI_FORMAT_R16G16B16A16_FLOAT; break;
                default: break;
            }
            DXGI_FORMAT depthSrvFmt = DXGI_FORMAT_R32_FLOAT;
            switch (depthDesc.Format) {
                case DXGI_FORMAT_R32G8X24_TYPELESS:
                case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
                    depthSrvFmt = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                    break;
                case DXGI_FORMAT_R24G8_TYPELESS:
                case DXGI_FORMAT_D24_UNORM_S8_UINT:
                    depthSrvFmt = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                    break;
                case DXGI_FORMAT_R16_TYPELESS:
                case DXGI_FORMAT_D16_UNORM:
                case DXGI_FORMAT_R16_UNORM:
                    depthSrvFmt = DXGI_FORMAT_R16_UNORM;
                    break;
                default:
                    depthSrvFmt = DXGI_FORMAT_R32_FLOAT;
                    break;
            }
            DXGI_FORMAT eyeUavFmt = eyeDesc.Format;
            if (eyeUavFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) eyeUavFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
            else if (eyeUavFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) eyeUavFmt = DXGI_FORMAT_B8G8R8A8_UNORM;

            DX12OsrDispatchParams effectiveOsrParams = *osrParams;
            effectiveOsrParams.uiOverlayMode = uiTransitionedToSrv ? (uiSrvIsSrgb ? 2u : 1u) : 0u;
            osrDispatched = osrReconstructor->Dispatch(
                cmdList, frameIndex,
                camTex, colorSrvFmt,
                depthTex, depthSrvFmt,
                leftEye, rightEye, eyeUavFmt,
                eyeW, eyeH, effectiveOsrParams, fenceManager,
                uiTransitionedToSrv ? uiMask : nullptr,
                uiTransitionedToSrv ? uiSrvFmt : DXGI_FORMAT_UNKNOWN);
        }
    }

    if (outOsrExecuted) {
        *outOsrExecuted = osrDispatched;
    }

    if (!osrDispatched) {
        // Fallback / Tier 4 Depth Reprojection or Tier 5 Optical-Center Mono (stereo_reprojection.hlsl)
        resourceManager->BindDescriptorHeaps(cmdList);
        cmdList->SetComputeRootSignature(rootSig);
        cmdList->SetPipelineState(pso);
        cmdList->SetComputeRootDescriptorTable(0, resourceManager->GetCbvGpuHandle());
        cmdList->SetComputeRootDescriptorTable(1, resourceManager->GetSrvGpuHandle());
        cmdList->SetComputeRootDescriptorTable(2, resourceManager->GetUavGpuHandle());

        UINT dispatchX = (eyeW + 7) / 8;
        UINT dispatchY = (eyeH + 7) / 8;
        cmdList->Dispatch(dispatchX, dispatchY, 1);

        // UAV Barrier to ensure compute writes are visible before copy to swapchain
        D3D12_RESOURCE_BARRIER uavBarriers[2] = {};
        uavBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uavBarriers[0].UAV.pResource = leftEye;
        uavBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uavBarriers[1].UAV.pResource = rightEye;
        cmdList->ResourceBarrier(2, uavBarriers);
    }

    // Optional true-stereo 3D First-Person Katana & Hands Viewmodel pass (per-eye asymmetric OpenXR depth rasterization)
    if (renderFppViewmodel && fppPosePacket && device && leftEye && rightEye) {
        if (!m_fppViewmodel) {
            m_fppViewmodel = std::make_unique<DX12FppViewmodelRenderer>();
        }
        const float timeSec = static_cast<float>(GetTickCount64() % 3600000ULL) * 0.001f;
        m_fppViewmodel->Render(device.Get(), cmdList, leftEye, rightEye, *fppPosePacket, timeSec);
    }

    // If in-headset menu is active, draw it directly onto eye buffers in the same command list
    if (OverlayManager::GetInstance().IsOverlayVisible() && device) {
        DXGI_FORMAT rtvFmt = leftEye->GetDesc().Format;
        ImGuiDX12Integration::GetInstance().Initialize(device.Get(), rtvFmt);
        ImGuiDX12Integration::GetInstance().Render(device.Get(), cmdList, leftEye, rightEye);
    }

    // Transition Outputs for OpenXR Copy Source
    stateTracker->TransitionResource(leftEye, D3D12_RESOURCE_STATE_COPY_SOURCE);
    stateTracker->TransitionResource(rightEye, D3D12_RESOURCE_STATE_COPY_SOURCE);
    
    // Transition OpenXR swapchain images to COPY_DEST
    if (oxrLeftDest) {
        stateTracker->ForceResourceState(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
        stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (oxrRightDest) {
        stateTracker->ForceResourceState(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
        stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    stateTracker->FlushBarriers(cmdList);

    // Copy to OpenXR Swapchain (format/dimension-safe copy, MED-11)
    if (oxrLeftDest) {
        SafeCopyDX12Texture(cmdList, oxrLeftDest, leftEye);
    }
    if (oxrRightDest) {
        SafeCopyDX12Texture(cmdList, oxrRightDest, rightEye);
    }

    // Copy verified transparent UI surface into OpenXR HUD quad swapchain image AND/OR
    // sample 16 interior points for zero-stall fullscreen-menu vs sparse-HUD alpha classification (0x887A002B safe).
    if (uiMask && uiStateTracked) {
        DXGI_FORMAT probeFmt = DXGI_FORMAT_UNKNOWN;
        if (uiDescOk && uiDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
            uiDesc.Width >= 16u && uiDesc.Height >= 16u && uiDesc.SampleDesc.Count == 1u) {
            switch (uiDesc.Format) {
                case DXGI_FORMAT_R8G8B8A8_UNORM:
                case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                case DXGI_FORMAT_B8G8R8A8_UNORM:
                case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                    probeFmt = uiDesc.Format;
                    break;
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    probeFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
                    break;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    probeFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
                    break;
                default:
                    break;
            }
        }
        const bool doCopyHud = (oxrHudDest != nullptr);
        const bool doProbe = (probeFmt != DXGI_FORMAT_UNKNOWN && m_uiProbeReadback[frameIndex] != nullptr);
        if (doCopyHud || doProbe) {
            if (!uiTransitionedToSrv) {
                stateTracker->ForceResourceState(uiMask, uiInitialState);
            }
            stateTracker->TransitionResource(uiMask, D3D12_RESOURCE_STATE_COPY_SOURCE);
            if (doCopyHud) {
                stateTracker->ForceResourceState(oxrHudDest, D3D12_RESOURCE_STATE_COMMON);
                stateTracker->TransitionResource(oxrHudDest, D3D12_RESOURCE_STATE_COPY_DEST);
            }
            stateTracker->FlushBarriers(cmdList);

            if (doCopyHud) {
                SafeCopyDX12Texture(cmdList, oxrHudDest, uiMask);
            }
            if (doProbe) {
                static constexpr float kGrid[4] = { 0.22f, 0.41f, 0.59f, 0.78f };
                D3D12_TEXTURE_COPY_LOCATION srcLoc{};
                srcLoc.pResource = uiMask;
                srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                srcLoc.SubresourceIndex = 0;

                uint32_t sampleIdx = 0;
                for (uint32_t gy = 0; gy < 4u; ++gy) {
                    const UINT py = (std::min)(static_cast<UINT>(uiDesc.Height - 1u),
                                               static_cast<UINT>(kGrid[gy] * static_cast<float>(uiDesc.Height)));
                    for (uint32_t gx = 0; gx < 4u; ++gx) {
                        const UINT px = (std::min)(static_cast<UINT>(uiDesc.Width - 1u),
                                                   static_cast<UINT>(kGrid[gx] * static_cast<float>(uiDesc.Width)));
                        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
                        dstLoc.pResource = m_uiProbeReadback[frameIndex].Get();
                        dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        dstLoc.PlacedFootprint.Offset = static_cast<UINT64>(sampleIdx) * UI_PROBE_SAMPLE_STRIDE;
                        dstLoc.PlacedFootprint.Footprint.Format = probeFmt;
                        dstLoc.PlacedFootprint.Footprint.Width = 1;
                        dstLoc.PlacedFootprint.Footprint.Height = 1;
                        dstLoc.PlacedFootprint.Footprint.Depth = 1;
                        dstLoc.PlacedFootprint.Footprint.RowPitch = 256;

                        D3D12_BOX box{ px, py, 0, px + 1u, py + 1u, 1 };
                        cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &box);
                        ++sampleIdx;
                    }
                }
                m_uiProbePending[frameIndex] = true;
            }

            stateTracker->TransitionResource(uiMask, uiInitialState);
            if (doCopyHud) {
                stateTracker->TransitionResource(oxrHudDest, D3D12_RESOURCE_STATE_COMMON);
            }
        } else if (uiTransitionedToSrv) {
            stateTracker->TransitionResource(uiMask, uiInitialState);
        }
    }

    // Transition OpenXR swapchain images back to COMMON for OpenXR presentation
    if (oxrLeftDest) {
        stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
    }
    if (oxrRightDest) {
        stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
    }
    
    // Restore game inputs strictly to their observed prior states (never blindly force DEPTH_WRITE).
    stateTracker->TransitionResource(camTex, camInitialState);
    if (transitionedDepth) {
        stateTracker->TransitionResource(depthTex, depthObservedState);
    }
    stateTracker->FlushBarriers(cmdList);

    if (gpuProfiler) {
        gpuProfiler->EndPass(cmdList, frameIndex);
    }

    // Execute Command List
    HRESULT closeHr = cmdList->Close();
    if (FAILED(closeHr)) {
        LOG_ERROR("DX12StereoRenderer: cmdList->Close() failed (hr=0x%08X)", static_cast<unsigned>(closeHr));
        if (dredDiagnostics && device) {
            dredDiagnostics->LogDeviceRemovedDiagnostics(device.Get(), "RenderStereo::Close");
        }
        return false;
    }
    ID3D12CommandList* ppCommandLists[] = { cmdList };
    gameQueue->ExecuteCommandLists(1, ppCommandLists);

    if (device && FAILED(device->GetDeviceRemovedReason())) {
        if (dredDiagnostics) {
            dredDiagnostics->LogDeviceRemovedDiagnostics(device.Get(), "RenderStereo::ExecuteCommandLists");
        }
        m_isDegraded = true;
        return false;
    }

    // Signal Fence (GPU Lifetime tracking)
    m_frameFences[frameIndex] = fenceManager->Signal(gameQueue);
    
    return true;
}

} // namespace vrinject
