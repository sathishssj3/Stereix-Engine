#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <vector>
#include <mutex>
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_pipeline_state_cache.h"
#include "core/graphics_types.h"
#include "heuristics/camera_snapshot.h"
#include "heuristics/depth_snapshot.h"

#include "core/stereo_types.h"
#include "vr/cutscene_detector.h"
#include "vr/comfort_vignette.h"
#include "vr/horizon_lock.h"
#include "vr/vr_hud_presentation_manager.h"

namespace vrinject {

// Descriptor handle structure for easy tracking
struct DX12DescriptorAllocation {
    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuHandle;
    uint32_t heapIndex;
};

struct DX12StereoShaderConstants {
    // --- Chunk 0: bytes 0–255 (existing, unchanged layout) ---
    Matrix4x4 inverseViewProj;
    Matrix4x4 leftViewProj;
    Matrix4x4 rightViewProj;
    Vector3 originalEyePos;
    float contrast;
    Vector3 leftEyePos;
    float saturation;
    Vector3 rightEyePos;
    float brightness;
    uint32_t width;
    uint32_t height;
    uint32_t shouldAttemptStereo;
    uint32_t srgbCorrection;

    // --- Chunk 1: bytes 256–511 (P0.2/P1.1/P1.2/P2 features) ---
    uint32_t curvedHudEnabled;
    float hudDistance;
    float hudCurvature;
    float horizontalPanBias;

    float comfortVignetteRadius;
    float comfortVignetteFeather;
    float theaterModeWeight;
    float theaterDistance;

    float horizonRollCorrection;
    float horizonLockStrength;
    float floatingHudOpacity;
    float floatingHudScale;

    float leftEyeFovTan[4];
    float rightEyeFovTan[4];
    float gameTanHalfFovX;
    float gameTanHalfFovY;
    float stereoIpd;
    float stereoConvergence;
    uint32_t isReversedZ;
    uint32_t isLeftHanded;
    float nearPlane;
    float farPlane;
    uint32_t colorWidth;
    uint32_t colorHeight;
    uint32_t depthWidth;
    uint32_t depthHeight;
    float menuYawDelta;
    float menuPitchDelta;
    uint32_t uiOverlayMode;
    float uiOverlayAspect;
    uint32_t uiPanelCurvedMenu;
    uint32_t laserActive;
    float laserOriginX;
    float laserOriginY;
    float laserOriginZ;
    float laserHitX;
    float laserHitY;
    float laserHitZ;

    uint32_t hudPresentationMode;
    float hudYawDelta;
    float hudPitchDelta;
    float hudVerticalOffset;
    float hudHorizontalOffset;
    float hudBrightnessCap;
    float subtitleOpacity;
    float subtitleDistance;
    float subtitleScale;
    float subtitleVerticalOffset;
    float objectiveOpacity;
    float objectiveDistance;
    float objectiveScale;
    float objectiveHorizontalOffset;
    float objectiveVerticalOffset;
    float modalOpacity;

    float outputDitherScale;
    uint32_t debugFlags;
    float _reserved[2];
};
static_assert(sizeof(DX12StereoShaderConstants) == 512, "DX12StereoShaderConstants must be 512 bytes");

class DX12StereoResourceManager {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;
    static constexpr uint32_t DESCRIPTORS_PER_FRAME = 6; // 1 CBV + 3 SRV (Cam, Depth, UiOverlay) + 2 UAV (Left, Right)

    DX12StereoResourceManager() = default;
    ~DX12StereoResourceManager();

    bool Initialize(ID3D12Device* device, DX12FenceManager* fenceManager, DX12PipelineStateCache* psoCache);
    void Shutdown();

    // Recreate resources if the window/resolution changes
    bool HandleResize(uint32_t width, uint32_t height);

    // Binds the necessary heaps to the command list
    void BindDescriptorHeaps(ID3D12GraphicsCommandList* commandList);

