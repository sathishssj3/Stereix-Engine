#pragma once

#include "rendering/igraphics_backend.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <mutex>
#include <memory>
#include "rendering/dx12/dx12_stereo_resource_manager.h"
#include "rendering/dx12/dx12_pipeline_state_cache.h"
#include "rendering/dx12/dx12_resource_state_tracker.h"
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_stereo_renderer.h"
#include "rendering/dx12/dx12_dred_diagnostics.h"
#include "rendering/dx12/dx12_gpu_profiler.h"
#include "rendering/dx12/dx12_upscaler_observer.h"
#include "rendering/dx12/dx12_osr_reconstructor.h"
#include "vr/hud_layer_controller.h"
#include "vr/vr_hud_presentation_manager.h"

namespace vrinject {

class DX12GraphicsBackend : public IGraphicsBackend {
public:
    DX12GraphicsBackend();
    ~DX12GraphicsBackend() override;

    bool Initialize(void* nativeDevice, void* nativeContext) override;
    void Shutdown() override;
    void ReleaseResources() override;

    void SetState(StereoRendererState state) override;
    StereoRendererState GetState() const override;

    bool Healthy() const override;

    CameraSnapshot GetCamera() override;
    DepthSnapshot GetDepth() override;

    void RenderStereo(
        const RenderFrameSnapshot& frameSnapshot,
        const CameraSnapshot& camSnapshot, 
        const DepthSnapshot& depthSnapshot, 
        const StereoParams& params,
        bool shouldAttemptStereo,
        void* uiMaskHandle = nullptr
    ) override;
    
    void* GetLeftEyeTexture() override;
    void* GetRightEyeTexture() override;
    
    GraphicsBackend GetAPI() const override { return GraphicsBackend::DX12; }

    bool CreateOpenXRSession(openxr::OpenXRRuntimeManager* xrRuntime, const RenderFrameSnapshot& snapshot) override;
    
    void SubmitStereoFrame(
        openxr::OpenXRRuntimeManager* xrRuntime,
        openxr::OpenXRSwapchainManager* oxrSwapchain,
        openxr::OpenXRFrameSubmitter* oxrSubmitter,
        RenderFrameSnapshot& currentSnapshot,
        const CameraSnapshot& camSnapshot,
        const DepthSnapshot& depthSnapshot,
        const StereoParams& params,
        RuntimeStateMonitor& stateMonitor,
        PerformanceProfiler& cpuProfiler,
        GpuProfiler& gpuProfiler,
        bool shouldAttemptStereo,
        void* uiMaskHandle = nullptr
    ) override;

    // DX12 specific logic
    void SetOpenXRSwapchainImages(ID3D12Resource* left, ID3D12Resource* right);

    // Test support
    DX12FenceManager* GetFenceManager() { return m_fenceManager.get(); }
    BackendTelemetry GetBackendTelemetry() const override;

private:
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_commandQueue;
    
    // Subsystems
    std::unique_ptr<DX12StereoResourceManager> m_resourceManager;
    std::unique_ptr<DX12PipelineStateCache> m_psoCache;
    std::unique_ptr<DX12ResourceStateTracker> m_stateTracker;
    std::unique_ptr<DX12FenceManager> m_fenceManager;
    std::unique_ptr<DX12StereoRenderer> m_renderer;
    std::unique_ptr<DX12DredDiagnostics> m_dredDiagnostics;
    std::unique_ptr<DX12GpuProfiler> m_dx12GpuProfiler;
    std::unique_ptr<DX12UpscalerObserver> m_upscalerObserver;
    std::unique_ptr<DX12OsrReconstructor> m_osrReconstructor;

    StereoRendererState m_state = StereoRendererState::UNINITIALIZED;
    mutable std::mutex m_mutex;

    ID3D12Resource* m_oxrLeftDest = nullptr;
    ID3D12Resource* m_oxrRightDest = nullptr;
    ID3D12Resource* m_oxrHudDest = nullptr;
    bool m_lastDepthVerifiedForStereo = false;
    bool m_lastOsrExecuted = false;
    uint64_t m_lastPoseAgeFrames = 0;
    bool m_lastPoseLedgerPaired = false;
    bool m_lastStereoExecuted = false;
    float m_menuModeWeight = 0.0f;
    bool m_menuWeightPrepared = false;
    bool m_manualMenuPeek = false;
    bool m_f8WasDown = false;
    bool m_lastMenuQuadActive = false;
    bool m_lastUiSurfaceFound = false;
    float m_lastHudAnchorYawRad = 0.0f;
    bool m_hudAnchorYawValid = false;
    uint32_t m_stereoLostStreak = 0;
    uint32_t m_stereoReadyStreak = 0;
    bool m_stereoLostLatched = true;
    bool m_osrVramAllowed = true;
    uint32_t m_osrVramHighStreak = 0;
    uint32_t m_osrVramLowStreak = 0;
    uint32_t m_osrIdleFrames = 0;
    uint32_t m_uiMenuHighStreak = 0;
    uint32_t m_uiMenuLowStreak = 0;
    uint32_t m_uiMissingStreak = 0;
    bool m_uiFullscreenMenuLatched = false;
    uint32_t m_uiOpaqueHighStreak = 0;
    uint32_t m_uiOpaqueLowStreak = 0;
    bool m_uiOpaqueCoverLatched = false;
    int m_menuOverrideMode = 0; // 0=Auto, 1=ForceMenuQuad, 2=Force3DGameplay
    bool m_usePreUiScene = true;
    bool m_f7WasDown = false;
    bool m_lastPreUiActive = false;
    bool m_shaderHudActive = false;
    ID3D12Resource* m_shaderHudRes = nullptr;
    float m_shaderHudAspect = 16.0f / 9.0f;
    bool m_menuAnchorValid = false;
    float m_menuAnchorYawRad = 0.0f;
    float m_menuAnchorPitchRad = 0.0f;
    float m_menuYawDelta = 0.0f;
    float m_menuPitchDelta = 0.0f;
    bool m_uiPanelCurvedMenu = false;
    bool m_lastTranslucentMenuActive = false;
    int m_laserMode = 0; // 0=Auto (Menus + Cursor/Controller), 1=Always On, 2=Off
    bool m_f6WasDown = false;
    bool m_laserActive = false;
    float m_laserOrigin[3] = { 0.24f, -0.34f, -0.22f };
    float m_laserHit[3] = { 0.0f, 0.0f, -1.75f };
    long m_lastCursorX = -1;
    long m_lastCursorY = -1;
    uint32_t m_cursorMoveFrames = 0;
    uint32_t m_handUntrackedFrames = 0;
    float m_lastTrackedLaserOrig[3] = { 0.16f, -0.24f, -0.35f };
    float m_lastTrackedLaserDir[3] = { 0.0f, 0.0f, -1.0f };
    bool m_hasLastTrackedLaser = false;
    uint32_t m_leftHandUntrackedFrames = 0;
    float m_lastTrackedLeftLaserOrig[3] = { -0.16f, -0.24f, -0.35f };
    float m_lastTrackedLeftLaserDir[3] = { 0.0f, 0.0f, -1.0f };
    bool m_hasLastTrackedLeftLaser = false;
    MenuHandBeams m_menuHandBeams{};

    VrHudPresentationManager m_hudPresentation;
    HudLayerController m_oxrFallbackHudController;
    VrHudShaderParams m_activeHudShaderParams{};
    VrHudFrameOutput m_lastHudOutput{};
    HudGameplayContext m_lastLoggedHudContext = HudGameplayContext::Exploration;
    uint32_t m_lastLoggedHudMode = 0;
};

} // namespace vrinject
