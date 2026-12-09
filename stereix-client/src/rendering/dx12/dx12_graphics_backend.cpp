#include "rendering/dx12/dx12_graphics_backend.h"
#include "rendering/dx12/dx12_fpp_viewmodel.h"
#include "heuristics/camera_lock_manager.h"
#include "heuristics/depth_lock_manager.h"
#include "core/performance_profiler.h"
#include "core/subsystem_context.h"
#include "core/gpu_profiler.h"
#include "core/runtime_state_monitor.h"
#include "rendering/stereo/stereo_pipeline.h"
#include "openxr/openxr_runtime_manager.h"
#include "openxr/openxr_swapchain_manager.h"
#include "openxr/openxr_frame_submitter.h"
#include "core/logger.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/stereo/stereo_camera_generator.h"
#include "rendering/stereo/stereo_pipeline.h"
#include "rendering/dx12/imgui_dx12_integration.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/overlay_manager.h"
#include "core/config_manager.h"
#include "vr/vr_session_orchestrator.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <iostream>

namespace vrinject {

namespace {
bool InspectDepthResourceReadable(ID3D12Resource* res, DXGI_FORMAT& outResFormat, uint32_t& outFlags) {
    outResFormat = DXGI_FORMAT_UNKNOWN;
    outFlags = 0;
    D3D12_RESOURCE_DESC dDesc = {};
    if (!dx12_seh::SafeGetResourceDesc(res, dDesc)) {
        return false;
    }
    outResFormat = dDesc.Format;
    outFlags = static_cast<uint32_t>(dDesc.Flags);
    const bool denyShader = (dDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
    const bool isTypelessOrFloat = (
        dDesc.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R32_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R24G8_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R16_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R32_FLOAT ||
        dDesc.Format == DXGI_FORMAT_R16_UNORM
    );
    return (!denyShader && isTypelessOrFloat);
}

int GetDx12FormatCopyFamily(DXGI_FORMAT fmt) {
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

bool AreDx12ResourcesCopyCompatible(ID3D12Resource* dst, ID3D12Resource* src) {
    D3D12_RESOURCE_DESC dstDesc{};
    D3D12_RESOURCE_DESC srcDesc{};
    if (!dx12_seh::SafeGetResourceDesc(dst, dstDesc) || !dx12_seh::SafeGetResourceDesc(src, srcDesc)) {
        return false;
    }
    if (dstDesc.Format == srcDesc.Format) return true;
    const int dFam = GetDx12FormatCopyFamily(dstDesc.Format);
    const int sFam = GetDx12FormatCopyFamily(srcDesc.Format);
    return (dFam != 0 && dFam == sFam);
}

float ExtractYawRad(const XrQuaternionf& q) {
    const float vx = -2.0f * (q.x * q.z + q.y * q.w);
    const float vz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    return std::atan2(-vx, -vz);
}

float ExtractPitchRad(const XrQuaternionf& q) {
    const float vy = -2.0f * (q.y * q.z - q.x * q.w);
    const float clamped = (std::min)(1.0f, (std::max)(-1.0f, vy));
    return std::asin(clamped);
}

bool InspectUiResourceSrvReadable(ID3D12Resource* res) {
    D3D12_RESOURCE_DESC desc{};
    if (!dx12_seh::SafeGetResourceDesc(res, desc)) {
        return false;
    }
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        desc.Width < 16u || desc.Height < 16u || desc.SampleDesc.Count != 1u ||
        (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
        return false;
    }
    switch (desc.Format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return true;
        default:
            return false;
    }
}

float WrapAngleDeltaRad(float a, float b) {
    float d = a - b;
    while (d > 3.14159265f) d -= 6.28318530f;
    while (d < -3.14159265f) d += 6.28318530f;
    return d;
}

void RotateVecByQuat(const float q[4], const float v[3], float out[3]) {
    const float qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const float tx = 2.0f * (qy * v[2] - qz * v[1]);
    const float ty = 2.0f * (qz * v[0] - qx * v[2]);
    const float tz = 2.0f * (qx * v[1] - qy * v[0]);
    out[0] = v[0] + qw * tx + (qy * tz - qz * ty);
    out[1] = v[1] + qw * ty + (qz * tx - qx * tz);
    out[2] = v[2] + qw * tz + (qx * ty - qy * tx);
}

void RotateHeadToPanelLocal(const float inHead[3], float yawDelta, float pitchDelta, float outLocal[3]) {
    // Matches shader R_x(+pitchDelta) then R_y(+yawDelta)
    float x = inHead[0], y = inHead[1], z = inHead[2];
    if (std::fabs(pitchDelta) > 0.0001f) {
        const float cp = std::cos(pitchDelta);
        const float sp = std::sin(pitchDelta);
        const float ny = y * cp - z * sp;
        const float nz = y * sp + z * cp;
        y = ny;
        z = nz;
    }
    if (std::fabs(yawDelta) > 0.0001f) {
        const float cy = std::cos(yawDelta);
        const float sy = std::sin(yawDelta);
        const float nx = x * cy + z * sy;
        const float nz = -x * sy + z * cy;
        x = nx;
        z = nz;
    }
    outLocal[0] = x;
    outLocal[1] = y;
    outLocal[2] = z;
}

void RotatePanelToHeadSpace(float px, float py, float pz, float yawDelta, float pitchDelta, float outHead[3]) {
    // Inverse of shader R_y(+yaw) * R_x(+pitch): apply R_y(-yaw) then R_x(-pitch)
    float x = px, y = py, z = pz;
    if (std::fabs(yawDelta) > 0.0001f) {
        const float cy = std::cos(-yawDelta);
        const float sy = std::sin(-yawDelta);
        const float nx = x * cy + z * sy;
        const float nz = -x * sy + z * cy;
        x = nx;
        z = nz;
    }
    if (std::fabs(pitchDelta) > 0.0001f) {
        const float cp = std::cos(-pitchDelta);
        const float sp = std::sin(-pitchDelta);
        const float ny = y * cp - z * sp;
        const float nz = y * sp + z * cp;
        y = ny;
        z = nz;
    }
    outHead[0] = x;
    outHead[1] = y;
    outHead[2] = z;
}
} // namespace

DX12GraphicsBackend::DX12GraphicsBackend() {
    m_resourceManager = std::make_unique<DX12StereoResourceManager>();
    m_psoCache = std::make_unique<DX12PipelineStateCache>();
    m_stateTracker = std::make_unique<DX12ResourceStateTracker>();
    m_fenceManager = std::make_unique<DX12FenceManager>();
    m_renderer = std::make_unique<DX12StereoRenderer>();
    m_dredDiagnostics = std::make_unique<DX12DredDiagnostics>();
    m_dx12GpuProfiler = std::make_unique<DX12GpuProfiler>();
    m_upscalerObserver = std::make_unique<DX12UpscalerObserver>();
    m_osrReconstructor = std::make_unique<DX12OsrReconstructor>();
}

DX12GraphicsBackend::~DX12GraphicsBackend() {
    Shutdown();
}

bool DX12GraphicsBackend::Initialize(void* nativeDevice, void* nativeContext) {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    if (!nativeDevice) {
        m_state = StereoRendererState::UNINITIALIZED;
        return false;
    }

    m_device = reinterpret_cast<ID3D12Device*>(nativeDevice);
    
    // Acquire command queue from nativeContext or lifecycle manager
    if (nativeContext) {
        m_commandQueue = reinterpret_cast<ID3D12CommandQueue*>(nativeContext);
    } else {
        m_commandQueue = reinterpret_cast<ID3D12CommandQueue*>(Dx12LifecycleManager::Get().GetMainQueue());
    }
    if (!m_commandQueue) {
        LOG_WARN("DX12GraphicsBackend: No CommandQueue available yet. Postponing initialization.");
        m_state = StereoRendererState::UNINITIALIZED;
        return false;
    }

    if (!m_fenceManager->Initialize(m_device.Get())) {
        LOG_ERROR("DX12GraphicsBackend: FenceManager initialization failed.");
        m_state = StereoRendererState::FAILED;
        return false;
    }

    if (!m_psoCache->Initialize(m_device.Get())) {
        LOG_ERROR("DX12GraphicsBackend: PSOCache initialization failed.");
        m_state = StereoRendererState::FAILED;
        return false;
    }

    if (!m_resourceManager->Initialize(m_device.Get(), m_fenceManager.get(), m_psoCache.get())) {
        LOG_ERROR("DX12GraphicsBackend: ResourceManager initialization failed.");
        m_state = StereoRendererState::FAILED;
        return false;
    }

    if (!m_renderer->Initialize(m_device.Get())) {
        LOG_ERROR("DX12GraphicsBackend: StereoRenderer initialization failed.");
        m_state = StereoRendererState::FAILED;
        return false;
    }

    if (m_dredDiagnostics) {
        m_dredDiagnostics->Initialize(m_device.Get());
    }
    if (m_dx12GpuProfiler) {
        m_dx12GpuProfiler->Initialize(m_device.Get(), m_commandQueue.Get());
    }
    if (m_upscalerObserver) {
        m_upscalerObserver->ProbeLoadedModules();
    }
    if (m_osrReconstructor) {
        m_osrReconstructor->Initialize(m_device.Get());
    }

    m_state = StereoRendererState::READY;
    LOG_INFO("DX12GraphicsBackend: Initialization completed successfully (device=%p, queue=%p).",
             m_device.Get(), m_commandQueue.Get());
    return true;
}

namespace {
bool SafeDrainFenceManager(DX12FenceManager* fenceMgr, ID3D12CommandQueue* queue, uint32_t timeoutMs = 5000u) {
    if (!fenceMgr || !queue) return true;
    __try {
        uint64_t val = fenceMgr->Signal(queue);
        fenceMgr->WaitForFenceValue(val, timeoutMs);
        fenceMgr->ProcessDeferredReleases();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace

void DX12GraphicsBackend::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);

    // Wait for in-flight GPU work BEFORE tearing down allocators, heaps, PSOs, and resources.
    if (!SafeDrainFenceManager(m_fenceManager.get(), m_commandQueue.Get(), 30000u)) {
        LOG_WARN("DX12GraphicsBackend: SEH fault draining fence manager in Shutdown.");
    }

    if (m_renderer) m_renderer->Shutdown();
    if (m_osrReconstructor) m_osrReconstructor->Shutdown();
    if (m_dx12GpuProfiler) m_dx12GpuProfiler->Shutdown();
    if (m_dredDiagnostics) m_dredDiagnostics->Shutdown();
    if (m_resourceManager) m_resourceManager->Shutdown();
    if (m_psoCache) m_psoCache->Shutdown();
    if (m_fenceManager) m_fenceManager->Shutdown();
    if (m_stateTracker) m_stateTracker->Clear();
    DX12UiSurfaceBridge::ReleaseOwnedGpuResources();

    m_oxrLeftDest = nullptr;
    m_oxrRightDest = nullptr;
    m_oxrHudDest = nullptr;
    m_osrVramAllowed = true;
    m_osrVramHighStreak = 0;
    m_osrVramLowStreak = 0;
    m_commandQueue.Reset();
    m_device.Reset();
    m_state = StereoRendererState::UNINITIALIZED;
}

namespace {
bool SafeReleaseOwnedUiBridge() {
    __try {
        DX12UiSurfaceBridge::ReleaseOwnedGpuResources();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeClearRendererResources(DX12StereoRenderer* renderer) {
    if (!renderer) return true;
    __try {
        renderer->ClearInFlightGameResources();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeClearResourceManagerRetained(DX12StereoResourceManager* resMgr) {
    if (!resMgr) return true;
    __try {
        resMgr->ClearAllRetainedResources();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeClearStateTracker(DX12ResourceStateTracker* tracker) {
    if (!tracker) return true;
    __try {
        tracker->Clear();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace

void DX12GraphicsBackend::ReleaseResources() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!SafeDrainFenceManager(m_fenceManager.get(), m_commandQueue.Get())) {
        LOG_WARN("DX12GraphicsBackend: SEH fault draining fence manager in ReleaseResources.");
    }
    if (!SafeReleaseOwnedUiBridge()) {
        LOG_WARN("DX12GraphicsBackend: SEH fault releasing DX12UiSurfaceBridge resources.");
    }
    if (!SafeClearRendererResources(m_renderer.get())) {
        LOG_WARN("DX12GraphicsBackend: SEH fault clearing in-flight renderer resources.");
    }
    if (!SafeClearResourceManagerRetained(m_resourceManager.get())) {
        LOG_WARN("DX12GraphicsBackend: SEH fault clearing retained resource manager refs.");
    }
    if (!SafeClearStateTracker(m_stateTracker.get())) {
        LOG_WARN("DX12GraphicsBackend: SEH fault clearing DX12 resource state tracker.");
    }
    m_oxrLeftDest = nullptr;
    m_oxrRightDest = nullptr;
    m_oxrHudDest = nullptr;
}

void DX12GraphicsBackend::SetState(StereoRendererState state) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_state = state;
}

StereoRendererState DX12GraphicsBackend::GetState() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

bool DX12GraphicsBackend::Healthy() const {
    StereoRendererState s = GetState();
    return (s == StereoRendererState::READY || s == StereoRendererState::DEGRADED) && m_device != nullptr;
}

CameraSnapshot DX12GraphicsBackend::GetCamera() {
    // Rely on core logic, which has DX12 hooked versions updating it
    return SubsystemContext::Get().GetCameraLockManager()->GetSnapshot();
}

DepthSnapshot DX12GraphicsBackend::GetDepth() {
    return SubsystemContext::Get().GetDepthLockManager()->GetSnapshot();
}

void DX12GraphicsBackend::RenderStereo(
    const RenderFrameSnapshot& frameSnapshot,
    const CameraSnapshot& camSnapshot, 
    const DepthSnapshot& depthSnapshot, 
    const StereoParams& params,
    bool shouldAttemptStereo,
    void* uiMaskHandle) 
{
    if (m_state == StereoRendererState::UNINITIALIZED || m_state == StereoRendererState::FAILED) return;

    // Dynamically synchronize active main queue from Dx12LifecycleManager across swapchains
    ID3D12CommandQueue* activeQueue = Dx12LifecycleManager::Get().GetMainQueue();
    if (activeQueue) {
        m_commandQueue = activeQueue;
    }
    if (!m_commandQueue || !m_device) return;

    StereoConstants constants;
    constants.ipd = params.ipd;
    constants.nearPlane = params.nearPlane;
    constants.farPlane = params.farPlane;
    constants.convergence = params.convergence;
    constants.enableASW = params.enableASW;
    constants.aswTargetFps = params.aswTargetFps;

    EyeView leftEye, rightEye;
    StereoCameraGenerator::Generate(frameSnapshot, camSnapshot, constants, leftEye, rightEye);

    std::lock_guard<std::mutex> lock(m_mutex);

    // Free resources that completed execution on GPU
    m_fenceManager->ProcessDeferredReleases();

    // Wait for the next ring-buffer slot's GPU fence BEFORE updating CBV/SRV descriptors (HIGH-08)
    const uint32_t frameSlot = m_renderer->PrepareNextFrameSlot(m_fenceManager.get());
    if (m_renderer->IsPreparedSlotBusy()) {
        LOG_WARN("DX12GraphicsBackend: Frame slot %u still in flight after fence timeout; skipping frame to prevent GPU UAF.", frameSlot);
        return;
    }
    m_resourceManager->ClearSlotRetainedResources(frameSlot);
    if (m_dx12GpuProfiler) {
        m_dx12GpuProfiler->ReadCompletedPassMs(frameSlot);
    }

    // Check tracked DX12 barrier state for depth buffer so shader & barriers agree 100%
    bool depthStateVerified = false;
    bool depthReadable = false;
    DXGI_FORMAT depthResFmt = DXGI_FORMAT_UNKNOWN;
    uint32_t depthResFlags = 0;
    D3D12_RESOURCE_STATES trackedState = D3D12_RESOURCE_STATE_COMMON;
    DX12TrackedStateStatus barrierStatus = DX12TrackedStateStatus::NotTracked;
    if (depthSnapshot.IsValid() && depthSnapshot.identity.nativeHandle) {
        auto* depthRes = reinterpret_cast<ID3D12Resource*>(depthSnapshot.identity.nativeHandle);
        if (m_upscalerObserver) {
            m_upscalerObserver->ObserveDepthResource(depthRes);
        }
        depthReadable = InspectDepthResourceReadable(depthRes, depthResFmt, depthResFlags);
        barrierStatus = DX12BarrierBridge::QueryTrackedResourceState(depthRes, 0, trackedState);
        depthStateVerified = (barrierStatus == DX12TrackedStateStatus::Known);
    }

    const bool finalStereoEnabled = shouldAttemptStereo && depthStateVerified && depthReadable &&
                                    camSnapshot.IsValid() && depthSnapshot.IsValid();
    m_lastDepthVerifiedForStereo = (depthStateVerified && depthReadable && depthSnapshot.IsValid());

    // Menu quad weight (0 = Full-FOV 3D gameplay, 1 = Full-frame uncropped output for OpenXR XrCompositionLayerQuad).
    // When called from SubmitStereoFrame, m_menuModeWeight is already computed atomically before RenderStereo so the
    // compute shader and OpenXR quad layer switch on the exact same frame with zero half-warped transition frames.
    const auto* cfgMgr = SubsystemContext::Get().GetConfig();
    const VRConfig c = cfgMgr ? cfgMgr->GetConfig() : VRConfig{};
    const auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();

    if (!m_menuWeightPrepared) {
        const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool f8Down = !ctrlDown && ((GetAsyncKeyState(VK_F8) & 0x8000) != 0);
        if (f8Down && !m_f8WasDown) {
            m_manualMenuPeek = !m_manualMenuPeek;
            LOG_INFO("DX12GraphicsBackend: Manual Menu Quad toggled %s [F8].", m_manualMenuPeek ? "ON" : "OFF");
        }
        m_f8WasDown = f8Down;

        bool gameCursorVisible = false;
        if (!OverlayManager::GetInstance().IsOverlayVisible()) {
            CURSORINFO ci{};
            ci.cbSize = sizeof(ci);
            if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) != 0) {
                gameCursorVisible = true;
            }
        }
        const bool sceneIsTheater = (vrOrch && vrOrch->GetTelemetrySnapshot().activeSceneMode == SceneDisplayMode::THEATER_2D);
        const bool wantMenuQuad = c.forceCinemaMode || m_manualMenuPeek ||
                                  (c.autoTheaterMode && (gameCursorVisible || sceneIsTheater || !finalStereoEnabled));
        m_menuModeWeight = wantMenuQuad ? 1.0f : 0.0f;
    }

    const bool floatingHudActive = c.showVrHud && (!vrOrch || vrOrch->IsVrHudToggleActive());
    const float panBias = c.horizontalPanBias;

    // Build Tier 3 OSR dispatch parameters when preference allows OSR, depth resolution is usable
    // (>= 50% swapchain size in Auto so coarse sub-res depth buffers use fast single-pass reprojection),
    // and VRAM headroom (< 85% budget) is healthy
    bool preferOsr = false;
    DX12OsrDispatchParams osrParams{};
    if (finalStereoEnabled && m_osrReconstructor && m_osrReconstructor->IsReady()) {
        std::string pref = c.stereoModePreference;
        for (char& ch : pref) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const uint32_t colW = (camSnapshot.resourceIdentity.width > 0)
            ? camSnapshot.resourceIdentity.width
            : Dx12LifecycleManager::Get().GetWidth();
        const uint32_t colH = (camSnapshot.resourceIdentity.height > 0)
            ? camSnapshot.resourceIdentity.height
            : Dx12LifecycleManager::Get().GetHeight();
        const bool depthResSuitableForAutoOsr =
            depthSnapshot.IsValid() &&
            (depthSnapshot.identity.width * 2u >= colW) &&
            (depthSnapshot.identity.height * 2u >= colH);
        const bool prefAllowsOsr = (!c.forceCinemaMode) &&
                                   (pref == "osr" ||
                                    ((pref.empty() || pref == "auto" || pref == "auto_best") && depthResSuitableForAutoOsr));
        bool vramHeadroomOk = m_osrVramAllowed;
        if (m_dredDiagnostics) {
            const Dx12VramTelemetry v = m_dredDiagnostics->QueryVramTelemetry();
            if (v.valid && v.dedicatedBudgetBytes > 0) {
                const double ratio =
                    static_cast<double>(v.dedicatedUsageBytes) /
                    static_cast<double>(v.dedicatedBudgetBytes);
                if (m_osrVramAllowed) {
                    if (ratio >= 0.97) {
                        if (++m_osrVramHighStreak >= 30u) {
                            m_osrVramAllowed = false;
                            m_osrVramHighStreak = 0;
                            m_osrVramLowStreak = 0;
                            LOG_INFO("[OSR-VRAM] Disabling OSR due to sustained VRAM pressure (usage=%lluMB budget=%lluMB ratio=%.1f%%)",
                                     static_cast<unsigned long long>(v.dedicatedUsageBytes / (1024ULL * 1024ULL)),
                                     static_cast<unsigned long long>(v.dedicatedBudgetBytes / (1024ULL * 1024ULL)),
                                     ratio * 100.0);
                            if (m_osrReconstructor) {
                                m_osrReconstructor->ReleaseScratchResources(m_fenceManager.get());
                            }
                        }
                    } else {
                        m_osrVramHighStreak = 0;
                    }
                } else {
                    if (ratio <= 0.90) {
                        if (++m_osrVramLowStreak >= 120u) {
                            m_osrVramAllowed = true;
                            m_osrVramLowStreak = 0;
                            m_osrVramHighStreak = 0;
                            LOG_INFO("[OSR-VRAM] Re-enabling OSR after VRAM headroom recovered (usage=%lluMB budget=%lluMB ratio=%.1f%%)",
                                     static_cast<unsigned long long>(v.dedicatedUsageBytes / (1024ULL * 1024ULL)),
                                     static_cast<unsigned long long>(v.dedicatedBudgetBytes / (1024ULL * 1024ULL)),
                                     ratio * 100.0);
                        }
                    } else {
                        m_osrVramLowStreak = 0;
                    }
                }
                vramHeadroomOk = m_osrVramAllowed;
            }
        }
        if (prefAllowsOsr && vramHeadroomOk) {
            preferOsr = true;
            for (int k = 0; k < 4; ++k) {
                osrParams.leftEyeFovTan[k] = leftEye.fovTan[k];
                osrParams.rightEyeFovTan[k] = rightEye.fovTan[k];
            }
            const float gAspect = (colW > 0 && colH > 0)
                ? (static_cast<float>(colW) / static_cast<float>(colH))
                : (16.0f / 9.0f);
            osrParams.gameAspect = (gAspect >= 0.5f && gAspect <= 4.0f) ? gAspect : (16.0f / 9.0f);
            float gTanX = 1.0f;
            float gTanY = 1.0f / osrParams.gameAspect;
            const float p00 = std::abs(camSnapshot.projection.m[0][0]);
            const float p11 = std::abs(camSnapshot.projection.m[1][1]);
            if (p00 > 0.25f && p00 < 5.0f && p11 > 0.25f && p11 < 5.0f) {
                gTanX = (std::min)(2.50f, (std::max)(0.45f, 1.0f / p00));
                gTanY = (std::min)(1.80f, (std::max)(0.25f, 1.0f / p11));
            } else if (vrOrch && vrOrch->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP) {
                const float oxrSpanY = 0.5f * ((leftEye.fovTan[3] - leftEye.fovTan[2]) +
                                               (rightEye.fovTan[3] - rightEye.fovTan[2])) * 0.5f;
                if (oxrSpanY > 0.35f && oxrSpanY < 2.0f) {
                    gTanY = (std::min)(1.80f, (std::max)(0.85f, oxrSpanY));
                    gTanX = (std::min)(2.50f, (std::max)(0.90f, gTanY * osrParams.gameAspect));
                }
            }
            osrParams.gameTanHalfFovX = gTanX;
            osrParams.gameTanHalfFovY = gTanY;
            float resolvedIpd = (c.ipd > 0.01f && c.ipd < 0.15f) ? c.ipd : 0.064f;
            if (std::abs(resolvedIpd - 0.064f) < 0.0005f && vrOrch) {
                const VrFramePosePacket oxrPose = vrOrch->GetPoseRig().ReadLatest();
                if (oxrPose.trackingValid && std::isfinite(oxrPose.measuredIpdMeters) &&
                    oxrPose.measuredIpdMeters >= 0.052f && oxrPose.measuredIpdMeters <= 0.078f) {
                    resolvedIpd = oxrPose.measuredIpdMeters;
                }
            }
            osrParams.halfIpdMeters = resolvedIpd * 0.5f;
            const bool effectiveRevZ = camSnapshot.reversedZ ||
                                       (depthSnapshot.convention == DepthConvention::ReverseZ) ||
                                       c.reverseZ;
            float osrNear = (params.nearPlane > 0.001f) ? params.nearPlane : 0.1f;
            float osrFar = (params.farPlane > osrNear) ? params.farPlane : 1000.0f;
            const float p22 = camSnapshot.projection.m[2][2];
            const float p32 = camSnapshot.projection.m[3][2];
            if (std::isfinite(p22) && std::isfinite(p32) && std::abs(p32) > 1e-4f) {
                if (effectiveRevZ) {
                    const float absP22 = std::abs(p22);
                    const float absP32 = std::abs(p32);
                    if (absP22 < 1e-5f) {
                        if (absP32 >= 0.01f && absP32 <= 5.0f) {
                            osrNear = absP32;
                            osrFar = 1000.0f;
                        }
                    } else {
                        const float estNear = absP32 / (1.0f + absP22);
                        const float estFar = absP32 / absP22;
                        if (estNear >= 0.01f && estNear <= 5.0f && estFar > estNear + 5.0f && estFar <= 50000.0f) {
                            osrNear = estNear;
                            osrFar = estFar;
                        }
                    }
                } else if (std::abs(p22) > 0.5f && std::abs(p22 - 1.0f) > 1e-5f) {
                    const float estNear = std::abs(p32 / p22);
                    const float estFar = std::abs(p32 / (p22 - (p22 > 0.0f ? 1.0f : -1.0f)));
                    if (estNear >= 0.01f && estNear <= 5.0f && estFar > estNear + 5.0f && estFar <= 50000.0f) {
                        osrNear = estNear;
                        osrFar = estFar;
                    }
                }
            }
            osrParams.nearPlane = osrNear;
            osrParams.farPlane = osrFar;
            const bool isFppMode = (vrOrch && vrOrch->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP);
            const float effectiveConvergence = isFppMode ? (std::max)(c.convergence, 5.0f) : c.convergence;
            osrParams.depthStrength = (effectiveConvergence > 0.5f)
                ? (std::min)(1.65f, (std::max)(0.75f, std::sqrt(5.0f / effectiveConvergence)))
                : 1.0f;
            osrParams.isReversedZ = effectiveRevZ;
            osrParams.contrast = (c.contrast > 0.0f) ? c.contrast : 1.0f;
            osrParams.saturation = (c.saturation > 0.0f) ? c.saturation : 1.0f;
            osrParams.brightness = (c.brightness > 0.0f) ? c.brightness : 1.0f;
            const DXGI_FORMAT targetFmt = m_resourceManager ? m_resourceManager->GetTargetFormat() : DXGI_FORMAT_UNKNOWN;
            const bool targetIsSrgb = (targetFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                       targetFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
            osrParams.srgbCorrection = (c.srgbCorrection && !targetIsSrgb);
            if (targetFmt == DXGI_FORMAT_R16G16B16A16_FLOAT || targetFmt == DXGI_FORMAT_R32G32B32A32_FLOAT) {
                osrParams.outputDitherScale = 0.0f;
            } else if (targetFmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
                osrParams.outputDitherScale = 1.0f / 1023.0f;
            } else {
                osrParams.outputDitherScale = 1.0f / 255.0f;
            }
            osrParams.debugFlags =
                (c.debugBypassCAS ? 1u : 0u) |
                (c.debugBypassCASGate ? 2u : 0u) |
                (c.debugBypassBilateral ? 4u : 0u) |
                (c.debugBypassPass3Blur ? 8u : 0u) |
                (c.debugBypassCatmullRom ? 16u : 0u);
            osrParams.hudDistance = (c.hudDistance >= 0.8f && c.hudDistance <= 4.0f) ? c.hudDistance : 1.5f;
            osrParams.vignetteRadius = 1.0f;
            osrParams.vignetteFeather = 0.0f;
            osrParams.menuModeWeight = m_menuModeWeight;
            osrParams.horizontalPanBias = panBias;
            osrParams.floatingHudEnabled = floatingHudActive;
            osrParams.hudOpacity = c.hudOpacity;
            osrParams.hudScale = c.hudScale;
            osrParams.uiOverlayMode = (m_shaderHudActive && m_menuModeWeight < 0.50f) ? 1u : 0u;
            osrParams.uiOverlayAspect = m_shaderHudAspect;
            osrParams.menuDistance = (c.theaterDistance >= 1.2f && c.theaterDistance <= 5.0f) ? c.theaterDistance : 2.35f;
            osrParams.menuYawDelta = m_menuYawDelta;
            osrParams.menuPitchDelta = m_menuPitchDelta;
            osrParams.hudCurvature = c.curvedHud ? (std::min)(0.45f, (std::max)(0.0f, c.hudCurvature)) : 0.0f;
            osrParams.uiPanelCurvedMenu = m_uiPanelCurvedMenu;
            osrParams.laserActive = m_laserActive;
            for (int k = 0; k < 3; ++k) {
                osrParams.laserOrigin[k] = m_laserOrigin[k];
                osrParams.laserHit[k] = m_laserHit[k];
            }
            osrParams.hudPresentationMode = m_activeHudShaderParams.hudPresentationMode;
            osrParams.hudYawDelta = m_activeHudShaderParams.hudYawDelta;
            osrParams.hudPitchDelta = m_activeHudShaderParams.hudPitchDelta;
            osrParams.hudVerticalOffset = m_activeHudShaderParams.hudVerticalOffset;
            osrParams.hudHorizontalOffset = m_activeHudShaderParams.hudHorizontalOffset;
            osrParams.hudBrightnessCap = m_activeHudShaderParams.hudBrightnessCap;
            osrParams.subtitleOpacity = m_activeHudShaderParams.subtitleOpacity;
            osrParams.subtitleDistance = m_activeHudShaderParams.subtitleDistance;
            osrParams.subtitleScale = m_activeHudShaderParams.subtitleScale;
            osrParams.subtitleVerticalOffset = m_activeHudShaderParams.subtitleVerticalOffset;
            osrParams.objectiveOpacity = m_activeHudShaderParams.objectiveOpacity;
            osrParams.objectiveDistance = m_activeHudShaderParams.objectiveDistance;
            osrParams.objectiveScale = m_activeHudShaderParams.objectiveScale;
            osrParams.objectiveHorizontalOffset = m_activeHudShaderParams.objectiveHorizontalOffset;
            osrParams.objectiveVerticalOffset = m_activeHudShaderParams.objectiveVerticalOffset;
            osrParams.modalOpacity = m_activeHudShaderParams.modalOpacity;
            if (m_activeHudShaderParams.hudPresentationMode != 0u) {
                osrParams.hudDistance = m_activeHudShaderParams.effectiveDistance;
                osrParams.hudScale = m_activeHudShaderParams.effectiveScale;
                osrParams.hudCurvature = m_activeHudShaderParams.effectiveCurvature;
                osrParams.hudOpacity = m_activeHudShaderParams.effectiveOpacity;
            }
        }
    }

    // Update resources based on new snapshots (like handling resizes) and write stereo matrices
    const bool wantInShaderHud = (m_shaderHudActive && m_shaderHudRes != nullptr && m_menuModeWeight < 0.50f);
    m_resourceManager->UpdateFrameResources(
        m_device.Get(), leftEye, rightEye, camSnapshot, depthSnapshot,
        shouldAttemptStereo, frameSlot, depthStateVerified,
        m_menuModeWeight, panBias, floatingHudActive,
        m_menuYawDelta, m_menuPitchDelta,
        wantInShaderHud ? m_shaderHudRes : nullptr,
        wantInShaderHud ? 1u : 0u,
        m_shaderHudAspect,
        m_uiPanelCurvedMenu,
        m_laserActive,
        m_laserOrigin,
        m_laserHit,
        &m_activeHudShaderParams);

    // Perform rendering dispatch and synchronize
    bool osrExecuted = false;
    const float proj00 = camSnapshot.projection.m[0][0];
    const float proj11 = camSnapshot.projection.m[1][1];
    const bool validCamProj = camSnapshot.IsValid() &&
        std::isfinite(proj00) && std::isfinite(proj11) &&
        std::abs(proj00) > 0.05f && std::abs(proj11) > 0.05f;
    bool renderCustomViewmodel =
        finalStereoEnabled &&
        (m_menuModeWeight <= 0.01f) &&
        validCamProj &&
        c.allowSyntheticFppViewmodel &&
        c.thirdPersonObstructionCleared &&
        vrOrch &&
        vrOrch->ShouldRenderCustomFppViewmodel();
    const bool flatOrMenuContext =
        (m_menuModeWeight >= 0.50f) ||
        OverlayManager::GetInstance().IsOverlayVisible() ||
        m_uiPanelCurvedMenu ||
        m_laserActive ||
        m_menuHandBeams.left.active ||
        m_menuHandBeams.right.active;
    bool renderMenuHands = (!renderCustomViewmodel) && flatOrMenuContext && (vrOrch != nullptr);
    const HandRigVisualFrame handRigFrame = (vrOrch && c.enableHandInteraction)
        ? vrOrch->GetHandRigVisualFrame()
        : HandRigVisualFrame{};
    bool renderTrackedHandRig =
        (!renderCustomViewmodel) &&
        handRigFrame.enabled &&
        (handRigFrame.hands[0].visible || handRigFrame.hands[1].visible);

    VrFramePosePacket fppPosePacket{};
    if (renderCustomViewmodel || renderMenuHands || renderTrackedHandRig) {
        fppPosePacket = vrOrch->GetPoseRig().ReadLatest();
        auto validFovTan = [](const StereixFovTangents& f) {
            return std::isfinite(f.tanLeft) && std::isfinite(f.tanRight) &&
                   std::isfinite(f.tanDown) && std::isfinite(f.tanUp) &&
                   (f.tanRight > f.tanLeft + 0.05f) && (f.tanUp > f.tanDown + 0.05f);
        };
        if (!fppPosePacket.trackingValid ||
            (fppPosePacket.rawHeadPose.validFlags & 3u) != 3u ||
            !validFovTan(fppPosePacket.eyeFovTan[0]) ||
            !validFovTan(fppPosePacket.eyeFovTan[1])) {
            renderCustomViewmodel = false;
            renderMenuHands = false;
            renderTrackedHandRig = false;
        } else if (renderMenuHands && !(fppPosePacket.hands[0].isTracked || fppPosePacket.hands[1].isTracked) && !renderTrackedHandRig) {
            renderMenuHands = false;
        }
    }
    bool success = m_renderer->RenderStereo(
        m_commandQueue.Get(), 
        m_resourceManager.get(), 
        m_psoCache.get(), 
        m_stateTracker.get(), 
        m_fenceManager.get(), 
        camSnapshot, 
        depthSnapshot,
        m_oxrLeftDest,
        m_oxrRightDest,
        shouldAttemptStereo && depthStateVerified,
        uiMaskHandle ? (ID3D12Resource*)uiMaskHandle : nullptr,
        m_oxrHudDest,
        m_dx12GpuProfiler.get(),
        m_dredDiagnostics.get(),
        preferOsr ? m_osrReconstructor.get() : nullptr,
        preferOsr ? &osrParams : nullptr,
        &osrExecuted,
        renderCustomViewmodel,
        (renderCustomViewmodel || renderMenuHands || renderTrackedHandRig) ? &fppPosePacket : nullptr,
        renderMenuHands,
        renderMenuHands ? &m_menuHandBeams : nullptr,
        renderTrackedHandRig ? &handRigFrame : nullptr);
    m_lastOsrExecuted = osrExecuted;
    if (osrExecuted) {
        m_osrIdleFrames = 0u;
    } else if (m_osrReconstructor && m_osrIdleFrames < 600u) {
        if (++m_osrIdleFrames == 600u) {
            m_osrReconstructor->ReleaseScratchResources(m_fenceManager.get());
            LOG_INFO("[OSR-VRAM] Reclaimed idle OSR scratch buffers after 600 non-OSR frames.");
        }
    }

    {
        static uint64_t s_diagFrames = 0;
        static uint32_t s_lastSignature = 0xFFFFFFFFu;
        const uint32_t sig = (camSnapshot.IsValid() ? 1u : 0u) |
                             (depthSnapshot.IsValid() ? 2u : 0u) |
                             (depthReadable ? 4u : 0u) |
                             (depthStateVerified ? 8u : 0u) |
                             (shouldAttemptStereo ? 16u : 0u) |
                             (finalStereoEnabled ? 32u : 0u) |
                             (osrExecuted ? 64u : 0u) |
                             (static_cast<uint32_t>(barrierStatus) << 8u);
        if (sig != s_lastSignature || (s_diagFrames % 240ULL) == 0ULL) {
            s_lastSignature = sig;
            const auto bStats = DX12BarrierBridge::GetStats();
            const auto dStats = Dx12DescriptorTracker::Get().GetStats();
            LOG_INFO("[STEREO-DIAG] camValid=%d depthValid=%d depth=%ux%u dsvFmt=%lld resFmt=%d flags=0x%X readable=%d barrier=%s state=0x%X compatStereo=%d finalStereo=%d osrExec=%d | dsv(reg=%llu cnt=%zu hit=%llu miss=%llu drop=%llu stale=%llu lastDrop=%ux%u dF=%lld rF=%lld fl=0x%X) | barriers(rec=%llu,com=%llu,split=%llu,enh=%llu,res=%zu)",
                     camSnapshot.IsValid() ? 1 : 0,
                     depthSnapshot.IsValid() ? 1 : 0,
                     depthSnapshot.identity.width,
                     depthSnapshot.identity.height,
                     static_cast<long long>(depthSnapshot.identity.format),
                     static_cast<int>(depthResFmt),
                     depthResFlags,
                     depthReadable ? 1 : 0,
                     DX12BarrierBridge::StatusName(barrierStatus),
                     static_cast<unsigned>(trackedState),
                     shouldAttemptStereo ? 1 : 0,
                     finalStereoEnabled ? 1 : 0,
                     osrExecuted ? 1 : 0,
                     static_cast<unsigned long long>(dStats.registerCalls),
                     dStats.dsvCount,
                     static_cast<unsigned long long>(dStats.resolveHits),
                     static_cast<unsigned long long>(dStats.resolveMisses),
                     static_cast<unsigned long long>(dStats.resolveNotReadableDrops),
                     static_cast<unsigned long long>(dStats.resolveStaleResourceDrops),
                     dStats.lastDroppedWidth, dStats.lastDroppedHeight,
                     static_cast<long long>(dStats.lastDroppedDsvFormat),
                     static_cast<long long>(dStats.lastDroppedResFormat),
                     dStats.lastDroppedFlags,
                     static_cast<unsigned long long>(bStats.recordedBarriers),
                     static_cast<unsigned long long>(bStats.committedBarriers),
                     static_cast<unsigned long long>(bStats.splitBarriersObserved),
                     static_cast<unsigned long long>(bStats.enhancedBarriersObserved),
                     bStats.trackedResources);
        }
        ++s_diagFrames;
    }
        
    if (success) {
        m_state = StereoRendererState::READY;
    } else {
        m_state = StereoRendererState::DEGRADED;
    }
}

void* DX12GraphicsBackend::GetLeftEyeTexture() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_resourceManager ? m_resourceManager->GetLeftEyeTexture() : nullptr;
}

void* DX12GraphicsBackend::GetRightEyeTexture() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_resourceManager ? m_resourceManager->GetRightEyeTexture() : nullptr;
}

void DX12GraphicsBackend::SetOpenXRSwapchainImages(ID3D12Resource* left, ID3D12Resource* right) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_oxrLeftDest = left;
    m_oxrRightDest = right;
}

bool DX12GraphicsBackend::CreateOpenXRSession(openxr::OpenXRRuntimeManager* xrRuntime, const RenderFrameSnapshot& snapshot) {
    if (!xrRuntime) return false;

    // OpenXR REQUIRES xrGetD3D12GraphicsRequirementsKHR before xrCreateSession
    LUID adapterLuid{};
    if (!xrRuntime->CheckDX12GraphicsRequirements(&adapterLuid)) {
        LOG_ERROR("DX12GraphicsBackend: CheckDX12GraphicsRequirements failed!");
    } else {
        LOG_INFO("DX12GraphicsBackend: DX12 graphics requirements satisfied (LUID: %08x:%08x).",
                 adapterLuid.HighPart, adapterLuid.LowPart);
    }
    bool sessionOk = xrRuntime->CreateSessionDX12(
        static_cast<ID3D12Device *>(snapshot.nativeDevice),
        static_cast<ID3D12CommandQueue *>(snapshot.nativeContext));
    if (sessionOk) {
        LOG_INFO("DX12GraphicsBackend: DX12 OpenXR session created successfully!");
    } else {
        LOG_ERROR("DX12GraphicsBackend: DX12 OpenXR session creation FAILED!");
    }
    return sessionOk;
}

void DX12GraphicsBackend::SubmitStereoFrame(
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
    void* uiMaskHandle
) {
    ID3D12Resource *leftDest = nullptr;
    ID3D12Resource *rightDest = nullptr;
    XrPosef leftPose, rightPose;
    XrFovf leftFov, rightFov;

    const auto* cfgMgr = SubsystemContext::Get().GetConfig();
    const VRConfig c = cfgMgr ? cfgMgr->GetConfig() : VRConfig{};
    const auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();
    const XrSpace activeRefSpace = xrRuntime->GetReferenceSpace(c.seatedMode);

    {
        ScopedCpuTimer oxrTimer(&cpuProfiler, CpuSegment::OpenXrSubmission);
        if (oxrSubmitter->BeginAndAcquireDX12(xrRuntime->GetSession(),
                                              activeRefSpace,
                                              oxrSwapchain,
                                              leftDest, rightDest,
                                              leftPose, leftFov, rightPose, rightFov)) {
            openxr::OpenXRFrameSubmitter::ScopedSubmissionGuard oxrGuard(
                oxrSubmitter, xrRuntime->GetSession(), oxrSwapchain);

            struct ScopedSubmitStateReset {
                DX12GraphicsBackend& self;
                ~ScopedSubmitStateReset() {
                    std::lock_guard<std::mutex> hudLock(self.m_mutex);
                    self.m_oxrLeftDest = nullptr;
                    self.m_oxrRightDest = nullptr;
                    self.m_oxrHudDest = nullptr;
                    self.m_shaderHudActive = false;
                    self.m_shaderHudRes = nullptr;
                    self.m_uiPanelCurvedMenu = false;
                    self.m_laserActive = false;
                    self.m_menuHandBeams = {};
                    self.m_menuWeightPrepared = false;
                }
            } stateResetGuard{*this};

            currentSnapshot.leftPose = leftPose;
            currentSnapshot.leftFov = leftFov;
            currentSnapshot.rightPose = rightPose;
            currentSnapshot.rightFov = rightFov;
            OverlayManager::GetInstance().SetEyeStereoCalibrationRadians(
                leftFov.angleLeft, leftFov.angleRight, leftFov.angleDown, leftFov.angleUp,
                rightFov.angleLeft, rightFov.angleRight, rightFov.angleDown, rightFov.angleUp,
                params.ipd);

            if (oxrSwapchain && m_resourceManager) {
                if (oxrSwapchain->GetFormat() > 0) {
                    m_resourceManager->SetTargetFormat(static_cast<DXGI_FORMAT>(oxrSwapchain->GetFormat()));
                }
                uint32_t oxrW = oxrSwapchain->GetWidth();
                uint32_t oxrH = oxrSwapchain->GetHeight();
                if (oxrW > 0 && oxrH > 0) {
                    m_resourceManager->SetTargetDimensions(oxrW, oxrH);
                }
            }

            SetOpenXRSwapchainImages(leftDest, rightDest);

            // 1. Evaluate GTAVXR-style World-Anchored Menu/Pause Quad state BEFORE RenderStereo
            //    so the shader and OpenXR XrCompositionLayerQuad flip atomically on the exact same frame.
            //    Guard F6/F7/F8 with !ctrlDown so blind-in-VR Ctrl+F10 captures never accidentally toggle modes.
            const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool f8Down = !ctrlDown && ((GetAsyncKeyState(VK_F8) & 0x8000) != 0);
            if (f8Down && !m_f8WasDown) {
                m_menuOverrideMode = (m_menuOverrideMode + 1) % 3;
                m_manualMenuPeek = (m_menuOverrideMode == 1);
                const char* modeLabel = (m_menuOverrideMode == 0) ? "AUTO" : (m_menuOverrideMode == 1 ? "FORCE_MENU_QUAD" : "FORCE_3D_GAMEPLAY");
                LOG_INFO("DX12GraphicsBackend: Menu Quad mode cycled to %s [F8].", modeLabel);
            }
            m_f8WasDown = f8Down;

            const bool f7Down = !ctrlDown && ((GetAsyncKeyState(VK_F7) & 0x8000) != 0);
            if (f7Down && !m_f7WasDown) {
                m_usePreUiScene = !m_usePreUiScene;
                LOG_INFO("DX12GraphicsBackend: Pre-UI Clean 3D Scene Split toggled %s [F7].", m_usePreUiScene ? "ON" : "OFF");
            }
            m_f7WasDown = f7Down;

            const bool f6Down = !ctrlDown && ((GetAsyncKeyState(VK_F6) & 0x8000) != 0);
            if (f6Down && !m_f6WasDown) {
                m_laserMode = (m_laserMode + 1) % 3;
                const char* laserLabel = (m_laserMode == 0) ? "AUTO" : (m_laserMode == 1 ? "ALWAYS_ON" : "OFF");
                LOG_INFO("DX12GraphicsBackend: 3D Blue Hand Laser Pointer cycled to %s [F6].", laserLabel);
            }
            m_f6WasDown = f6Down;

            bool gameCursorVisible = false;
            if (!OverlayManager::GetInstance().IsOverlayVisible()) {
                CURSORINFO ci{};
                ci.cbSize = sizeof(ci);
                if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) != 0) {
                    gameCursorVisible = true;
                }
            }
            const bool sceneIsTheater = (vrOrch && vrOrch->GetTelemetrySnapshot().activeSceneMode == SceneDisplayMode::THEATER_2D);

            bool canRun3dStereo = false;
            if (shouldAttemptStereo && camSnapshot.IsValid() && depthSnapshot.IsValid() && depthSnapshot.identity.nativeHandle) {
                auto* depthRes = reinterpret_cast<ID3D12Resource*>(depthSnapshot.identity.nativeHandle);
                DXGI_FORMAT tmpFmt = DXGI_FORMAT_UNKNOWN;
                uint32_t tmpFlags = 0;
                D3D12_RESOURCE_STATES tmpSt = D3D12_RESOURCE_STATE_COMMON;
                if (InspectDepthResourceReadable(depthRes, tmpFmt, tmpFlags) &&
                    DX12BarrierBridge::QueryTrackedResourceState(depthRes, 0, tmpSt) == DX12TrackedStateStatus::Known) {
                    canRun3dStereo = true;
                }
            }

            // Hysteresis on stereo availability: prevents 1-frame depth dropouts from flickering the OpenXR Menu Quad
            if (canRun3dStereo) {
                m_stereoLostStreak = 0;
                if (++m_stereoReadyStreak >= 6u) {
                    m_stereoLostLatched = false;
                }
            } else {
                m_stereoReadyStreak = 0;
                if (++m_stereoLostStreak >= 18u) {
                    m_stereoLostLatched = true;
                }
            }

            const uint32_t gameW = (currentSnapshot.width > 0) ? currentSnapshot.width : 1920u;
            const uint32_t gameH = (currentSnapshot.height > 0) ? currentSnapshot.height : 1080u;
            const float gameAspect = (gameH > 0) ? (static_cast<float>(gameW) / static_cast<float>(gameH)) : (16.0f / 9.0f);

            // 2. CyberpunkVR-style DX12 Separate Transparent UI Render-Target Discovery (zero opaque cutouts!)
            DX12UiSurfaceCandidate bestUiSurface{};
            DX12UiSurfaceStats uiStats{};
            auto* backBufRes = reinterpret_cast<ID3D12Resource*>(currentSnapshot.backBuffer);
            const bool foundUiSurface = DX12UiSurfaceBridge::ConsumeFrameUiSurface(
                backBufRes, gameW, gameH, bestUiSurface, uiStats);
            DX12UiSnapshotState uiSnap{};
            const bool hasFreshUiSnapshot = DX12UiSurfaceBridge::ConsumeUiSnapshotState(uiSnap);

            // Zero-stall 32-point semantic multi-zone UI alpha probe:
            uint32_t uiOpaqueSamples = 0;
            uint32_t uiSolidSamples = 0;
            uint32_t uiTotalSamples = 16;
            UiZoneOccupancy uiZones{};
            const bool uiProbeValid = (m_renderer && m_renderer->GetLastUiAlphaCoverage(uiOpaqueSamples, uiSolidSamples, uiTotalSamples));
            if (m_renderer) {
                m_renderer->GetLastUiZoneOccupancy(uiZones);
            }
            if (foundUiSurface) {
                m_uiMissingStreak = 0;
                if (uiProbeValid) {
                    if (uiOpaqueSamples >= 12u && uiSolidSamples >= 1u) {
                        m_uiMenuLowStreak = 0;
                        if (++m_uiMenuHighStreak >= 2u) {
                            m_uiFullscreenMenuLatched = true;
                        }
                    } else if (uiOpaqueSamples <= 8u || uiSolidSamples == 0u) {
                        m_uiMenuHighStreak = 0;
                        if (++m_uiMenuLowStreak >= 3u) {
                            m_uiFullscreenMenuLatched = false;
                        }
                    }

                    // Distinguish 100%-solid opaque loading/transition curtains (sol >= 14/16)
                    // from translucent Pause/Menu overlays over live gameplay (sol < 14/16).
                    if (uiSolidSamples >= 14u) {
                        m_uiOpaqueLowStreak = 0;
                        if (++m_uiOpaqueHighStreak >= 2u) {
                            m_uiOpaqueCoverLatched = true;
                        }
                    } else if (uiSolidSamples <= 10u) {
                        m_uiOpaqueHighStreak = 0;
                        if (++m_uiOpaqueLowStreak >= 3u) {
                            m_uiOpaqueCoverLatched = false;
                        }
                    }
                }
            } else {
                // Hysteresis on transient 1-frame dBnd0 UI RT dips so Menu Quad never flashes for 1 frame
                if (++m_uiMissingStreak >= 15u) {
                    m_uiMenuHighStreak = 0;
                    m_uiMenuLowStreak = 0;
                    m_uiFullscreenMenuLatched = false;
                    m_uiOpaqueHighStreak = 0;
                    m_uiOpaqueLowStreak = 0;
                    m_uiOpaqueCoverLatched = false;
                }
            }

            // 3-Mode Automatic VR Display Split:
            //   Mode 0: Full-FOV 3D Gameplay + Pure-Transparent Floating HUD / Radial Weapon Wheel (zero rim box!)
            //   Mode 1: Curved Floating Pause/Controls Menu LIVE OVER the dimmed 3D World!
            //           (active only when UI backdrop is genuinely translucent, i.e., !m_uiOpaqueCoverLatched)
            //   Mode 2: Gently Curved 16:9 Floating Cinema Screen over Dark Theater Void
            //           (Title/Loading/Opaque curtains where m_uiOpaqueCoverLatched==1 or stereo is inactive)
            ID3D12Resource* liveUiSource = (hasFreshUiSnapshot && uiSnap.snapshotResource != nullptr)
                ? uiSnap.snapshotResource
                : (foundUiSurface ? bestUiSurface.resource : nullptr);
            const uint32_t liveUiW = (hasFreshUiSnapshot && uiSnap.width > 0) ? uiSnap.width : bestUiSurface.width;
            const uint32_t liveUiH = (hasFreshUiSnapshot && uiSnap.height > 0) ? uiSnap.height : bestUiSurface.height;
            // Use hysteresis-latched !m_stereoLostLatched (never raw 1-frame canRun3dStereo dips!)
            // so 1-frame depth hiccups during Pause menus never flash cinema=1 for a single frame.
            const bool hasLive3dBackdrop = (!m_stereoLostLatched && liveUiSource != nullptr &&
                                            InspectUiResourceSrvReadable(liveUiSource));
            const VrFramePosePacket posePkt = vrOrch ? vrOrch->GetPoseRig().ReadLatest() : VrFramePosePacket{};

            // Compute exact eye midpoint pose BEFORE RenderStereo for world-anchored 6DOF stereo Menu, HUD & 3D Laser
            XrPosef headMid = leftPose;
            headMid.position.x = 0.5f * (leftPose.position.x + rightPose.position.x);
            headMid.position.y = 0.5f * (leftPose.position.y + rightPose.position.y);
            headMid.position.z = 0.5f * (leftPose.position.z + rightPose.position.z);
            const float curHeadYaw = ExtractYawRad(headMid.orientation);
            const float curHeadPitch = ExtractPitchRad(headMid.orientation);

            static auto s_prevHudTime = std::chrono::steady_clock::now();
            const auto nowHudTime = std::chrono::steady_clock::now();
            const float dtHudSec = (std::min)(0.25f, (std::max)(0.001f,
                std::chrono::duration<float>(nowHudTime - s_prevHudTime).count()));
            s_prevHudTime = nowHudTime;

            const bool floatingHudToggle = c.showVrHud && (!vrOrch || vrOrch->IsVrHudToggleActive());
            const bool translucentMenuCandidate =
                (m_menuOverrideMode == 0) && !c.forceCinemaMode && !m_stereoLostLatched &&
                hasLive3dBackdrop && m_uiFullscreenMenuLatched && !m_uiOpaqueCoverLatched;

            VrHudPresentationConfig hudCfg{};
            hudCfg.showVrHud = floatingHudToggle;
            hudCfg.hideOriginalHud = c.hideOriginalHud;
            hudCfg.fallbackToOriginalHud = c.fallbackToOriginalHud;
            hudCfg.peripheralAdaptationEnabled = c.peripheralHudAdaptation;
            hudCfg.curvedHud = c.curvedHud;
            hudCfg.hudDistance = c.hudDistance;
            hudCfg.hudScale = c.hudScale;
            hudCfg.hudCurvature = c.hudCurvature;
            hudCfg.hudOpacity = c.hudOpacity;
            hudCfg.hudVerticalOffset = c.hudVerticalOffset;
            hudCfg.hudHorizontalOffset = c.hudHorizontalOffset;
            hudCfg.hudYawDeadzoneDeg = c.hudYawDeadzoneDeg;
            hudCfg.hudBrightnessCap = c.hudBrightnessCap;
            hudCfg.fadeInSec = c.hudFadeInSec;
            hudCfg.fadeOutSec = c.hudFadeOutSec;
            hudCfg.combatHudEnabled = c.combatHudEnabled;
            hudCfg.survivalHudEnabled = c.survivalHudEnabled;
            hudCfg.currencyHudEnabled = c.currencyHudEnabled;
            hudCfg.subtitlesEnabled = c.subtitlesEnabled;
            hudCfg.subtitleDistance = c.subtitleDistance;
            hudCfg.subtitleScale = c.subtitleScale;
            hudCfg.subtitleVerticalOffset = c.subtitleVerticalOffset;
            hudCfg.subtitleCurvature = c.subtitleCurvature;
            hudCfg.subtitlePersistenceSec = c.subtitlePersistenceSec;
            hudCfg.objectivesEnabled = c.objectivesEnabled;
            hudCfg.objectiveDistance = c.objectiveDistance;
            hudCfg.objectiveScale = c.objectiveScale;
            hudCfg.objectiveHorizontalOffset = c.objectiveHorizontalOffset;
            hudCfg.objectiveVerticalOffset = c.objectiveVerticalOffset;
            hudCfg.objectivePersistenceSec = c.objectivePersistenceSec;
            hudCfg.tutorialModalEnabled = c.tutorialModalEnabled;
            hudCfg.tutorialModalDistance = c.tutorialModalDistance;
            hudCfg.tutorialModalScale = c.tutorialModalScale;
            hudCfg.tutorialModalVerticalOffset = c.tutorialModalVerticalOffset;
            hudCfg.tutorialModalCurvature = c.tutorialModalCurvature;

            VrHudFrameInput hudIn{};
            hudIn.uiSurfaceFound = foundUiSurface && (liveUiSource != nullptr);
            hudIn.freshUiSnapshot = hasFreshUiSnapshot;
            hudIn.originalHudClearedThisFrame = uiSnap.clearedGameUiThisFrame;
            hudIn.preUiSceneActive = m_usePreUiScene;
            hudIn.theaterModeActive = (m_menuOverrideMode == 1) || c.forceCinemaMode || sceneIsTheater || m_stereoLostLatched;
            hudIn.opaqueCurtainLatched = m_uiOpaqueCoverLatched;
            hudIn.translucentMenuLatched = translucentMenuCandidate;
            hudIn.gameCursorVisible = gameCursorVisible;
            hudIn.leftHandTracked = posePkt.hands[0].isTracked;
            hudIn.headYawRad = curHeadYaw;
            hudIn.headPitchRad = curHeadPitch;
            hudIn.dtSeconds = dtHudSec;
            hudIn.forceRecenter = false;
            hudIn.zones = uiZones;

            const auto hudCpuT0 = std::chrono::steady_clock::now();
            m_lastHudOutput = m_hudPresentation.Update(hudCfg, hudIn);
            const auto hudCpuT1 = std::chrono::steady_clock::now();
            const long long hudCpuUs = std::chrono::duration_cast<std::chrono::microseconds>(hudCpuT1 - hudCpuT0).count();

            const bool tutorialModalActive =
                (m_lastHudOutput.shader.hudPresentationMode == 2u) &&
                !m_lastHudOutput.suppressDuplicateOverlay &&
                !m_lastHudOutput.originalHudPreserved;
            const bool translucentMenuActive =
                translucentMenuCandidate && !tutorialModalActive &&
                !c.fallbackToOriginalHud && floatingHudToggle &&
                !m_lastHudOutput.suppressDuplicateOverlay;

            const bool layer2LiveGameplay = (vrOrch && vrOrch->IsExternalPluginConnected() && !sceneIsTheater && !m_stereoLostLatched);
            const bool autoWantMenu = c.autoTheaterMode &&
                (sceneIsTheater || m_stereoLostLatched ||
                 (m_uiFullscreenMenuLatched && !translucentMenuActive && !m_hudPresentation.IsTutorialModalLatched()) ||
                 (!layer2LiveGameplay && gameCursorVisible && !hasLive3dBackdrop));
            const bool wantMenuQuad = (m_menuOverrideMode == 2)
                ? false
                : (c.forceCinemaMode || (m_menuOverrideMode == 1) || autoWantMenu);
            if (wantMenuQuad != m_lastMenuQuadActive || translucentMenuActive != m_lastTranslucentMenuActive) {
                m_lastMenuQuadActive = wantMenuQuad;
                m_lastTranslucentMenuActive = translucentMenuActive;
                LOG_INFO("[MENU-QUAD] cinema=%d curvedLiveMenu=%d (force=%d f8Mode=%d cursor=%d theater=%d stereo=%d latchedLost=%d uiMenu=%d alpha=%u/%u sol=%u)",
                         wantMenuQuad ? 1 : 0, translucentMenuActive ? 1 : 0,
                         c.forceCinemaMode ? 1 : 0, m_menuOverrideMode,
                         gameCursorVisible ? 1 : 0, sceneIsTheater ? 1 : 0, canRun3dStereo ? 1 : 0,
                         m_stereoLostLatched ? 1 : 0, m_uiFullscreenMenuLatched ? 1 : 0,
                         uiOpaqueSamples, uiTotalSamples, uiSolidSamples);
            }

            const bool anyAnchoredMenu = (wantMenuQuad || translucentMenuActive);
            if (anyAnchoredMenu) {
                if (!m_menuAnchorValid) {
                    m_menuAnchorYawRad = curHeadYaw;
                    m_menuAnchorPitchRad = curHeadPitch;
                    m_menuAnchorValid = true;
                }
                m_menuYawDelta = WrapAngleDeltaRad(curHeadYaw, m_menuAnchorYawRad);
                m_menuPitchDelta = (std::min)(1.2f, (std::max)(-1.2f, curHeadPitch - m_menuAnchorPitchRad));
            } else {
                m_menuAnchorValid = false;
                m_menuYawDelta = 0.0f;
                m_menuPitchDelta = 0.0f;
            }

            {
                static uint64_t s_hudMgrLogFrame = 0;
                if (s_hudMgrLogFrame == 0 ||
                    m_lastLoggedHudContext != m_lastHudOutput.context ||
                    m_lastLoggedHudMode != m_lastHudOutput.shader.hudPresentationMode ||
                    (s_hudMgrLogFrame % 60ULL) == 0ULL) {
                    m_lastLoggedHudContext = m_lastHudOutput.context;
                    m_lastLoggedHudMode = m_lastHudOutput.shader.hudPresentationMode;
                    const auto& subSt = m_lastHudOutput.GetCategory(HudElementCategory::DialogueSubtitles);
                    const auto& objSt = m_lastHudOutput.GetCategory(HudElementCategory::ObjectiveTutorial);
                    const auto& modSt = m_lastHudOutput.GetCategory(HudElementCategory::TutorialModal);
                    const auto& cmbSt = m_lastHudOutput.GetCategory(HudElementCategory::CombatHud);
                    const auto& vitSt = m_lastHudOutput.GetCategory(HudElementCategory::SurvivalVitals);
                    LOG_INFO("[HUD-MGR-DIAG] ctx=%s mode=%u clrUi=%d dupGuard=%d orig=%d wrist=%d centerClear=%d sub=(%s,%.2f) obj=(%s,%.2f) mod=(%s,%.2f) cmb=(%s,%.2f) vit=(%s,%.2f) cpuUs=%lld",
                             HudGameplayContextName(m_lastHudOutput.context),
                             m_lastHudOutput.shader.hudPresentationMode,
                             hudIn.originalHudClearedThisFrame ? 1 : 0,
                             m_lastHudOutput.suppressDuplicateOverlay ? 1 : 0,
                             m_lastHudOutput.originalHudPreserved ? 1 : 0,
                             m_lastHudOutput.wristTrackingVerified ? 1 : 0,
                             m_lastHudOutput.centerSightlineClear ? 1 : 0,
                             HudPresentationStateName(subSt.state), subSt.alpha,
                             HudPresentationStateName(objSt.state), objSt.alpha,
                             HudPresentationStateName(modSt.state), modSt.alpha,
                             HudPresentationStateName(cmbSt.state), cmbSt.alpha,
                             HudPresentationStateName(vitSt.state), vitSt.alpha,
                             hudCpuUs);
                }
                ++s_hudMgrLogFrame;
            }

            const bool floatingHudActive = floatingHudToggle && !c.fallbackToOriginalHud;
            const bool allowVrHudOverlay =
                !wantMenuQuad && !m_lastHudOutput.suppressDuplicateOverlay &&
                (translucentMenuActive || m_lastHudOutput.renderAdaptedShaderHud || m_lastHudOutput.allowOxrQuadFallback);
            ID3D12Resource* effectiveUiRes = nullptr;
            uint32_t effectiveUiW = 0;
            uint32_t effectiveUiH = 0;
            if (allowVrHudOverlay) {
                if (liveUiSource != nullptr) {
                    effectiveUiRes = liveUiSource;
                    effectiveUiW = liveUiW;
                    effectiveUiH = liveUiH;
                } else if (uiMaskHandle) {
                    effectiveUiRes = reinterpret_cast<ID3D12Resource*>(uiMaskHandle);
                    effectiveUiW = gameW;
                    effectiveUiH = gameH;
                }
            }

            // Acquire floating HUD quad image (native OpenXR layers[1]) OR activate seamless in-shader
            // multi-region curved VR HUD / temporary tutorial modal / curved translucent menu whenever required.
            const bool useShaderHudFallback =
                translucentMenuActive || m_lastHudOutput.renderAdaptedShaderHud || tutorialModalActive ||
                (oxrSubmitter && oxrSubmitter->IsQuadLayerFallbackActive());
            bool hudAcquired = false;
            bool hudCopied = false;
            bool shaderHudActive = false;
            const float effectiveUiAspect = (effectiveUiW > 0 && effectiveUiH > 0)
                ? (static_cast<float>(effectiveUiW) / static_cast<float>(effectiveUiH))
                : gameAspect;
            const float clampedUiAspect = (effectiveUiAspect >= 0.5f && effectiveUiAspect <= 4.0f) ? effectiveUiAspect : (16.0f / 9.0f);

            // Compute Stereoscopic 3D Blue Hand Laser Pointer (OpenXR Right-Hand Controller -> Cursor Fallback)
            HWND gameHwnd = Dx12LifecycleManager::Get().GetOutputWindow();
            POINT cursorPt{ -1, -1 };
            float cursorU = 0.5f;
            float cursorV = 0.5f;
            if (GetCursorPos(&cursorPt)) {
                if (cursorPt.x != m_lastCursorX || cursorPt.y != m_lastCursorY) {
                    m_lastCursorX = cursorPt.x;
                    m_lastCursorY = cursorPt.y;
                    m_cursorMoveFrames = 120u;
                } else if (m_cursorMoveFrames > 0u) {
                    --m_cursorMoveFrames;
                }
                if (gameHwnd && IsWindow(gameHwnd)) {
                    RECT rc{};
                    POINT clientPt = cursorPt;
                    if (GetClientRect(gameHwnd, &rc) && ScreenToClient(gameHwnd, &clientPt) &&
                        (rc.right - rc.left) > 16 && (rc.bottom - rc.top) > 16) {
                        cursorU = static_cast<float>(clientPt.x - rc.left) / static_cast<float>(rc.right - rc.left);
                        cursorV = static_cast<float>(clientPt.y - rc.top) / static_cast<float>(rc.bottom - rc.top);
                        cursorU = (std::min)(0.98f, (std::max)(0.02f, cursorU));
                        cursorV = (std::min)(0.98f, (std::max)(0.02f, cursorV));
                    }
                }
            }

            const bool softwareCursorOverlayActive = (m_cursorMoveFrames > 0u && uiOpaqueSamples >= 4u);
            const bool stereixMenuVisible = OverlayManager::GetInstance().IsOverlayVisible();
            static bool s_prevStereixMenuVisible = false;
            static float s_prevMenuHandDir[3] = { 0.0f, 0.0f, -1.0f };
            bool wantLaser = (m_laserMode == 2)
                ? false
                : ((m_laserMode == 1) || stereixMenuVisible || wantMenuQuad || translucentMenuActive ||
                   tutorialModalActive || (!layer2LiveGameplay && (gameCursorVisible || softwareCursorOverlayActive)));

            float laserOrig[3] = { 0.16f + (cursorU - 0.5f) * 0.14f, -0.24f + (0.5f - cursorV) * 0.08f, -0.35f };
            float laserHit[3] = { 0.0f, 0.0f, -1.75f };
            MenuHandBeams menuBeams{};
            bool pointerInBounds = false;
            if (wantLaser) {
                const float cinemaDist = (c.theaterDistance >= 1.2f && c.theaterDistance <= 5.0f) ? c.theaterDistance : 2.35f;
                const float rawHudDist = (c.hudDistance >= 0.8f && c.hudDistance <= 4.0f) ? c.hudDistance : (translucentMenuActive ? 1.75f : 1.55f);
                const float hudDist = translucentMenuActive
                    ? (std::min)(2.80f, (std::max)(1.35f, rawHudDist))
                    : (std::min)(4.0f, (std::max)(0.80f, rawHudDist));
                const float rawScale = (c.hudScale >= 0.4f && c.hudScale <= 2.0f) ? c.hudScale : 1.0f;
                const float hudScale = translucentMenuActive
                    ? (std::min)(1.35f, (std::max)(0.70f, rawScale))
                    : (std::min)(1.50f, (std::max)(0.50f, rawScale));
                const float avgFovSpanX = (std::min)(4.0f, (std::max)(0.8f,
                    0.5f * ((std::tan(leftFov.angleRight) - std::tan(leftFov.angleLeft)) +
                            (std::tan(rightFov.angleRight) - std::tan(rightFov.angleLeft)))));
                const float avgFovSpanY = (std::min)(4.0f, (std::max)(0.8f,
                    0.5f * ((std::tan(leftFov.angleUp) - std::tan(leftFov.angleDown)) +
                            (std::tan(rightFov.angleUp) - std::tan(rightFov.angleDown)))));
                const float panelDist = stereixMenuVisible ? 1.65f : (wantMenuQuad ? cinemaDist : hudDist);
                const float panelW = stereixMenuVisible
                    ? (panelDist * avgFovSpanX)
                    : (wantMenuQuad
                        ? (2.45f * (panelDist / 2.35f))
                        : (translucentMenuActive ? (2.85f * (panelDist / 1.75f) * hudScale) : (2.72f * (panelDist / 1.55f) * hudScale)));
                const float panelH = stereixMenuVisible
                    ? (panelDist * avgFovSpanY)
                    : (panelW / (wantMenuQuad ? ((gameAspect >= 0.5f && gameAspect <= 3.5f) ? gameAspect : (16.0f / 9.0f)) : clampedUiAspect));
                const float bowK = stereixMenuVisible
                    ? 0.0f
                    : (wantMenuQuad
                        ? 0.06f
                        : (translucentMenuActive ? (0.16f * 0.28f) : (c.curvedHud ? (0.16f * (std::min)(0.42f, (std::max)(0.0f, c.hudCurvature))) : 0.0f)));
                const float panelYaw = stereixMenuVisible ? 0.0f : (anyAnchoredMenu ? m_menuYawDelta : 0.0f);
                const float panelPitch = stereixMenuVisible ? 0.0f : (anyAnchoredMenu ? m_menuPitchDelta : 0.0f);

                auto intersectRayOnPanel = [&](const float origHead[3], const float dirHeadIn[3],
                                               float outHit[3], float& outHitU, float& outHitV, float outDirLoc[3]) {
                    float origLoc[3]{};
                    RotateHeadToPanelLocal(origHead, panelYaw, panelPitch, origLoc);
                    RotateHeadToPanelLocal(dirHeadIn, panelYaw, panelPitch, outDirLoc);

                    const float dz = (outDirLoc[2] < -0.05f) ? outDirLoc[2] : -0.05f;
                    float zTarget = -panelDist;
                    float xEst = origLoc[0] + outDirLoc[0] * ((zTarget - origLoc[2]) / dz);
                    float yEst = origLoc[1] + outDirLoc[1] * ((zTarget - origLoc[2]) / dz);
                    for (int iter = 0; iter < 3; ++iter) {
                        const float slopeX = xEst / panelDist;
                        zTarget = -panelDist * (1.0f - bowK * (std::min)(1.0f, slopeX * slopeX));
                        const float tHit = (std::min)(4.5f, (std::max)(0.25f, (zTarget - origLoc[2]) / dz));
                        xEst = origLoc[0] + outDirLoc[0] * tHit;
                        yEst = origLoc[1] + outDirLoc[1] * tHit;
                    }
                    RotatePanelToHeadSpace(xEst, yEst, zTarget, panelYaw, panelPitch, outHit);
                    outHitU = 0.5f + xEst / panelW;
                    outHitV = 0.5f - yEst / panelH;
                };

                const bool calHeadValid = (posePkt.calibratedHeadPose.validFlags & 3u) == 3u;
                const XrPosef calHeadPose = calHeadValid
                    ? XrPosef{
                        { posePkt.calibratedHeadPose.qx, posePkt.calibratedHeadPose.qy,
                          posePkt.calibratedHeadPose.qz, posePkt.calibratedHeadPose.qw },
                        { posePkt.calibratedHeadPose.px, posePkt.calibratedHeadPose.py,
                          posePkt.calibratedHeadPose.pz }
                    }
                    : headMid;
                const float invHeadQ[4] = {
                    -calHeadPose.orientation.x, -calHeadPose.orientation.y,
                    -calHeadPose.orientation.z,  calHeadPose.orientation.w
                };

                auto computeHandBeam = [&](const VrHandPoseState& hand,
                                           const float tipLocal[3],
                                           float lastOrig[3],
                                           float lastDir[3],
                                           bool& hasLast,
                                           uint32_t& untrackedFrames,
                                           MenuHandBeamDesc& outBeam,
                                           float outDirLoc[3],
                                           float& outU,
                                           float& outV,
                                           bool& outInBounds) -> bool {
                    StereixPose6DOF hp{};
                    bool hasPose = false;
                    if (hand.isTracked) {
                        if ((hand.aimPose.validFlags & 3u) == 3u) {
                            hp = hand.aimPose;
                            hasPose = true;
                        } else if ((hand.gripPose.validFlags & 3u) == 3u) {
                            hp = hand.gripPose;
                            hasPose = true;
                        }
                    }

                    if (hasPose) {
                        const float handQ[4] = { hp.qx, hp.qy, hp.qz, hp.qw };
                        float tipWorldOffset[3]{};
                        RotateVecByQuat(handQ, tipLocal, tipWorldOffset);
                        const float relPosWorld[3] = {
                            (hp.px + tipWorldOffset[0]) - calHeadPose.position.x,
                            (hp.py + tipWorldOffset[1]) - calHeadPose.position.y,
                            (hp.pz + tipWorldOffset[2]) - calHeadPose.position.z
                        };
                        RotateVecByQuat(invHeadQ, relPosWorld, outBeam.origin);

                        const float fwdLocal[3] = { 0.0f, 0.0f, -1.0f };
                        float handFwdWorld[3]{}, dirHead[3]{};
                        RotateVecByQuat(handQ, fwdLocal, handFwdWorld);
                        RotateVecByQuat(invHeadQ, handFwdWorld, dirHead);

                        for (int k = 0; k < 3; ++k) {
                            lastOrig[k] = outBeam.origin[k];
                            lastDir[k] = dirHead[k];
                        }
                        hasLast = true;
                        untrackedFrames = 0;

                        intersectRayOnPanel(outBeam.origin, dirHead, outBeam.hit, outU, outV, outDirLoc);
                        outInBounds = (outU >= 0.0f && outU <= 1.0f && outV >= 0.0f && outV <= 1.0f);
                        outBeam.active = true;
                        return true;
                    }

                    if (!softwareCursorOverlayActive && !gameCursorVisible && hasLast && untrackedFrames < 15u) {
                        ++untrackedFrames;
                        for (int k = 0; k < 3; ++k) {
                            outBeam.origin[k] = lastOrig[k];
                        }
                        intersectRayOnPanel(outBeam.origin, lastDir, outBeam.hit, outU, outV, outDirLoc);
                        outInBounds = (outU >= 0.0f && outU <= 1.0f && outV >= 0.0f && outV <= 1.0f);
                        outBeam.active = true;
                        return true;
                    }

                    outBeam.active = false;
                    outInBounds = false;
                    return false;
                };

                float leftDirLoc[3]{}, rightDirLoc[3]{};
                float leftHitU = 0.5f, leftHitV = 0.5f, rightHitU = 0.5f, rightHitV = 0.5f;
                bool leftInBounds = false, rightInBounds = false;
                const bool leftActive = computeHandBeam(
                    posePkt.hands[0], DX12FppViewmodelRenderer::kLeftIndexTipLocal,
                    m_lastTrackedLeftLaserOrig, m_lastTrackedLeftLaserDir,
                    m_hasLastTrackedLeftLaser, m_leftHandUntrackedFrames,
                    menuBeams.left, leftDirLoc, leftHitU, leftHitV, leftInBounds);
                const bool rightActive = computeHandBeam(
                    posePkt.hands[1], DX12FppViewmodelRenderer::kRightIndexTipLocal,
                    m_lastTrackedLaserOrig, m_lastTrackedLaserDir,
                    m_hasLastTrackedLaser, m_handUntrackedFrames,
                    menuBeams.right, rightDirLoc, rightHitU, rightHitV, rightInBounds);

                if (leftActive || rightActive) {
                    const bool useRightAsPointer = rightActive && (rightInBounds || !leftActive || !leftInBounds);
                    menuBeams.right.isPrimaryPointer = rightActive && useRightAsPointer;
                    menuBeams.left.isPrimaryPointer  = leftActive && !useRightAsPointer;
                    const float ptrU = useRightAsPointer ? rightHitU : leftHitU;
                    const float ptrV = useRightAsPointer ? rightHitV : leftHitV;
                    const float* ptrDirLoc = useRightAsPointer ? rightDirLoc : leftDirLoc;
                    const MenuHandBeamDesc& ptrBeam = useRightAsPointer ? menuBeams.right : menuBeams.left;
                    for (int k = 0; k < 3; ++k) {
                        laserOrig[k] = ptrBeam.origin[k];
                        laserHit[k] = ptrBeam.hit[k];
                    }
                    pointerInBounds = (ptrU >= 0.0f && ptrU <= 1.0f && ptrV >= 0.0f && ptrV <= 1.0f);
                    if (stereixMenuVisible) {
                        const float dirDelta =
                            std::fabs(ptrDirLoc[0] - s_prevMenuHandDir[0]) +
                            std::fabs(ptrDirLoc[1] - s_prevMenuHandDir[1]) +
                            std::fabs(ptrDirLoc[2] - s_prevMenuHandDir[2]);
                        const bool aimMoved = s_prevStereixMenuVisible && (dirDelta > 0.0025f);
                        s_prevMenuHandDir[0] = ptrDirLoc[0];
                        s_prevMenuHandDir[1] = ptrDirLoc[1];
                        s_prevMenuHandDir[2] = ptrDirLoc[2];
                        OverlayManager::GetInstance().SetExternalPointerPosition(pointerInBounds, aimMoved, ptrU, ptrV);
                    } else if ((anyAnchoredMenu || (!layer2LiveGameplay && gameCursorVisible)) && pointerInBounds && gameHwnd && IsWindow(gameHwnd)) {
                        RECT rc{};
                        if (GetClientRect(gameHwnd, &rc) && (rc.right - rc.left) > 16 && (rc.bottom - rc.top) > 16) {
                            POINT targetPt{
                                rc.left + static_cast<LONG>(ptrU * static_cast<float>(rc.right - rc.left)),
                                rc.top + static_cast<LONG>(ptrV * static_cast<float>(rc.bottom - rc.top))
                            };
                            if (ClientToScreen(gameHwnd, &targetPt)) {
                                SetCursorPos(targetPt.x, targetPt.y);
                            }
                        }
                    }
                } else if (!softwareCursorOverlayActive && !gameCursorVisible) {
                    wantLaser = false;
                    if (stereixMenuVisible) {
                        OverlayManager::GetInstance().SetExternalPointerPosition(false, false, 0.5f, 0.5f);
                    }
                } else {
                    if (stereixMenuVisible) {
                        OverlayManager::GetInstance().SetExternalPointerPosition(false, false, 0.5f, 0.5f);
                    }
                    // Desktop / active mouse cursor: project live cursor onto curved floating Menu/HUD panel
                    const float px = (cursorU - 0.5f) * panelW;
                    const float py = (0.5f - cursorV) * panelH;
                    const float slopeX = px / panelDist;
                    const float pz = -panelDist * (1.0f - bowK * (std::min)(1.0f, slopeX * slopeX));
                    RotatePanelToHeadSpace(px, py, pz, panelYaw, panelPitch, laserHit);
                    pointerInBounds = (cursorU >= 0.0f && cursorU <= 1.0f && cursorV >= 0.0f && cursorV <= 1.0f);
                }
            } else if (stereixMenuVisible) {
                OverlayManager::GetInstance().SetExternalPointerPosition(false, false, 0.5f, 0.5f);
            }
            s_prevStereixMenuVisible = stereixMenuVisible;
            if (auto* mutOrch = SubsystemContext::Get().GetVrOrchestrator()) {
                mutOrch->GetPoseRig().SetMenuPointerState(stereixMenuVisible || anyAnchoredMenu || gameCursorVisible, pointerInBounds || stereixMenuVisible);
            }

            DXGI_FORMAT hudDestFmt = DXGI_FORMAT_UNKNOWN;
            {
                std::lock_guard<std::mutex> hudLock(m_mutex);
                m_oxrHudDest = nullptr;
                m_shaderHudActive = false;
                m_shaderHudRes = nullptr;
                m_shaderHudAspect = clampedUiAspect;
                m_uiPanelCurvedMenu = translucentMenuActive;
                m_activeHudShaderParams = m_lastHudOutput.shader;
                const bool vrDualBeamsActive = menuBeams.left.active || menuBeams.right.active;
                m_laserActive = wantLaser && !vrDualBeamsActive;
                m_menuHandBeams = menuBeams;
                for (int k = 0; k < 3; ++k) {
                    m_laserOrigin[k] = laserOrig[k];
                    m_laserHit[k] = laserHit[k];
                }
                m_menuModeWeight = wantMenuQuad ? 1.0f : 0.0f;
                m_menuWeightPrepared = true;
            }
            if (effectiveUiRes) {
                D3D12_RESOURCE_STATES uiBarrierState = D3D12_RESOURCE_STATE_COMMON;
                const bool uiStateOk = DX12UiSurfaceBridge::IsOwnedUiSnapshotResource(effectiveUiRes) ||
                                       DX12BarrierBridge::TryGetTrackedResourceState(effectiveUiRes, 0, uiBarrierState);
                if (uiStateOk) {
                    if (useShaderHudFallback) {
                        if (InspectUiResourceSrvReadable(effectiveUiRes)) {
                            std::lock_guard<std::mutex> hudLock(m_mutex);
                            m_shaderHudActive = true;
                            m_shaderHudRes = effectiveUiRes;
                            shaderHudActive = true;
                        }
                    } else if (oxrSwapchain && oxrSwapchain->GetHudSwapchain() != XR_NULL_HANDLE) {
                        uint32_t hudImageIndex = 0;
                        if (oxrSwapchain->AcquireHudImage(hudImageIndex)) {
                            hudAcquired = true;
                            if (oxrSwapchain->WaitHudImage()) {
                                ID3D12Resource* hudDest = oxrSwapchain->GetHudSwapchainImageDX12(hudImageIndex);
                                D3D12_RESOURCE_DESC hudDesc{};
                                if (hudDest && dx12_seh::SafeGetResourceDesc(hudDest, hudDesc)) {
                                    hudDestFmt = hudDesc.Format;
                                    if (AreDx12ResourcesCopyCompatible(hudDest, effectiveUiRes)) {
                                        std::lock_guard<std::mutex> hudLock(m_mutex);
                                        m_oxrHudDest = hudDest;
                                        hudCopied = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Configure next frame's mid-frame UI snapshot & composite suppression:
            // When in live 3D Gameplay / Curved Hologram Menu (NOT Mode 2 dark-void cinema), snapshot the
            // game's verified UI RT at RT->SRV and clear it to (0,0,0,0) before the game composites it onto
            // the 3D backbuffer — producing a 100% HUD-free, full-resolution 3D scene with ZERO duplicate UI!
            const bool wantMidFrameUiClear =
                !wantMenuQuad && (m_lastHudOutput.requestMidFrameUiClear || translucentMenuActive) &&
                m_usePreUiScene && c.hideOriginalHud && !c.fallbackToOriginalHud &&
                foundUiSurface && bestUiSurface.resource != nullptr;
            DX12UiSurfaceBridge::ConfigureMidFrameUiCapture(
                m_device.Get(),
                foundUiSurface ? bestUiSurface.resource : nullptr,
                foundUiSurface ? bestUiSurface.format : DXGI_FORMAT_UNKNOWN,
                foundUiSurface && bestUiSurface.resource != nullptr,
                wantMidFrameUiClear);

            // Clean 3D scene source selection:
            //   1. Preferred: full-resolution swapchain backbuffer when mid-frame UI composite suppression cleared f29.
            //   2. Fallback: companion pre-UI SDR RT only if mid-frame suppression did not execute on this frame.
            CameraSnapshot effectiveCam = camSnapshot;
            bool usingPreUiScene = false;
            if (uiSnap.clearedGameUiThisFrame && !wantMenuQuad && (hudCopied || shaderHudActive)) {
                usingPreUiScene = true; // Full-res swapchain backbuffer is already 100% HUD-free!
            } else if (!wantMenuQuad && (hudCopied || shaderHudActive) && m_usePreUiScene && c.hideOriginalHud &&
                       !hasFreshUiSnapshot && bestUiSurface.preUiSceneResource != nullptr) {
                D3D12_RESOURCE_STATES preUiState = D3D12_RESOURCE_STATE_COMMON;
                if (DX12BarrierBridge::TryGetTrackedResourceState(bestUiSurface.preUiSceneResource, 0, preUiState)) {
                    effectiveCam.resourceIdentity.nativeHandle = bestUiSurface.preUiSceneResource;
                    effectiveCam.resourceIdentity.width = bestUiSurface.preUiSceneWidth;
                    effectiveCam.resourceIdentity.height = bestUiSurface.preUiSceneHeight;
                    effectiveCam.resourceIdentity.format = static_cast<int64_t>(bestUiSurface.preUiSceneFormat);
                    usingPreUiScene = true;
                }
            }
            if (usingPreUiScene != m_lastPreUiActive) {
                m_lastPreUiActive = usingPreUiScene;
                LOG_INFO("[PRE-UI-RT] active=%d method=%s scene=%ux%u/f%d",
                         usingPreUiScene ? 1 : 0,
                         uiSnap.clearedGameUiThisFrame ? "midFrameUiClear(fullRes)" : "preUiRtFallback",
                         uiSnap.clearedGameUiThisFrame ? gameW : bestUiSurface.preUiSceneWidth,
                         uiSnap.clearedGameUiThisFrame ? gameH : bestUiSurface.preUiSceneHeight,
                         uiSnap.clearedGameUiThisFrame ? 0 : static_cast<int>(bestUiSurface.preUiSceneFormat));
            }

            {
                static uint64_t s_uiDiagFrame = 0;
                if (s_uiDiagFrame == 0 || foundUiSurface != m_lastUiSurfaceFound || (s_uiDiagFrame % 60ULL) == 0ULL) {
                    m_lastUiSurfaceFound = foundUiSurface;
                    const char* hudModeStr = shaderHudActive ? "shader3d" : (hudCopied ? "oxrQuad" : "off");
                    LOG_INFO("[UI-RT-DIAG] found=%d hudMode=%s preUi=%d snap=%d clrUi=%d hits=%u/%u uiAlpha=%u/%u(sol=%u,menu=%d) ui=%ux%u/f%d hudDstFmt=%d reg=%llu tracked=%zu aClr=%llu dBnd=%llu frameCands=%zu top=[%s]",
                             foundUiSurface ? 1 : 0,
                             hudModeStr,
                             usingPreUiScene ? 1 : 0,
                             hasFreshUiSnapshot ? 1 : 0,
                             uiSnap.clearedGameUiThisFrame ? 1 : 0,
                             uiSnap.rtToSrvHitsThisFrame,
                             uiSnap.rtToSrvTargetCount,
                             uiOpaqueSamples, uiTotalSamples, uiSolidSamples,
                             m_uiFullscreenMenuLatched ? 1 : 0,
                             bestUiSurface.width, bestUiSurface.height, static_cast<int>(bestUiSurface.format),
                             static_cast<int>(hudDestFmt),
                             static_cast<unsigned long long>(uiStats.rtvRegisterCalls),
                             uiStats.rtvTrackedCount,
                             static_cast<unsigned long long>(uiStats.transparentClearsTotal),
                             static_cast<unsigned long long>(uiStats.depthlessBindsTotal),
                             uiStats.activeFrameCandidates,
                             uiStats.topCandidatesSummary.c_str());
                }
                ++s_uiDiagFrame;
            }

            // Always pass liveUiSource (fresh snapshot or verified UI RT) so the 16-point alpha probe stays live
            // even while wantMenuQuad==true (allowing instant auto-return to 3D when exiting Title/Pause menus!)
            void* uiPassHandle = (hudCopied || shaderHudActive)
                ? static_cast<void*>(effectiveUiRes)
                : static_cast<void*>(liveUiSource);
            RenderStereo(currentSnapshot, effectiveCam, depthSnapshot, params, shouldAttemptStereo, uiPassHandle);
            bool stereoOk = (m_state == StereoRendererState::READY);

            {
                std::lock_guard<std::mutex> hudLock(m_mutex);
                m_oxrHudDest = nullptr;
                m_shaderHudActive = false;
                m_shaderHudRes = nullptr;
                m_uiPanelCurvedMenu = false;
                m_laserActive = false;
                m_menuHandBeams = {};
                m_menuWeightPrepared = false;
            }
            if (hudAcquired && oxrSwapchain) {
                oxrSwapchain->ReleaseHudImage();
            }

            if (stereoOk && hudCopied && !shaderHudActive && !wantMenuQuad && oxrSwapchain && m_lastHudOutput.allowOxrQuadFallback) {
                // Match imageRect.extent exactly to the copied region (e.g. 1280x720 UI RT inside HUD swapchain)
                const uint32_t maxHudW = oxrSwapchain->GetHudWidth() > 0 ? oxrSwapchain->GetHudWidth() : gameW;
                const uint32_t maxHudH = oxrSwapchain->GetHudHeight() > 0 ? oxrSwapchain->GetHudHeight() : gameH;
                const uint32_t hudW = (effectiveUiW > 0) ? (std::min)(effectiveUiW, maxHudW) : maxHudW;
                const uint32_t hudH = (effectiveUiH > 0) ? (std::min)(effectiveUiH, maxHudH) : maxHudH;
                const float uiAspect = (hudH > 0) ? (static_cast<float>(hudW) / static_cast<float>(hudH)) : gameAspect;

                HudLayerSettings oxrSettings{};
                oxrSettings.showVrHud = floatingHudToggle;
                oxrSettings.hideOriginalHud = c.hideOriginalHud;
                oxrSettings.distanceMeters = c.hudDistance;
                oxrSettings.scale = c.hudScale;
                oxrSettings.verticalOffsetMeters = c.hudVerticalOffset;
                oxrSettings.opacity = c.hudOpacity;
                oxrSettings.curvature = c.curvedHud ? c.hudCurvature : 0.0f;
                oxrSettings.yawDeadzoneDeg = c.hudYawDeadzoneDeg * 0.5f;

                StereixPose6DOF head6Dof{
                    headMid.orientation.x, headMid.orientation.y, headMid.orientation.z, headMid.orientation.w,
                    headMid.position.x, headMid.position.y, headMid.position.z, 3u
                };
                const HudLayerOutput oxrHudOut = m_oxrFallbackHudController.Update(
                    head6Dof, oxrSettings, wantMenuQuad, uiSnap.clearedGameUiThisFrame, uiAspect, dtHudSec, !m_hudAnchorYawValid);
                const float prevYaw = m_lastHudAnchorYawRad;
                m_lastHudAnchorYawRad = m_oxrFallbackHudController.GetAnchoredYawRad();
                const bool recenterHud = !m_hudAnchorYawValid || oxrHudOut.isCatchingUp ||
                    (std::fabs(WrapAngleDeltaRad(m_lastHudAnchorYawRad, prevYaw)) > 0.0005f);
                m_hudAnchorYawValid = true;
                oxrSubmitter->SetHudQuadAnchored(
                    oxrSwapchain->GetHudSwapchain(), hudW, hudH, headMid, recenterHud,
                    oxrSettings.distanceMeters, oxrHudOut.quadWidthMeters, oxrHudOut.quadHeightMeters);
            } else {
                oxrSubmitter->ClearHudQuad();
                if (wantMenuQuad || shaderHudActive) {
                    m_hudAnchorYawValid = false;
                    m_oxrFallbackHudController.Reset();
                }
            }

            uint32_t submitW = (oxrSwapchain && oxrSwapchain->GetWidth() > 0) ? oxrSwapchain->GetWidth() : gameW;
            uint32_t submitH = (oxrSwapchain && oxrSwapchain->GetHeight() > 0) ? oxrSwapchain->GetHeight() : gameH;

            // GTAVXR-style 16:9 World-Anchored Menu Quad (2.8m x 1.575m @ 2.0m straight ahead of head)
            const float cinemaDist = (c.theaterDistance >= 1.2f && c.theaterDistance <= 5.0f) ? c.theaterDistance : 2.35f;
            oxrSubmitter->SetCinemaQuad(wantMenuQuad, cinemaDist, static_cast<float>(gameW), static_cast<float>(gameH));

            bool pairedPose = false;
            uint64_t poseAge = 0;
            if (!wantMenuQuad && vrOrch && vrOrch->IsExternalPluginConnected()) {
                const uint64_t renderedPoseId = vrOrch->GetLatestRenderedPoseId();
                if (renderedPoseId != 0) {
                    StereixPose6DOF ledgerEyes[2]{};
                    if (vrOrch->GetPoseRig().LookupLedgerPose(renderedPoseId, 4u, ledgerEyes, &poseAge)) {
                        auto toXrPose = [](const StereixPose6DOF& p) -> XrPosef {
                            return XrPosef{{p.qx, p.qy, p.qz, p.qw}, {p.px, p.py, p.pz}};
                        };
                        oxrSubmitter->SetSubmitPoseOverride(true, toXrPose(ledgerEyes[0]), toXrPose(ledgerEyes[1]));
                        pairedPose = true;
                    }
                }
            }
            if (!pairedPose) {
                oxrSubmitter->SetSubmitPoseOverride(false, leftPose, rightPose);
            }
            m_lastPoseLedgerPaired = pairedPose;
            m_lastPoseAgeFrames = poseAge;
            m_lastStereoExecuted = (stereoOk && !wantMenuQuad && (canRun3dStereo || m_lastDepthVerifiedForStereo || m_lastOsrExecuted));

            oxrSubmitter->ReleaseAndEndDX12(
                xrRuntime->GetSession(), activeRefSpace,
                oxrSwapchain, submitW, submitH, submitW, submitH);
            oxrGuard.Commit();

            stateMonitor.UpdateStereoHealth(stereoOk || (currentSnapshot.backBuffer != nullptr));
            stateMonitor.UpdateOpenXrHealth(true);
        } else {
            DX12UiSurfaceBridge::ResetPerFrameCounters();
            stateMonitor.UpdateOpenXrHealth(false);
        }
    }
}

BackendTelemetry DX12GraphicsBackend::GetBackendTelemetry() const {
    BackendTelemetry t{};
    if (m_dx12GpuProfiler) {
        t.gpuStereoPassMs = m_dx12GpuProfiler->GetLastPassMs();
    }
    if (m_dredDiagnostics) {
        Dx12VramTelemetry v = m_dredDiagnostics->QueryVramTelemetry();
        if (v.valid) {
            t.dedicatedVramUsageBytes = v.dedicatedUsageBytes;
            t.dedicatedVramBudgetBytes = v.dedicatedBudgetBytes;
            t.sharedVramUsageBytes = v.sharedUsageBytes;
        }
    }
    if (m_osrReconstructor) {
        t.osrReady = m_osrReconstructor->IsReady();
    }
    t.osrExecuted = m_lastOsrExecuted;
    t.depthVerifiedForStereo = m_lastDepthVerifiedForStereo;
    t.poseAgeFrames = m_lastPoseAgeFrames;
    t.poseLedgerPaired = m_lastPoseLedgerPaired;
    t.stereoExecuted = m_lastStereoExecuted;
    if (m_upscalerObserver) {
        t.dlssFrameGenDetected = m_upscalerObserver->GetLastReport().streamlineDlssGLoaded;
    }
    DX12BarrierBridge::FrameDrawTelemetry drawTel = DX12BarrierBridge::ConsumeFrameDrawTelemetry();
    t.frameDrawIndexedCount = drawTel.drawIndexedCount;
    t.frameDepthClearCount = drawTel.depthClearCount;
    return t;
}

} // namespace vrinject
