#pragma once
// DX12OsrReconstructor — Tier 3 Optimized Stereo Reconstruction (OSR) DX12 compute pipeline
// + pure CPU-testable asymmetric frustum & reversed-Z projection math (OsrProjectionMath).
//
// VRAM discipline (RTX 3050 6 GB): scratch UAV buffers are allocated lazily ONLY when Tier 3 OSR
// is actively requested and released cleanly on resize/shutdown.

#include <d3d12.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace vrinject {

// Pure math helpers mirroring shaders/osr_stereo.hlsl (unit-tested in test_osr_projection_math.cpp)
struct OsrProjectionMath {
    static float LinearizeDepthMeters(float rawDepth, bool isReversedZ, float nearPlane, float farPlane) {
        const float n = (nearPlane > 0.01f) ? nearPlane : 0.01f;
        const float f = (farPlane > n + 1.0f) ? farPlane : (n + 1.0f);
        float z = f;
        if (isReversedZ) {
            float denom = rawDepth * (f - n) + n;
            if (denom < 0.0001f) denom = 0.0001f;
            z = (n * f) / denom;
        } else {
            float denom = f - rawDepth * (f - n);
            if (denom < 0.0001f) denom = 0.0001f;
            z = (n * f) / denom;
        }
        if (z < n) z = n;
        if (z > f) z = f;
        return z;
    }

    static float EncodeDepthFromMeters(float zMeters, bool isReversedZ, float nearPlane, float farPlane) {
        const float n = (nearPlane > 0.01f) ? nearPlane : 0.01f;
        const float f = (farPlane > n + 1.0f) ? farPlane : (n + 1.0f);
        float z = zMeters;
        if (z < n) z = n;
        if (z > f) z = f;
        if (isReversedZ) {
            return ((n * f) / z - n) / (f - n);
        }
        return (f - (n * f) / z) / (f - n);
    }

    static void EyeUvToTanRay(
        float u, float v,
        const float fovTan[4], // tanLeft, tanRight, tanDown, tanUp
        float& outRx, float& outRy)
    {
        outRx = fovTan[0] + (fovTan[1] - fovTan[0]) * u;
        outRy = fovTan[3] + (fovTan[2] - fovTan[3]) * v;
    }

    static void TanRayToEyeUv(
        float rx, float ry,
        const float fovTan[4],
        float& outU, float& outV)
    {
        const float dx = (fovTan[1] - fovTan[0] > 0.0001f) ? (fovTan[1] - fovTan[0]) : 1.0f;
        const float dy = (fovTan[3] - fovTan[2] > 0.0001f) ? (fovTan[3] - fovTan[2]) : 1.0f;
        outU = (rx - fovTan[0]) / dx;
        outV = (fovTan[3] - ry) / dy;
    }

    // Computes square-pixel viewport dimensions matching OpenXR recommended eye aspect (zero letterbox)
    static void ComputeSquarePixelEyeDims(
        uint32_t recommendedW,
        uint32_t recommendedH,
        float scale,
        uint32_t& outW,
        uint32_t& outH)
    {
        float s = scale;
        if (s < 0.5f) s = 0.5f;
        if (s > 1.5f) s = 1.5f;
        uint32_t rw = (recommendedW >= 640u) ? recommendedW : 1680u;
        uint32_t rh = (recommendedH >= 640u) ? recommendedH : 1760u;
        uint32_t w = static_cast<uint32_t>(std::lround(static_cast<double>(rw) * s));
        uint32_t h = static_cast<uint32_t>(std::lround(static_cast<double>(rh) * s));
        // Align to 8-pixel compute threadgroup boundary and clamp to safe GPU limits
        w = (w + 7u) & ~7u;
        h = (h + 7u) & ~7u;
        if (w < 640u) w = 640u;
        if (w > 4096u) w = 4096u;
        if (h < 640u) h = 640u;
        if (h > 4096u) h = 4096u;
        outW = w;
        outH = h;
    }

    // Mirrors stereo_reprojection.hlsl & osr_stereo.hlsl Full-FOV gameplay framing (100% vertical lens fill,
    // 1:1 unstretched square-pixel aspect when theaterWeight == 0) and blends smoothly to the floating
    // cinema/menu screen when theaterWeight == 1.
    static void ComputeEffectiveImmersiveTan(
        const float eyeFovTan[4], // tanLeft, tanRight, tanDown, tanUp
        float baseGameTanX,
        float baseGameTanY,
        float gameAspect,
        float theaterWeight,
        float& outTanX,
        float& outTanY)
    {
        float aspect = (gameAspect > 0.4f && gameAspect < 4.0f) ? gameAspect : (16.0f / 9.0f);
        float upAbs = std::fabs(eyeFovTan[3]);
        float dnAbs = std::fabs(eyeFovTan[2]);
        float eyeHalfTanY = ((eyeFovTan[3] - eyeFovTan[2]) > 0.01f)
            ? ((upAbs > dnAbs) ? upAbs : dnAbs)
            : baseGameTanY;
        float immersiveTanY = (baseGameTanY > eyeHalfTanY) ? baseGameTanY : eyeHalfTanY;
        float immersiveTanX = immersiveTanY * aspect;

        float theaterTanX = baseGameTanX * 0.72f;
        float theaterTanY = baseGameTanY * 0.72f;

        float w = theaterWeight;
        if (w < 0.0f) w = 0.0f;
        if (w > 1.0f) w = 1.0f;
        outTanX = immersiveTanX + (theaterTanX - immersiveTanX) * w;
        outTanY = immersiveTanY + (theaterTanY - immersiveTanY) * w;
    }
};