    // Updates CBV and shader resource views for the specified in-flight frame ring slot (HIGH-08)
    void UpdateFrameResources(
        ID3D12Device* device, 
        const EyeView& leftEye,
        const EyeView& rightEye,
        const CameraSnapshot& cam, 
        const DepthSnapshot& depth,
        bool shouldAttemptStereo,
        uint32_t frameSlot = 0,
        bool isDepthStateVerified = true,
        float menuModeWeightOverride = -1.0f,
        float horizontalPanBias = 0.0f,
        bool floatingHudEnabled = true,
        float menuYawDelta = 0.0f,
        float menuPitchDelta = 0.0f,
        ID3D12Resource* uiOverlay = nullptr,
        uint32_t uiOverlayMode = 0u,
        float uiOverlayAspect = 16.0f / 9.0f,
        bool uiPanelCurvedMenu = false,
        bool laserActive = false,
        const float* laserOrigin = nullptr,
        const float* laserHit = nullptr,
        const VrHudShaderParams* hudParams = nullptr);

    // Clears retained COM refs for a fenced slot once GPU work on that slot completes
    void ClearSlotRetainedResources(uint32_t frameSlot);
    void ClearAllRetainedResources();

    // Disables stereo depth sampling for a slot and rebinds GameDepth (t1) to a safe owned dummy
    void DisableStereoDepthForSlot(uint32_t frameSlot);
    void DisableUiOverlayForSlot(uint32_t frameSlot);

    bool HasActiveUiOverlay() const { return m_hasActiveUiOverlay; }

    uint32_t GetActiveFrameSlot() const { return m_activeFrameSlot; }

    // Target format negotiation (matches OpenXR swapchain)
    void SetTargetFormat(DXGI_FORMAT format);
    DXGI_FORMAT GetTargetFormat() const { return m_targetFormat; }

    // Target dimensions negotiation (matches OpenXR swapchain)
    void SetTargetDimensions(uint32_t width, uint32_t height);
    uint32_t GetTargetWidth() const { return m_targetWidth; }
    uint32_t GetTargetHeight() const { return m_targetHeight; }

    // Resources accessors
    ID3D12Resource* GetLeftEyeTexture() const { return m_leftEyeTexture.Get(); }
    ID3D12Resource* GetRightEyeTexture() const { return m_rightEyeTexture.Get(); }
    uint32_t GetWidth() const { return m_currentWidth; }
    uint32_t GetHeight() const { return m_currentHeight; }
    
    // Heaps
    ID3D12DescriptorHeap* GetCbvSrvUavHeap() const { return m_cbvSrvUavHeap.Get(); }

    // Constant buffer location
    D3D12_GPU_DESCRIPTOR_HANDLE GetCbvGpuHandle() const;
    D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle() const;
    D3D12_GPU_DESCRIPTOR_HANDLE GetUavGpuHandle() const;

private:
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    DX12FenceManager* m_fenceManager = nullptr;
    DX12PipelineStateCache* m_psoCache = nullptr;

    uint32_t m_currentWidth = 0;
    uint32_t m_currentHeight = 0;
    uint32_t m_targetWidth = 0;
    uint32_t m_targetHeight = 0;
    DXGI_FORMAT m_targetFormat = DXGI_FORMAT_UNKNOWN;

    // Rendering resources
    Microsoft::WRL::ComPtr<ID3D12Resource> m_leftEyeTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_rightEyeTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_constantBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyColorTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyDepthTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_slotRetainedResources[MAX_FRAMES_IN_FLIGHT][3];
    
    // Memory mapped CBV
    void* m_mappedConstantBuffer = nullptr;

    // Descriptor Heaps
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_cbvSrvUavHeap;
    UINT m_descriptorSize = 0;
    uint32_t m_activeFrameSlot = 0;

    mutable std::mutex m_mutex;

    bool CreateEyeTextures(uint32_t width, uint32_t height);
    bool CreateDescriptorHeaps();
    bool CreateConstantBuffer();
    bool CreateDummyFallbackTextures();
    void BindDummyDepthSrvLocked(uint32_t slot);
    void BindDummyUiSrvLocked(uint32_t slot);
    
    void UpdateViews(
        const CameraSnapshot& cam,
        const DepthSnapshot& depth,
        uint32_t frameSlot,
        ID3D12Resource* uiOverlay,
        bool& outDepthBoundGameTex,
        bool& outUiBoundGameTex,
        bool& outColorOk);
    bool m_hasActiveUiOverlay = false;
    
    CutsceneDetector m_cutsceneDetector;
    ComfortVignetteCalculator m_vignetteCalculator;
    HorizonLock m_horizonLock;
};

} // namespace vrinject
