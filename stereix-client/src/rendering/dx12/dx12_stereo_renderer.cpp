#include "rendering/dx12/dx12_stereo_renderer.h"
#include "rendering/dx12/dx12_debug_dump.h"
#include "rendering/dx12/imgui_dx12_integration.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/subsystem_context.h"
#include "core/config_manager.h"
#include "core/overlay_manager.h"
#include "core/logger.h"
#include <algorithm>
#include <iostream>
#include <cassert>

namespace vrinject {

namespace {
bool TryGetQueueDeviceRaw(ID3D12CommandQueue* queue, ID3D12Device** outDevice) {
    if (!queue || !outDevice) return false;
    *outDevice = nullptr;
    if (!dx12_seh::HasPlausibleVtableSlot(queue, 7u)) {
        return false;
    }
    __try {
        HRESULT hr = queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(outDevice));
        return SUCCEEDED(hr) && (*outDevice != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outDevice = nullptr;
        return false;
    }
}

bool QueuesShareSameDevice(ID3D12CommandQueue* a, ID3D12CommandQueue* b) {
    if (!a || !b) return false;
    if (a == b) return true;
    ID3D12Device* devA = nullptr;
    ID3D12Device* devB = nullptr;
    const bool okA = TryGetQueueDeviceRaw(a, &devA);
    const bool okB = TryGetQueueDeviceRaw(b, &devB);
    const bool same = okA && okB && (devA == devB);
    if (devA) devA->Release();
    if (devB) devB->Release();
    return same;
}

uint64_t SafeFenceSignal(DX12FenceManager* fm, ID3D12CommandQueue* q) {
    if (!fm || !q) return 0;
    __try {
        return fm->Signal(q);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool SafeFenceWaitOnQueue(DX12FenceManager* fm, ID3D12CommandQueue* q, uint64_t val) {
    if (!fm || !q || val == 0) return false;
    __try {
        return fm->WaitOnQueue(q, val);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace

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
    if (!dx12_seh::SafeGetResourceDesc(dst, dstDesc) || !dx12_seh::SafeGetResourceDesc(src, srcDesc)) {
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
        return dx12_seh::SafeCopyResource(cmdList, dst, src);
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
    return dx12_seh::SafeCopyTextureRegion(cmdList, &dstLoc, 0, 0, 0, &srcLoc, &srcBox);
}

uint32_t DX12StereoRenderer::PrepareNextFrameSlot(DX12FenceManager* fenceManager) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint32_t slot = m_currentFrameIndex % MAX_FRAMES_IN_FLIGHT;
    if (fenceManager && m_frameFences[slot] != 0) {
        if (!fenceManager->WaitForFenceValue(m_frameFences[slot])) {
            const uint64_t completed = fenceManager->GetCompletedValue();
            if (completed != UINT64_MAX && completed < m_frameFences[slot]) {
                // GPU is still executing this slot: preserve retained refs, fence value, and allocator.
                m_preparedSlotIndex = slot;
                m_hasPreparedSlot = true;
                m_preparedSlotBusy = true;
                return slot;
            }
        }
        m_frameFences[slot] = 0;
    }
    ++m_currentFrameIndex;
    m_inFlightCam[slot].Reset();
    m_inFlightDepth[slot].Reset();
    m_inFlightUi[slot].Reset();
    m_preparedSlotIndex = slot;
    m_hasPreparedSlot = true;
    m_preparedSlotBusy = false;
    return slot;
}

void DX12StereoRenderer::ClearInFlightGameResources() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_videoRecorder && m_videoRecorder->IsRecording()) {
        m_videoRecorder->Stop(nullptr, false);
        if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
            cfgMgr->SetVideoCaptureActive(false);
        }
    }
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_inFlightCam[i].Reset();
        m_inFlightDepth[i].Reset();
        m_inFlightUi[i].Reset();
        m_uiProbePending[i] = false;
        m_frameFences[i] = 0;
        if (m_commandAllocators[i]) {
            HRESULT allocHr = S_OK;
            if (!dx12_seh::SafeCommandAllocatorReset(m_commandAllocators[i].Get(), &allocHr)) {
                if (m_commandLists[i]) {
                    dx12_seh::SafeCommandListClose(m_commandLists[i].Get());
                    dx12_seh::SafeCommandAllocatorReset(m_commandAllocators[i].Get(), &allocHr);
                }
            }
        }
    }
    m_hasPreparedSlot = false;
    m_preparedSlotBusy = false;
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