struct alignas(256) DX12OsrShaderConstants {
    uint32_t width;
    uint32_t height;
    uint32_t passIndex;
    uint32_t eyeIndex;

    float eyeFovTan[4];
    float gameTanHalfFovX;
    float gameTanHalfFovY;
    float halfIpdMeters;
    float eyeSign;

    float nearPlane;
    float farPlane;
    float depthStrength;
    uint32_t isReversedZ;

    float contrast;
    float saturation;
    float brightness;
    uint32_t srgbCorrection;

    uint32_t historyValid;
    float hudDistance;
    float vignetteRadius;
    float vignetteFeather;

    float gameAspect;
    float menuModeWeight;
    float horizontalPanBias;
    uint32_t floatingHudEnabled;

    float hudOpacity;
    float hudScale;
    uint32_t uiOverlayMode;    // 0=off, 1=sRGB UNORM UI in t2, 2=hardware-linearized SRGB UI in t2
    float uiOverlayAspect;

    float menuDistance;
    float menuYawDelta;
    float menuPitchDelta;
    float hudCurvature;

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
    float _osrPad[2];
};
static_assert(sizeof(DX12OsrShaderConstants) == 256, "DX12OsrShaderConstants must be 256 bytes");

struct DX12OsrDispatchParams {
    float leftEyeFovTan[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    float rightEyeFovTan[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    float gameTanHalfFovX = 1.0f;
    float gameTanHalfFovY = 0.5625f;
    float gameAspect = 16.0f / 9.0f;
    float halfIpdMeters = 0.032f;
    float nearPlane = 0.1f;
    float farPlane = 1000.0f;
    float depthStrength = 1.0f;
    bool  isReversedZ = true;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float brightness = 1.0f;
    bool  srgbCorrection = false;
    float hudDistance = 1.5f;
    float vignetteRadius = 1.0f;
    float vignetteFeather = 0.0f;
    float menuModeWeight = 0.0f;
    float horizontalPanBias = 0.0f;
    bool  floatingHudEnabled = true;
    float hudOpacity = 0.90f;
    float hudScale = 1.0f;
    uint32_t uiOverlayMode = 0u;
    float uiOverlayAspect = 16.0f / 9.0f;
    float menuDistance = 2.0f;
    float menuYawDelta = 0.0f;
    float menuPitchDelta = 0.0f;
    float hudCurvature = 0.22f;
    bool  uiPanelCurvedMenu = false;
    bool  laserActive = false;
    float laserOrigin[3] = { 0.24f, -0.34f, -0.22f };
    float laserHit[3] = { 0.0f, 0.0f, -1.75f };
    uint32_t hudPresentationMode = 0u;
    float hudYawDelta = 0.0f;
    float hudPitchDelta = 0.0f;
    float hudVerticalOffset = -0.08f;
    float hudHorizontalOffset = 0.0f;
    float hudBrightnessCap = 0.90f;
    float subtitleOpacity = 0.0f;
    float subtitleDistance = 1.65f;
    float subtitleScale = 0.88f;
    float subtitleVerticalOffset = -0.22f;
    float objectiveOpacity = 0.0f;
    float objectiveDistance = 1.75f;
    float objectiveScale = 0.84f;
    float objectiveHorizontalOffset = 0.10f;
    float objectiveVerticalOffset = -0.04f;
    float modalOpacity = 0.0f;
    float outputDitherScale = 0.0f;
    uint32_t debugFlags = 0u;
};

class DX12FenceManager;

class DX12OsrReconstructor {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;
    static constexpr uint32_t CBVS_PER_FRAME = 8; // 2 eyes * 4 passes
    static constexpr uint32_t DESCRIPTORS_PER_FRAME = 16; // 8 CBV + 4 SRV + 4 UAV

    DX12OsrReconstructor() = default;
    ~DX12OsrReconstructor();

    bool Initialize(ID3D12Device* device);
    void Shutdown();
    bool IsReady() const { return m_rootSig != nullptr && m_pso != nullptr && m_cbvSrvUavHeap != nullptr && m_mappedConstantBuffer != nullptr; }

    // Lazily allocates/resizes OSR scratch UAVs for (width x height); safe to call before dispatch
    bool EnsureScratchResources(uint32_t width, uint32_t height, DX12FenceManager* fenceManager = nullptr);

    // Releases OSR scratch UAVs (2x R32_UINT eye buffers, ~27.3 MB at Quest 2 res) immediately when
    // OSR is disabled due to VRAM pressure, keeping PSO/root-sig intact for instant re-enable.
    void ReleaseScratchResources(DX12FenceManager* fenceManager = nullptr);

    // Records the full 4-pass OSR compute pipeline for both Left & Right eyes onto cmdList.
    // Caller must ensure srcColor/srcDepth are in SHADER_RESOURCE state and outLeftEye/outRightEye in UNORDERED_ACCESS state.
    bool Dispatch(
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
        DX12FenceManager* fenceManager = nullptr,
        ID3D12Resource* uiOverlay = nullptr,
        DXGI_FORMAT uiOverlaySrvFmt = DXGI_FORMAT_UNKNOWN);

    ID3D12RootSignature* GetRootSignature() const { return m_rootSig.Get(); }
    ID3D12PipelineState* GetPipelineState() const { return m_pso.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_cbvSrvUavHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_constantBuffer;
    void* m_mappedConstantBuffer = nullptr;
    UINT m_descriptorSize = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_fallbackHistoryColor;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_fallbackHistoryDepth;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_splatDepthKey;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_splatColorPacked;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    mutable std::mutex m_mutex;
};

} // namespace vrinject
