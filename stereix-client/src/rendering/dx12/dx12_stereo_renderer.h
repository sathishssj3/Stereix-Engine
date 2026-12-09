#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <mutex>
#include "heuristics/camera_snapshot.h"
#include "heuristics/depth_snapshot.h"
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_pipeline_state_cache.h"
#include "rendering/dx12/dx12_resource_state_tracker.h"
#include "rendering/dx12/dx12_stereo_resource_manager.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/dx12/dx12_gpu_profiler.h"
#include "rendering/dx12/dx12_dred_diagnostics.h"
#include "rendering/dx12/dx12_osr_reconstructor.h"
#include "rendering/dx12/dx12_fpp_viewmodel.h"
#include "rendering/dx12/dx12_debug_dump.h"
#include "rendering/dx12/dx12_video_recorder.h"
#include "vr/vr_hud_presentation_manager.h"
#include <memory>
#include <string>

namespace vrinject {

class DX12StereoRenderer {
public:
    DX12StereoRenderer() = default;
    ~DX12StereoRenderer();

    bool Initialize(ID3D12Device* device);
    void Shutdown();

    // Waits on the next ring-buffer slot's fence and returns that slot index BEFORE
    // DX12StereoResourceManager updates CBV/SRV descriptors for the frame (HIGH-08).
    uint32_t PrepareNextFrameSlot(DX12FenceManager* fenceManager);
    bool IsPreparedSlotBusy() const { std::lock_guard<std::mutex> lock(m_mutex); return m_preparedSlotBusy; }

    // Releases all per-slot retained game resource ComPtrs (call only after GPU queue drain before ResizeBuffers)
    void ClearInFlightGameResources();

    // Renders the stereo reprojection. Returns true on success, false if degraded/skipped.
    // Enforces the single-queue constraint.
    bool RenderStereo(
        ID3D12CommandQueue* gameQueue,
        DX12StereoResourceManager* resourceManager,
        DX12PipelineStateCache* psoCache,
        DX12ResourceStateTracker* stateTracker,
        DX12FenceManager* fenceManager,
        const CameraSnapshot& cam,
        const DepthSnapshot& depth,
        ID3D12Resource* oxrLeftDest = nullptr,
        ID3D12Resource* oxrRightDest = nullptr,
        bool shouldAttemptStereo = true,
        ID3D12Resource* uiMask = nullptr,
        ID3D12Resource* oxrHudDest = nullptr,
        DX12GpuProfiler* gpuProfiler = nullptr,
        DX12DredDiagnostics* dredDiagnostics = nullptr,
        DX12OsrReconstructor* osrReconstructor = nullptr,
        const DX12OsrDispatchParams* osrParams = nullptr,
        bool* outOsrExecuted = nullptr,
        bool renderFppViewmodel = false,
        const VrFramePosePacket* fppPosePacket = nullptr,
        bool renderMenuHands = false,
        const MenuHandBeams* menuHandBeams = nullptr,
        const HandRigVisualFrame* handRigVisual = nullptr);

    // Returns the latest zero-stall 16-point interior alpha probe result for uiMask.
    // outOpaqueSamples counts pixels with alpha >= 48/255 (opaque screens + translucent menu backdrops);
    // outSolidSamples counts pixels with alpha >= 200/255.
    bool GetLastUiAlphaCoverage(uint32_t& outOpaqueSamples, uint32_t& outSolidSamples, uint32_t& outTotalSamples) const;

    // Returns the latest zero-stall 32-point semantic multi-zone alpha occupancy for uiMask.
    bool GetLastUiZoneOccupancy(UiZoneOccupancy& outZones) const;

private:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;
    static constexpr uint32_t UI_PROBE_INTERIOR_COUNT = 16;
    static constexpr uint32_t UI_PROBE_SAMPLE_COUNT = 32;
    static constexpr UINT64 UI_PROBE_SAMPLE_STRIDE = 512; // D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_commandAllocators[MAX_FRAMES_IN_FLIGHT];
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandLists[MAX_FRAMES_IN_FLIGHT];
    Microsoft::WRL::ComPtr<ID3D12Resource> m_uiProbeReadback[MAX_FRAMES_IN_FLIGHT];
    Microsoft::WRL::ComPtr<ID3D12Resource> m_inFlightCam[MAX_FRAMES_IN_FLIGHT];
    Microsoft::WRL::ComPtr<ID3D12Resource> m_inFlightDepth[MAX_FRAMES_IN_FLIGHT];
    Microsoft::WRL::ComPtr<ID3D12Resource> m_inFlightUi[MAX_FRAMES_IN_FLIGHT];
    bool m_uiProbePending[MAX_FRAMES_IN_FLIGHT] = {false, false, false};
    uint32_t m_lastUiOpaqueSamples = 0;
    uint32_t m_lastUiSolidSamples = 0;
    UiZoneOccupancy m_lastUiZones{};
    bool m_lastUiProbeValid = false;
    uint64_t m_frameFences[MAX_FRAMES_IN_FLIGHT] = {0, 0, 0};
    uint32_t m_currentFrameIndex = 0;
    bool m_hasPreparedSlot = false;
    bool m_preparedSlotBusy = false;
    uint32_t m_preparedSlotIndex = 0;
    
    mutable std::mutex m_mutex;
    std::unique_ptr<DX12FppViewmodelRenderer> m_fppViewmodel;
    std::unique_ptr<DX12DebugDumpCapture> m_pendingDumpCapture;
    std::unique_ptr<DX12VideoRecorder> m_videoRecorder;
    bool m_pendingDumpRecorded = false;
    std::string m_pendingDumpDir;
    bool m_pendingDumpEyesLinear = true;
    bool m_pendingDumpDepthRevZ = true;
    float m_pendingDumpNear = 0.1f;
    float m_pendingDumpFar = 1000.0f;
    
    bool m_isDegraded = false;
};

} // namespace vrinject