        // Zero-stall 32-point semantic multi-zone UI alpha probe readback buffer (16 KB per slot, 512-byte D3D12 placement stride)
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
    if (m_videoRecorder) {
        m_videoRecorder->Stop(nullptr, false);
        m_videoRecorder.reset();
    }
    m_fppViewmodel.reset();
    m_pendingDumpCapture.reset();
    m_pendingDumpRecorded = false;
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_inFlightCam[i].Reset();
        m_inFlightDepth[i].Reset();
        m_inFlightUi[i].Reset();
        m_commandLists[i].Reset();
        m_commandAllocators[i].Reset();
        m_uiProbeReadback[i].Reset();
        m_uiProbePending[i] = false;
    }
    m_lastUiOpaqueSamples = 0;
    m_lastUiSolidSamples = 0;
    m_lastUiZones = UiZoneOccupancy{};
    m_lastUiProbeValid = false;
    m_hasPreparedSlot = false;
    m_preparedSlotBusy = false;
    m_currentFrameIndex = 0;
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_frameFences[i] = 0;
    }
}

bool DX12StereoRenderer::GetLastUiAlphaCoverage(uint32_t& outOpaqueSamples, uint32_t& outSolidSamples, uint32_t& outTotalSamples) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    outOpaqueSamples = m_lastUiOpaqueSamples;
    outSolidSamples = m_lastUiSolidSamples;
    outTotalSamples = UI_PROBE_INTERIOR_COUNT;
    return m_lastUiProbeValid;
}

bool DX12StereoRenderer::GetLastUiZoneOccupancy(UiZoneOccupancy& outZones) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    outZones = m_lastUiZones;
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
    const VrFramePosePacket* fppPosePacket,
    bool renderMenuHands,
    const MenuHandBeams* menuHandBeams,
    const HandRigVisualFrame* handRigVisual) 
{
    if (outOsrExecuted) *outOsrExecuted = false;
    if (!gameQueue || !resourceManager || !psoCache || !stateTracker || !fenceManager) return false;

    // Synchronization Contract: prefer executing on OpenXR's bound queue, and synchronize with
    // Dx12LifecycleManager's active game swapchain queue via GPU fences whenever they differ on the same device.
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> mainQueue = Dx12LifecycleManager::Get().GetMainQueueComPtr();

    std::lock_guard<std::mutex> lock(m_mutex);

    bool crossQueueSync = false;
    static ID3D12CommandQueue* s_lastLoggedMainQueue = nullptr;
    static ID3D12CommandQueue* s_lastLoggedGameQueue = nullptr;
    if (!mainQueue || mainQueue.Get() == gameQueue) {
        m_isDegraded = false;
        crossQueueSync = false;
    } else if (QueuesShareSameDevice(mainQueue.Get(), gameQueue) && fenceManager->GetFence() != nullptr) {
        m_isDegraded = false;
        crossQueueSync = true;
        if (s_lastLoggedMainQueue != mainQueue.Get() || s_lastLoggedGameQueue != gameQueue) {
            s_lastLoggedMainQueue = mainQueue.Get();
            s_lastLoggedGameQueue = gameQueue;
            LOG_INFO("DX12StereoRenderer: Active game queue (%p) differs from OpenXR bound queue (%p) on same device; enabling GPU cross-queue fence sync.",
                     mainQueue.Get(), gameQueue);
        }
    } else {
        m_isDegraded = true;
        crossQueueSync = false;
        if (s_lastLoggedMainQueue != mainQueue.Get() || s_lastLoggedGameQueue != gameQueue) {
            s_lastLoggedMainQueue = mainQueue.Get();
            s_lastLoggedGameQueue = gameQueue;
            LOG_WARN("DX12StereoRenderer: Active game queue (%p) incompatible with OpenXR bound queue (%p); degrading to monoscopic fallback.",
                     mainQueue.Get(), gameQueue);
        }
    }

    // Frame Sequence: consume prepared slot (already fence-waited before descriptor update) or advance safely
    uint32_t frameIndex = 0;
    if (m_hasPreparedSlot) {
        frameIndex = m_preparedSlotIndex;
        m_hasPreparedSlot = false;
        if (m_preparedSlotBusy) {
            m_preparedSlotBusy = false;
            return false;
        }
    } else {
        const uint32_t slot = m_currentFrameIndex % MAX_FRAMES_IN_FLIGHT;
        if (fenceManager && m_frameFences[slot] != 0) {
            if (!fenceManager->WaitForFenceValue(m_frameFences[slot])) {
                const uint64_t completed = fenceManager->GetCompletedValue();
                if (completed != UINT64_MAX && completed < m_frameFences[slot]) {
                    return false;
                }
            }
            m_frameFences[slot] = 0;
        }
        ++m_currentFrameIndex;
        frameIndex = slot;
        m_inFlightCam[frameIndex].Reset();
        m_inFlightDepth[frameIndex].Reset();
        m_inFlightUi[frameIndex].Reset();
    }

    // Consume completed zero-stall 32-point semantic multi-zone UI alpha probe from this already-fenced frame slot
    if (m_uiProbePending[frameIndex] && m_uiProbeReadback[frameIndex]) {
        D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(UI_PROBE_SAMPLE_COUNT * UI_PROBE_SAMPLE_STRIDE) };
        void* mapped = nullptr;
        if (SUCCEEDED(m_uiProbeReadback[frameIndex]->Map(0, &readRange, &mapped)) && mapped) {
            const auto* bytes = static_cast<const uint8_t*>(mapped);
            UiZoneOccupancy zones{};
            zones.valid = true;
            auto accumulate = [&](uint32_t startIdx, uint32_t count, uint32_t& outOpaque, uint32_t& outSolid) {
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t idx = startIdx + i;
                    const size_t off = static_cast<size_t>(idx) * static_cast<size_t>(UI_PROBE_SAMPLE_STRIDE);
                    const uint8_t alpha = bytes[off + 3u];
                    if (alpha >= 48u) ++outOpaque;
                    if (alpha >= 200u) ++outSolid;
                }
            };
            accumulate(0u, 16u, zones.interiorOpaque, zones.interiorSolid);
            accumulate(16u, 5u, zones.subtitleOpaque, zones.subtitleSolid);
            accumulate(21u, 4u, zones.objectiveOpaque, zones.objectiveSolid);
            accumulate(25u, 3u, zones.lowerLeftOpaque, zones.lowerLeftSolid);
            accumulate(28u, 3u, zones.lowerRightOpaque, zones.lowerRightSolid);
            accumulate(31u, 1u, zones.outerBackdropOpaque, zones.outerBackdropSolid);

            D3D12_RANGE writtenRange{ 0, 0 };
            m_uiProbeReadback[frameIndex]->Unmap(0, &writtenRange);
            m_lastUiOpaqueSamples = zones.interiorOpaque;
            m_lastUiSolidSamples = zones.interiorSolid;
            m_lastUiZones = zones;
            m_lastUiProbeValid = true;
        }
        m_uiProbePending[frameIndex] = false;
    }

    ID3D12CommandAllocator* allocator = m_commandAllocators[frameIndex].Get();
    ID3D12GraphicsCommandList* cmdList = m_commandLists[frameIndex].Get();
    HRESULT allocHr = S_OK;
    if (!dx12_seh::SafeCommandAllocatorReset(allocator, &allocHr)) {
        // Recover if a prior frame aborted mid-recording before Close()
        dx12_seh::SafeCommandListClose(cmdList);
        if (!dx12_seh::SafeCommandAllocatorReset(allocator, &allocHr)) {
            LOG_WARN("DX12StereoRenderer: CommandAllocator[%u]->Reset() failed (hr=0x%08X); skipping frame safely.",
                     frameIndex, static_cast<unsigned>(allocHr));
            stateTracker->ClearPendingBarriers();
            return false;
        }
    }
    HRESULT resetHr = S_OK;
    if (!dx12_seh::SafeCommandListReset(cmdList, allocator, nullptr, &resetHr)) {
        dx12_seh::SafeCommandListClose(cmdList);
        if (!dx12_seh::SafeCommandListReset(cmdList, allocator, nullptr, &resetHr)) {
            LOG_WARN("DX12StereoRenderer: cmdList[%u]->Reset() failed (hr=0x%08X); skipping frame safely.",
                     frameIndex, static_cast<unsigned>(resetHr));
            stateTracker->ClearPendingBarriers();
            return false;
        }
    }

    // Ensure command list is NEVER left open in recording state if an error or exception aborts mid-frame.
    struct ScopedCommandListClose {
        ID3D12GraphicsCommandList* cl = nullptr;
        DX12ResourceStateTracker* st = nullptr;
        bool closed = false;
        ~ScopedCommandListClose() {
            if (!closed) {
                if (cl) dx12_seh::SafeCommandListClose(cl);
                if (st) st->ClearPendingBarriers();
            }
        }
    } cmdCloseGuard{cmdList, stateTracker, false};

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
        dx12_seh::SafeCommandListClose(cmdList);
        cmdCloseGuard.closed = true;
        return true;
    }

    Microsoft::WRL::ComPtr<ID3D12Resource> retainedCam;
    if (!DX12BarrierBridge::SafeRetainTrackedResource(camTex, retainedCam)) {
        ID3D12Resource* bb = Dx12LifecycleManager::Get().GetBackBuffer();
        if (bb && bb != camTex && DX12BarrierBridge::SafeRetainTrackedResource(bb, retainedCam)) {
            camTex = bb;
        } else {
            LOG_WARN("DX12StereoRenderer: Camera texture %p not retained/alive; skipping frame safely.", camTex);
            dx12_seh::SafeCommandListClose(cmdList);
            cmdCloseGuard.closed = true;
            return false;
        }
    }
    m_inFlightCam[frameIndex] = retainedCam;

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
            if (dx12_seh::SafeGetResourceDesc(camTex, camDesc) &&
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
        if (dx12_seh::SafeGetResourceDesc(depthTex, dDesc)) {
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

    Microsoft::WRL::ComPtr<ID3D12Resource> retainedDepth;
    if (isStereoValid && depthTex && depthTex != camTex) {
        if (!DX12BarrierBridge::SafeRetainTrackedResource(depthTex, retainedDepth)) {
            LOG_WARN("DX12StereoRenderer: Depth resource %p released/aliased concurrently before barrier; falling back to mono.", depthTex);
            DX12BarrierBridge::OnResourceReleased(depthTex);
            resourceManager->DisableStereoDepthForSlot(frameIndex);
            isStereoValid = false;
            hasKnownDepthState = false;
            depthTex = camTex;
        }
    }
    m_inFlightDepth[frameIndex] = retainedDepth;

    const bool uiIsOwnedSnapshot = (uiMask != nullptr) && DX12UiSurfaceBridge::IsOwnedUiSnapshotResource(uiMask);
    Microsoft::WRL::ComPtr<ID3D12Resource> retainedUi;
    if (uiMask && uiMask != camTex) {
        bool uiRetainedOk = false;
        if (uiIsOwnedSnapshot) {
            if (dx12_seh::SafeAddRefResource(uiMask)) {
                retainedUi.Attach(uiMask);
                uiRetainedOk = true;
            }
        } else {
            uiRetainedOk = DX12BarrierBridge::SafeRetainTrackedResource(uiMask, retainedUi);
        }
        if (!uiRetainedOk) {
            DX12BarrierBridge::OnResourceReleased(uiMask);
            resourceManager->DisableUiOverlayForSlot(frameIndex);
            uiMask = nullptr;
        }
    }
    m_inFlightUi[frameIndex] = retainedUi;

    bool canRunShader = (hasPso && leftEye && rightEye && camTex);
    if (!canRunShader) {
        if (camTex && oxrLeftDest && oxrRightDest) {
            stateTracker->ForceResourceState(camTex, camInitialState);
            stateTracker->TransitionResource(camTex, D3D12_RESOURCE_STATE_COPY_SOURCE);
            stateTracker->ForceResourceState(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COPY_DEST);
            stateTracker->ForceResourceState(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COPY_DEST);
            ID3D12Resource* preCopyFault = nullptr;
            if (!stateTracker->FlushBarriers(cmdList, &preCopyFault)) {
                if (preCopyFault) DX12BarrierBridge::OnResourceReleased(preCopyFault);
                stateTracker->ClearPendingBarriers();
                dx12_seh::SafeCommandListClose(cmdList);
                cmdCloseGuard.closed = true;
                return false;
            }

            SafeCopyDX12Texture(cmdList, oxrLeftDest, camTex);
            SafeCopyDX12Texture(cmdList, oxrRightDest, camTex);

            stateTracker->TransitionResource(camTex, camInitialState);
            stateTracker->TransitionResource(oxrLeftDest, D3D12_RESOURCE_STATE_COMMON);
            stateTracker->TransitionResource(oxrRightDest, D3D12_RESOURCE_STATE_COMMON);
            ID3D12Resource* postCopyFault = nullptr;
            if (!stateTracker->FlushBarriers(cmdList, &postCopyFault)) {
                if (postCopyFault) DX12BarrierBridge::OnResourceReleased(postCopyFault);
                stateTracker->ClearPendingBarriers();
                dx12_seh::SafeCommandListClose(cmdList);
                cmdCloseGuard.closed = true;
                return false;
            }
        }
        dx12_seh::SafeCommandListClose(cmdList);
        cmdCloseGuard.closed = true;
        if (crossQueueSync) {
            const uint64_t preSyncVal = SafeFenceSignal(fenceManager, mainQueue.Get());
            if (preSyncVal == 0 || !SafeFenceWaitOnQueue(fenceManager, gameQueue, preSyncVal)) {
                static bool s_loggedPreSyncWarn = false;
                if (!s_loggedPreSyncWarn) {
                    s_loggedPreSyncWarn = true;
                    LOG_WARN("DX12StereoRenderer: Cross-queue pre-execute fence sync failed (main=%p, game=%p).",
                             mainQueue.Get(), gameQueue);
                }
                m_isDegraded = true;
            }
        }
        ID3D12CommandList* ppCommandLists[] = { cmdList };
        dx12_seh::SafeExecuteCommandLists(gameQueue, 1, ppCommandLists);
        m_frameFences[frameIndex] = fenceManager->Signal(gameQueue);
        if (crossQueueSync && m_frameFences[frameIndex] != 0) {
            SafeFenceWaitOnQueue(fenceManager, mainQueue.Get(), m_frameFences[frameIndex]);
        }
        return false;
    }

    const auto preFrameStateSnapshot = stateTracker->CaptureStatesSnapshot();
    bool frameRecorded = false;
    int recordedVideoSlotForSubmit = -1;
    for (int attempt = 0; attempt < 2 && !frameRecorded; ++attempt) {
        if (attempt > 0) {
            stateTracker->RestoreStatesSnapshot(preFrameStateSnapshot);
            isStereoValid = false;
            hasKnownDepthState = false;
            depthTex = camTex;
            uiMask = nullptr;
            resourceManager->DisableStereoDepthForSlot(frameIndex);
            resourceManager->DisableUiOverlayForSlot(frameIndex);
            m_inFlightDepth[frameIndex].Reset();
            m_inFlightUi[frameIndex].Reset();
        }

        auto handleFaultedBarrier = [&](ID3D12Resource* faultResource, const char* stageTag) -> bool {
            if (faultResource != nullptr) {
                DX12BarrierBridge::OnResourceReleased(faultResource);
            }
            resourceManager->DisableStereoDepthForSlot(frameIndex);
            resourceManager->DisableUiOverlayForSlot(frameIndex);
            m_inFlightDepth[frameIndex].Reset();
            m_inFlightUi[frameIndex].Reset();
            if (faultResource == camTex) {
                m_inFlightCam[frameIndex].Reset();
            }
            stateTracker->ClearPendingBarriers();
            dx12_seh::SafeCommandListClose(cmdList);

            const bool canRetryMono = (attempt == 0 && faultResource != camTex && camTex != nullptr);
            if (canRetryMono) {
                HRESULT retryResetHr = S_OK;
                if (dx12_seh::SafeCommandListReset(cmdList, allocator, nullptr, &retryResetHr)) {
                    LOG_WARN("DX12StereoRenderer: Retrying frame in clean mono after barrier fault in %s (faultRes=%p).",
                             stageTag ? stageTag : "FlushBarriers", faultResource);
                    return true;
                }
            }

            cmdCloseGuard.closed = true;
            LOG_WARN("DX12StereoRenderer: Aborted poisoned command list during %s (faultRes=%p); skipping GPU submission.",
                     stageTag ? stageTag : "FlushBarriers", faultResource);
            return false;
        };

    if (gpuProfiler) {
        gpuProfiler->BeginPass(cmdList, frameIndex);
    }

    stateTracker->TransitionResource(leftEye, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    stateTracker->TransitionResource(rightEye, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    stateTracker->ForceResourceState(camTex, camInitialState);
    stateTracker->TransitionResource(camTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    ID3D12Resource* faultResource = nullptr;
    if (!stateTracker->FlushBarriers(cmdList, &faultResource)) {
        if (handleFaultedBarrier(faultResource, "camTex pre-barrier")) {
            continue;
        }
        return false;
    }

    bool transitionedDepth = isStereoValid && depthTex && depthTex != camTex && hasKnownDepthState;
    if (transitionedDepth) {
        stateTracker->ForceResourceState(depthTex, depthObservedState);
        stateTracker->TransitionResource(depthTex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (!stateTracker->FlushBarriers(cmdList, &faultResource)) {
            if (handleFaultedBarrier(faultResource ? faultResource : depthTex, "depthTex pre-barrier")) {
                continue;
            }
            return false;
        }
    }

    // Inspect optional verified transparent UI RT (used for in-shader stereo 3D HUD fallback and/or 16-pt alpha probe)
    bool uiStateTracked = false;
    bool uiTransitionedToSrv = false;
    D3D12_RESOURCE_STATES uiInitialState = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_DESC uiDesc{};
    bool uiDescOk = false;
    DXGI_FORMAT uiSrvFmt = DXGI_FORMAT_UNKNOWN;
    bool uiSrvIsSrgb = false;
    if (uiMask && uiMask != camTex &&
        (uiIsOwnedSnapshot || DX12BarrierBridge::TryGetTrackedResourceState(uiMask, 0, uiInitialState))) {
        if (uiIsOwnedSnapshot) {
            uiInitialState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }
        uiStateTracked = true;
        uiDescOk = dx12_seh::SafeGetResourceDesc(uiMask, uiDesc);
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
        if (stateTracker->FlushBarriers(cmdList, &faultResource)) {
            uiTransitionedToSrv = true;
        } else {
            if (handleFaultedBarrier(faultResource ? faultResource : uiMask, "uiMask SRV barrier")) {
                continue;
            }
            return false;
        }
    }

    UINT eyeW = resourceManager->GetWidth();
    UINT eyeH = resourceManager->GetHeight();
    if (eyeW == 0) eyeW = 1920;
    if (eyeH == 0) eyeH = 1080;

    bool osrDispatched = false;
    if (isStereoValid && transitionedDepth && osrReconstructor && osrParams && osrReconstructor->IsReady()) {
        D3D12_RESOURCE_DESC camDesc = {};
        D3D12_RESOURCE_DESC depthDesc = {};
        D3D12_RESOURCE_DESC eyeDesc = {};
        if (dx12_seh::SafeGetResourceDesc(camTex, camDesc) &&
            dx12_seh::SafeGetResourceDesc(depthTex, depthDesc) &&
            dx12_seh::SafeGetResourceDesc(leftEye, eyeDesc)) {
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
        dx12_seh::SafeDispatchCompute(cmdList, dispatchX, dispatchY, 1);

        // UAV Barrier to ensure compute writes are visible before copy to swapchain
        D3D12_RESOURCE_BARRIER uavBarriers[2] = {};
        uavBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uavBarriers[0].UAV.pResource = leftEye;
        uavBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uavBarriers[1].UAV.pResource = rightEye;
        dx12_seh::SafeRecordResourceBarriers(cmdList, 2, uavBarriers);
    }

    // Optional true-stereo 3D First-Person Katana & Hands Viewmodel pass (per-eye asymmetric OpenXR depth rasterization)
    if (renderFppViewmodel && isStereoValid && fppPosePacket && device && leftEye && rightEye) {
        if (!m_fppViewmodel) {
            m_fppViewmodel = std::make_unique<DX12FppViewmodelRenderer>();
        }
        const float timeSec = static_cast<float>(GetTickCount64() % 3600000ULL) * 0.001f;
        m_fppViewmodel->Render(device.Get(), cmdList, leftEye, rightEye, *fppPosePacket, timeSec, true);
    }

    // If in-headset menu is active, draw it directly onto eye buffers in the same command list
    if (OverlayManager::GetInstance().IsOverlayVisible() && device) {
        D3D12_RESOURCE_DESC eyeRtvDesc{};
        if (dx12_seh::SafeGetResourceDesc(leftEye, eyeRtvDesc)) {
            ImGuiDX12Integration::GetInstance().Initialize(device.Get(), eyeRtvDesc.Format);
            ImGuiDX12Integration::GetInstance().Render(device.Get(), cmdList, leftEye, rightEye);
        }
    }

    // Stereoscopic 3D controller-tracked Menu/Flat-Screen VR Hands or Opt-In Tracked Hand Interaction Rig
    const bool drawHandRig =
        (!renderFppViewmodel) &&
        (renderMenuHands ||
         (handRigVisual && handRigVisual->enabled &&
          (handRigVisual->hands[0].visible || handRigVisual->hands[1].visible)));
    if (drawHandRig && fppPosePacket && device && leftEye && rightEye) {
        if (!m_fppViewmodel) {
            m_fppViewmodel = std::make_unique<DX12FppViewmodelRenderer>();
        }
        const float timeSec = static_cast<float>(GetTickCount64() % 3600000ULL) * 0.001f;
        m_fppViewmodel->Render(
            device.Get(), cmdList, leftEye, rightEye, *fppPosePacket, timeSec,
            true, ViewmodelRenderMode::MenuHands,
            renderMenuHands ? menuHandBeams : nullptr,
            handRigVisual);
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
    if (!stateTracker->FlushBarriers(cmdList, &faultResource)) {
        if (handleFaultedBarrier(faultResource, "copy pre-barrier")) {
            continue;
        }
        return false;
    }

    // Copy to OpenXR Swapchain (format/dimension-safe copy, MED-11)
    if (oxrLeftDest) {
        SafeCopyDX12Texture(cmdList, oxrLeftDest, leftEye);
    }
    if (oxrRightDest) {
        SafeCopyDX12Texture(cmdList, oxrRightDest, rightEye);
    }

    // Async zero-VRAM H.264 MP4 VR eye video capture (Ctrl+F11) — zero extra barriers (leftEye is already COPY_SOURCE)
    struct ScopedVideoSlotGuard {
        DX12VideoRecorder* rec = nullptr;
        int slot = -1;
        void Commit(uint64_t fenceVal) {
            if (rec && slot >= 0) {
                rec->MarkSlotSubmitted(slot, fenceVal);
                slot = -1;
            }
        }
        ~ScopedVideoSlotGuard() {
            if (rec && slot >= 0) {
                rec->CancelPendingSlot(slot);
            }
        }
    };
    if (m_videoRecorder) {
        m_videoRecorder->PollCompletedCopies(fenceManager);
    }
    int recordedVideoSlot = -1;
    if (attempt == 0 && device && leftEye) {
        if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
            if (cfgMgr->IsVideoCaptureActive()) {
                if (!m_videoRecorder) {
                    m_videoRecorder = std::make_unique<DX12VideoRecorder>();
                }
                const DXGI_FORMAT targetFmt = resourceManager->GetTargetFormat();
                const bool targetIsSrgb = (targetFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                           targetFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
                const bool eyesLinear = (targetFmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ||
                                        (cfgMgr->GetConfig().srgbCorrection && !targetIsSrgb);
                const std::string recDir = cfgMgr->GetModuleDir().empty()
                    ? std::string("debug_dumps")
                    : (cfgMgr->GetModuleDir() + "\\debug_dumps");
                bool autoStopped = false;
                recordedVideoSlot = m_videoRecorder->RecordEyeCopyIfDue(
                    device.Get(), cmdList, leftEye, eyesLinear, recDir, autoStopped);
                if (autoStopped) {
                    cfgMgr->SetVideoCaptureActive(false);
                }
            } else if (m_videoRecorder && m_videoRecorder->IsRecording()) {
                m_videoRecorder->Stop(fenceManager, true);
            }
        }
    }
    ScopedVideoSlotGuard videoSlotGuard{ m_videoRecorder.get(), recordedVideoSlot };

    // Phase 0.5: One-shot on-demand eye/color/depth PNG dump (0 persistent VRAM)
    if (attempt == 0 && device) {
        if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
            if (cfgMgr->ConsumeDebugDumpRequest()) {
                m_pendingDumpCapture = std::make_unique<DX12DebugDumpCapture>();
                m_pendingDumpRecorded = false;
                m_pendingDumpDir = cfgMgr->GetModuleDir().empty()
                    ? std::string("debug_dumps")
                    : (cfgMgr->GetModuleDir() + "\\debug_dumps");
                const DXGI_FORMAT targetFmt = resourceManager->GetTargetFormat();
                const bool targetIsSrgb = (targetFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                           targetFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
                m_pendingDumpEyesLinear = (targetFmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ||
                                          (cfgMgr->GetConfig().srgbCorrection && !targetIsSrgb);
                m_pendingDumpDepthRevZ = cam.reversedZ || (depth.convention == DepthConvention::ReverseZ) ||
                                         cfgMgr->GetConfig().reverseZ;
                m_pendingDumpNear = (osrParams && osrParams->nearPlane > 0.001f) ? osrParams->nearPlane : 0.1f;
                m_pendingDumpFar = (osrParams && osrParams->farPlane > m_pendingDumpNear) ? osrParams->farPlane : 1000.0f;

                if (leftEye) {
                    m_pendingDumpCapture->PrepareAndRecordCopy(device.Get(), cmdList, leftEye, m_pendingDumpCapture->leftEye);
                }
                if (rightEye) {
                    m_pendingDumpCapture->PrepareAndRecordCopy(device.Get(), cmdList, rightEye, m_pendingDumpCapture->rightEye);
                }
                stateTracker->TransitionResource(camTex, D3D12_RESOURCE_STATE_COPY_SOURCE);
                if (transitionedDepth) {
                    stateTracker->TransitionResource(depthTex, D3D12_RESOURCE_STATE_COPY_SOURCE);
                }
                if (stateTracker->FlushBarriers(cmdList, &faultResource)) {
                    m_pendingDumpCapture->PrepareAndRecordCopy(device.Get(), cmdList, camTex, m_pendingDumpCapture->gameColor);
                    if (transitionedDepth) {
                        m_pendingDumpCapture->PrepareAndRecordCopy(device.Get(), cmdList, depthTex, m_pendingDumpCapture->gameDepth);
                    }
                    m_pendingDumpRecorded = true;
                } else {
                    m_pendingDumpCapture.reset();
                    if (handleFaultedBarrier(faultResource, "debug dump copy pre-barrier")) {
                        continue;
                    }
                    return false;
                }
            }
        }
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
            const bool uiBarrierOk = stateTracker->FlushBarriers(cmdList, &faultResource);
            if (!uiBarrierOk) {
                if (handleFaultedBarrier(faultResource ? faultResource : uiMask, "uiMask copy/probe barrier")) {
                    continue;
                }
                return false;
            }

            if (uiBarrierOk) {
                if (doCopyHud) {
                    SafeCopyDX12Texture(cmdList, oxrHudDest, uiMask);
                }
                if (doProbe) {
                    struct ProbeUv { float u; float v; };
                    static constexpr ProbeUv kProbeCoords[UI_PROBE_SAMPLE_COUNT] = {
                        // [0..15] 4x4 interior grid (backdrop / modal detection)
                        {0.22f, 0.22f}, {0.41f, 0.22f}, {0.59f, 0.22f}, {0.78f, 0.22f},
                        {0.22f, 0.41f}, {0.41f, 0.41f}, {0.59f, 0.41f}, {0.78f, 0.41f},
                        {0.22f, 0.59f}, {0.41f, 0.59f}, {0.59f, 0.59f}, {0.78f, 0.59f},
                        {0.22f, 0.78f}, {0.41f, 0.78f}, {0.59f, 0.78f}, {0.78f, 0.78f},
                        // [16..20] Lower-center dialogue subtitle band
                        {0.32f, 0.83f}, {0.41f, 0.85f}, {0.50f, 0.84f}, {0.59f, 0.85f}, {0.68f, 0.83f},
                        // [21..24] Right-peripheral objective & tutorial instruction band
                        {0.72f, 0.42f}, {0.82f, 0.44f}, {0.90f, 0.46f}, {0.80f, 0.52f},
                        // [25..27] Lower-left survival / vitals peripheral zone
                        {0.06f, 0.88f}, {0.14f, 0.88f}, {0.22f, 0.90f},
                        // [28..30] Lower-right combat / currency peripheral zone
                        {0.78f, 0.90f}, {0.86f, 0.88f}, {0.94f, 0.88f},
                        // [31] Outer backdrop / dimmed curtain corner
                        {0.04f, 0.06f}
                    };
                    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
                    srcLoc.pResource = uiMask;
                    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    srcLoc.SubresourceIndex = 0;

                    bool probeOk = true;
                    for (uint32_t sampleIdx = 0; sampleIdx < UI_PROBE_SAMPLE_COUNT; ++sampleIdx) {
                        const UINT px = (std::min)(static_cast<UINT>(uiDesc.Width - 1u),
                                                   static_cast<UINT>(kProbeCoords[sampleIdx].u * static_cast<float>(uiDesc.Width)));
                        const UINT py = (std::min)(static_cast<UINT>(uiDesc.Height - 1u),
                                                   static_cast<UINT>(kProbeCoords[sampleIdx].v * static_cast<float>(uiDesc.Height)));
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
                        if (!dx12_seh::SafeCopyTextureRegion(cmdList, &dstLoc, 0, 0, 0, &srcLoc, &box)) {
                            probeOk = false;
                            break;
                        }
                    }
                    m_uiProbePending[frameIndex] = probeOk;
                }

                stateTracker->TransitionResource(uiMask, uiInitialState);
                if (doCopyHud) {
                    stateTracker->TransitionResource(oxrHudDest, D3D12_RESOURCE_STATE_COMMON);
                }
            } else if (doCopyHud) {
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
    if (!stateTracker->FlushBarriers(cmdList, &faultResource)) {
        if (handleFaultedBarrier(faultResource, "post-render restore barrier")) {
            continue;
        }
        return false;
    }

    if (gpuProfiler) {
        gpuProfiler->EndPass(cmdList, frameIndex);
    }
    recordedVideoSlotForSubmit = videoSlotGuard.slot;
    videoSlotGuard.slot = -1; // Ownership transfers across loop boundary; tagged after Signal()
    frameRecorded = true;
    }

    // Ensure slot is cancelled cleanly if ExecuteCommandLists fails before Signal()
    struct ScopedPostLoopVideoGuard {
        DX12VideoRecorder* rec = nullptr;
        int slot = -1;
        void Commit(uint64_t fenceVal) {
            if (rec && slot >= 0) {
                rec->MarkSlotSubmitted(slot, fenceVal);
                slot = -1;
            }
        }
        ~ScopedPostLoopVideoGuard() {
            if (rec && slot >= 0) {
                rec->CancelPendingSlot(slot);
            }
        }
    } postLoopVideoGuard{ m_videoRecorder.get(), recordedVideoSlotForSubmit };

    // Execute Command List
    HRESULT closeHr = S_OK;
    if (!dx12_seh::SafeCommandListClose(cmdList, &closeHr)) {
        cmdCloseGuard.closed = true;
        LOG_ERROR("DX12StereoRenderer: cmdList->Close() failed (hr=0x%08X)", static_cast<unsigned>(closeHr));
        if (dredDiagnostics && device) {
            dredDiagnostics->LogDeviceRemovedDiagnostics(device.Get(), "RenderStereo::Close");
        }
        return false;
    }
    cmdCloseGuard.closed = true;
    if (crossQueueSync) {
        const uint64_t preSyncVal = SafeFenceSignal(fenceManager, mainQueue.Get());
        if (preSyncVal == 0 || !SafeFenceWaitOnQueue(fenceManager, gameQueue, preSyncVal)) {
            static bool s_loggedStereoPreSyncWarn = false;
            if (!s_loggedStereoPreSyncWarn) {
                s_loggedStereoPreSyncWarn = true;
                LOG_WARN("DX12StereoRenderer: Cross-queue pre-execute stereo fence sync failed (main=%p, game=%p).",
                         mainQueue.Get(), gameQueue);
            }
            m_isDegraded = true;
        }
    }
    ID3D12CommandList* ppCommandLists[] = { cmdList };
    if (!dx12_seh::SafeExecuteCommandLists(gameQueue, 1, ppCommandLists)) {
        LOG_ERROR("DX12StereoRenderer: ExecuteCommandLists faulted under SEH; skipping fence signal for frame.");
        return false;
    }

    if (device && FAILED(device->GetDeviceRemovedReason())) {
        if (dredDiagnostics) {
            dredDiagnostics->LogDeviceRemovedDiagnostics(device.Get(), "RenderStereo::ExecuteCommandLists");
        }
        m_isDegraded = true;
        return false;
    }

    // Signal Fence (GPU Lifetime tracking)
    m_frameFences[frameIndex] = fenceManager->Signal(gameQueue);
    postLoopVideoGuard.Commit(m_frameFences[frameIndex]);
    if (crossQueueSync && m_frameFences[frameIndex] != 0) {
        SafeFenceWaitOnQueue(fenceManager, mainQueue.Get(), m_frameFences[frameIndex]);
    }

    if (m_pendingDumpCapture && m_pendingDumpRecorded) {
        if (m_frameFences[frameIndex] != 0) {
            fenceManager->WaitForFenceValue(m_frameFences[frameIndex]);
        }
        m_pendingDumpCapture->SaveAllPngs(
            m_pendingDumpDir, m_pendingDumpEyesLinear,
            m_pendingDumpDepthRevZ, m_pendingDumpNear, m_pendingDumpFar);
        m_pendingDumpCapture.reset();
        m_pendingDumpRecorded = false;
    }
    
    return true;
}

} // namespace vrinject
