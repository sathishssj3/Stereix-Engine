#include "vr/vr_session_orchestrator.h"
#include "core/logger.h"
#include "core/subsystem_context.h"
#include "core/engine_scanners/universal_scanner.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>

namespace vrinject {

namespace {
std::string ToLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}
} // namespace

VrSessionOrchestrator::~VrSessionOrchestrator() {
    UnregisterAdapter();
}

bool VrSessionOrchestrator::RegisterAdapter(const IStereixEngineAdapter* adapter) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!adapter ||
        adapter->structSize != sizeof(IStereixEngineAdapter) ||
        adapter->abiVersion != STEREIX_ADAPTER_ABI_VERSION ||
        !adapter->ProbeCapabilities || !adapter->OnFrameUpdate || !adapter->RestoreOriginalState) {
        LOG_WARN("VrSessionOrchestrator: Rejected invalid or ABI-mismatched engine adapter.");
        return false;
    }

    StereixAdapterDescriptor desc{};
    desc.structSize = sizeof(StereixAdapterDescriptor);
    desc.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    if (!adapter->ProbeCapabilities(adapter->userContext, &desc)) {
        LOG_INFO("VrSessionOrchestrator: Adapter capability probe reported unavailable — staying on Layer 1 Universal Core.");
        return false;
    }

    m_adapter = *adapter;
    m_adapterDesc = desc;
    m_activeAdapterCaps = desc.supportedCapabilities;
    m_hasAdapter = true;
    LOG_INFO("VrSessionOrchestrator: Registered Layer 2 adapter '%s' (engine=%s, caps=0x%08X).",
             m_adapterDesc.adapterName, m_adapterDesc.engineFamily, m_activeAdapterCaps);
    return true;
}

void VrSessionOrchestrator::UnregisterAdapter() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_hasAdapter) return;
    if (m_adapter.RestoreOriginalState) {
        m_adapter.RestoreOriginalState(m_adapter.userContext);
    }
    if (m_adapter.Shutdown) {
        m_adapter.Shutdown(m_adapter.userContext);
    }
    m_adapter = {};
    m_adapterDesc = {};
    m_activeAdapterCaps = STEREIX_CAP_NONE;
    m_hasAdapter = false;
}

StereixStereoTier VrSessionOrchestrator::ResolveStereoTier(
    const std::string& preference,
    uint32_t adapterCaps,
    bool depthAvailableAndSafe,
    bool osrReady,
    bool theaterActive,
    uint64_t dedicatedVramBudgetBytes,
    bool prefer72HzStabilityOnLowVram) {
    if (theaterActive) {
        return STEREIX_STEREO_TIER_5_MONO_THEATER;
    }

    const std::string pref = ToLowerCopy(preference);
    const bool hasNativeDual = (adapterCaps & STEREIX_CAP_DUAL_EYE_NATIVE) != 0;
    const bool hasAer        = (adapterCaps & STEREIX_CAP_AER_EYE_ALTERNATE) != 0;
    const bool lowVramGpu    = (dedicatedVramBudgetBytes > 0 &&
                                dedicatedVramBudgetBytes <= (7ULL * 1024ULL * 1024ULL * 1024ULL));

    if (pref == "mono" || pref == "theater" || pref == "monotheater") {
        return STEREIX_STEREO_TIER_5_MONO_THEATER;
    }
    if (pref == "depth_reproj" || pref == "depthreproj" || pref == "universal_depth") {
        return depthAvailableAndSafe ? STEREIX_STEREO_TIER_4_DEPTH_REPROJ : STEREIX_STEREO_TIER_5_MONO_THEATER;
    }
    if (pref == "osr") {
        if (osrReady && depthAvailableAndSafe) return STEREIX_STEREO_TIER_3_OSR;
        return depthAvailableAndSafe ? STEREIX_STEREO_TIER_4_DEPTH_REPROJ : STEREIX_STEREO_TIER_5_MONO_THEATER;
    }
    if (pref == "aer") {
        if (hasAer) return STEREIX_STEREO_TIER_2_AER;
        if (osrReady && depthAvailableAndSafe) return STEREIX_STEREO_TIER_3_OSR;
        return depthAvailableAndSafe ? STEREIX_STEREO_TIER_4_DEPTH_REPROJ : STEREIX_STEREO_TIER_5_MONO_THEATER;
    }
    if (pref == "native_dual" || pref == "nativedualeye") {
        if (hasNativeDual) return STEREIX_STEREO_TIER_1_NATIVE_DUAL;
        // Explicit preference falls cleanly down the locked hierarchy if unavailable
    }

    // Default / "auto_best":
    // Locked PO decision: on <= 6 GB VRAM GPUs (e.g. RTX 3050 6 GB), stable 72 Hz priority
    // prefers verified AER / OSR over forcing heavy Native Dual-Eye unless explicitly selected.
    if (hasNativeDual && !(lowVramGpu && prefer72HzStabilityOnLowVram)) {
        return STEREIX_STEREO_TIER_1_NATIVE_DUAL;
    }
    if (hasAer) {
        return STEREIX_STEREO_TIER_2_AER;
    }
    if (osrReady && depthAvailableAndSafe) {
        return STEREIX_STEREO_TIER_3_OSR;
    }
    if (depthAvailableAndSafe) {
        return STEREIX_STEREO_TIER_4_DEPTH_REPROJ;
    }
    return STEREIX_STEREO_TIER_5_MONO_THEATER;
}

const char* VrSessionOrchestrator::StereoTierName(StereixStereoTier tier) {
    switch (tier) {
        case STEREIX_STEREO_TIER_1_NATIVE_DUAL:  return "Tier 1: Native Simultaneous Dual-Eye";
        case STEREIX_STEREO_TIER_2_AER:          return "Tier 2: Alternate-Eye Stereo (AER)";
        case STEREIX_STEREO_TIER_3_OSR:          return "Tier 3: Reconstructed Stereo (OSR)";
        case STEREIX_STEREO_TIER_4_DEPTH_REPROJ: return "Tier 4: Depth Reprojection (Fallback)";
        case STEREIX_STEREO_TIER_5_MONO_THEATER:
        default:                                 return "Tier 5: Monoscopic / 2D Theater";
    }
}

const char* VrSessionOrchestrator::CameraModeName(StereixCameraControlMode mode) {
    switch (mode) {
        case STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP: return "Native 6DOF First-Person";
        case STEREIX_CAMERA_MODE_NATIVE_6DOF_TPP: return "Native 6DOF Third-Person";
        case STEREIX_CAMERA_MODE_THEATER_2D:      return "2D Virtual Theater";
        case STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY:
        default:                                  return "HMD 6DOF / Game Camera 3DOF Fallback";
    }
}

void VrSessionOrchestrator::UpdateRuntimeInfo(
    const std::string& runtimeName,
    const std::string& systemName,
    uint32_t recWidth,
    uint32_t recHeight,
    float refreshHz) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!runtimeName.empty()) m_telemetry.activeOpenXrRuntime = runtimeName;
    if (!systemName.empty())  m_telemetry.activeSystemName = systemName;
    if (recWidth > 0)         m_telemetry.recommendedEyeWidth = recWidth;
    if (recHeight > 0)        m_telemetry.recommendedEyeHeight = recHeight;
    if (refreshHz > 0.0f)     m_telemetry.activeRefreshHz = refreshHz;
}

void VrSessionOrchestrator::UpdateInteractionProfile(const std::string& profilePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!profilePath.empty()) {
        m_telemetry.activeInteractionProfile = profilePath;
    }
}

void VrSessionOrchestrator::UpdatePerformanceTelemetry(
    float cpuFrameMs,
    float gpuStereoPassMs,
    uint64_t vramUsageBytes,
    uint64_t vramBudgetBytes,
    uint64_t sharedVramBytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_telemetry.cpuFrameMs = cpuFrameMs;
    m_telemetry.gpuStereoPassMs = gpuStereoPassMs;
    m_telemetry.dedicatedVramUsageBytes = vramUsageBytes;
    m_telemetry.dedicatedVramBudgetBytes = vramBudgetBytes;
    m_telemetry.sharedVramUsageBytes = sharedVramBytes;
}

void VrSessionOrchestrator::SetDlssFrameGenWarning(bool detected) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_telemetry.dlssFrameGenWarning = detected;
}

void VrSessionOrchestrator::UpdateFrame(
    uint64_t frameIndex,
    const SceneClassifierInputs& sceneInputs,
    const HudLayerSettings& hudSettings,
    const std::string& stereoModePreference,
    bool depthAvailableAndSafe,
    bool osrReady,
    float viewportAspect,
    float theaterDistance,
    bool forceRecenter,
    SceneClassifierOutput& outScene,
    CinemaAnchorPose& outCinemaAnchor,
    HudLayerOutput& outHud,
    StereixStereoTier& outStereoTier) {
    const VrFramePosePacket pose = m_poseRig.ReadLatest();

    // Runtime [F5] First-Person VR Camera cycle (OFF -> Close -> Eye-Level FPP -> Wide FPP)
    const bool f5Down = (GetAsyncKeyState(VK_F5) & 0x8000) != 0;
    if (f5Down && !m_f5WasDown) {
        CycleFirstPersonCamera();
    }
    m_f5WasDown = f5Down;

    // Runtime [F4] Stereoscopic First-Person Katana & Hands Viewmodel toggle
    const bool f4Down = (GetAsyncKeyState(VK_F4) & 0x8000) != 0;
    if (f4Down && !m_f4WasDown) {
        ToggleFppViewmodel();
    }
    m_f4WasDown = f4Down;

    // Periodically probe optional Layer 2 external shared-memory skeletal adapter if no native adapter is loaded
    if ((frameIndex % 30ULL) == 0ULL && !m_externalBridge.IsPluginConnected()) {
        if (m_externalBridge.TryProbeExternalPlugin()) {
            UnregisterAdapter();
            IStereixEngineAdapter bridgeAbi = m_externalBridge.MakeCAbiAdapter();
            RegisterAdapter(&bridgeAbi);
        }
    }

    SceneClassifierInputs mergedScene = sceneInputs;
    if (m_theaterOverride != TheaterOverrideMode::AUTO) {
        mergedScene.manualOverride = m_theaterOverride;
    }

    bool hudIsolationVerified = false;
    bool originalHudHidden = false;
    bool inGame6DofApplied = false;
    StereixCameraControlMode camMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
    uint32_t liveCaps = STEREIX_CAP_NONE;
    uint64_t vramBudget = 0;

    const bool externalLayer2Connected = m_externalBridge.IsPluginConnected();
    if (externalLayer2Connected && !m_externalFppAutoEnabled) {
        if (!m_dataSpaceCameraAdapter) {
            m_dataSpaceCameraAdapter = std::make_unique<DataSpaceCameraAdapter>();
        }
        StereixAdapterDescriptor extDesc{};
        extDesc.structSize = sizeof(extDesc);
        extDesc.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        IStereixEngineAdapter extAbi = m_externalBridge.MakeCAbiAdapter();
        if (extAbi.ProbeCapabilities &&
            extAbi.ProbeCapabilities(extAbi.userContext, &extDesc) == 1 &&
            (extDesc.supportedCapabilities & STEREIX_CAP_FIRST_PERSON_ATTACH) != 0u &&
            m_dataSpaceCameraAdapter->GetFirstPersonPreset() == FirstPersonPreset::OffThirdPerson) {
            m_dataSpaceCameraAdapter->SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
            LOG_INFO("[FPV] External Layer 2 skeletal adapter '%s' connected -> auto-activating FPP (EyeLevelFirstPerson preset).",
                     extDesc.adapterName);
        }
        m_externalFppAutoEnabled = true;
    }
    const FirstPersonPreset currentFppPreset = GetFirstPersonPreset();
    const bool allowFppWrite =
        mergedScene.manualOverride != TheaterOverrideMode::FORCE_THEATER &&
        mergedScene.hasValidCameraLock &&
        depthAvailableAndSafe;
    const uint32_t adapterFirstPersonReq = externalLayer2Connected
        ? ((currentFppPreset != FirstPersonPreset::OffThirdPerson &&
            mergedScene.manualOverride != TheaterOverrideMode::FORCE_THEATER)
               ? static_cast<uint32_t>(currentFppPreset)
               : 0u)
        : (allowFppWrite ? 1u : 0u);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        vramBudget = m_telemetry.dedicatedVramBudgetBytes;
        if (m_hasAdapter && m_adapter.OnFrameUpdate) {
            StereixAdapterFrameInput in{};
            in.structSize = sizeof(StereixAdapterFrameInput);
            in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
            in.frameIndex = frameIndex;
            in.predictedDisplayTimeNs = pose.predictedDisplayTimeNs;
            in.headPose = pose.calibratedHeadPose;
            in.eyePose[0] = pose.rawEyePose[0];
            in.eyePose[1] = pose.rawEyePose[1];
            in.eyeFov[0] = pose.eyeFovTan[0];
            in.eyeFov[1] = pose.eyeFovTan[1];
            in.handGripPose[0] = pose.hands[0].gripPose;
            in.handGripPose[1] = pose.hands[1].gripPose;
            in.handAimPose[0] = pose.hands[0].aimPose;
            in.handAimPose[1] = pose.hands[1].aimPose;
            in.targetEyeIndex = (m_aerEyeToggle++) & 1u;
            in.requestFirstPerson = adapterFirstPersonReq;
            in.requestHideOriginalHud = (hudSettings.hideOriginalHud && m_originalHudHideRequested) ? 1u : 0u;

            StereixAdapterFrameOutput out{};
            out.structSize = sizeof(StereixAdapterFrameOutput);
            out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
            if (m_adapter.OnFrameUpdate(m_adapter.userContext, &in, &out)) {
                liveCaps = out.activeCapabilities;
                if (out.sceneHint != STEREIX_SCENE_HINT_UNKNOWN) {
                    mergedScene.adapterSceneHint = static_cast<StereixAdapterSceneHint>(out.sceneHint);
                }
                hudIsolationVerified = (liveCaps & STEREIX_CAP_HUD_SELECTIVE_ISOLATION) != 0;
                originalHudHidden = (out.originalHudSafelyHidden != 0) && hudIsolationVerified;
                inGame6DofApplied = (out.cameraWriteApplied != 0);
                if (inGame6DofApplied) {
                    liveCaps |= STEREIX_CAP_CAMERA_WRITE_6DOF;
                }
                camMode = static_cast<StereixCameraControlMode>(out.activeCameraMode);
            }
        }
    }

    outScene = m_sceneClassifier.Update(mergedScene);
    const bool theaterActive = (outScene.mode == SceneDisplayMode::THEATER_2D);
    outCinemaAnchor = m_sceneClassifier.UpdateCinemaAnchor(
        pose.rawHeadPose, theaterActive, theaterDistance, sceneInputs.dtSeconds, forceRecenter);

    HudLayerSettings effectiveHud = hudSettings;
    effectiveHud.showVrHud = hudSettings.showVrHud && m_vrHudRuntimeEnabled;
    effectiveHud.hideOriginalHud = hudSettings.hideOriginalHud && m_originalHudHideRequested;
    outHud = m_hudController.Update(
        pose.rawHeadPose, effectiveHud, theaterActive, hudIsolationVerified,
        viewportAspect, sceneInputs.dtSeconds, forceRecenter);

    outStereoTier = ResolveStereoTier(
        stereoModePreference, liveCaps, depthAvailableAndSafe, osrReady,
        theaterActive, vramBudget, true);

    // Synchronize DX12 UniversalScanner GPU CBV FPP override independently of CPU heap lock
    const FirstPersonPreset fppPreset = GetFirstPersonPreset();
    const bool fppRequested = (fppPreset != FirstPersonPreset::OffThirdPerson) &&
                              !theaterActive &&
                              (mergedScene.manualOverride != TheaterOverrideMode::FORCE_THEATER);
    bool cbvOverrideApplied = false;
    if (auto* scanner = SubsystemContext::Get().GetUniversalScanner()) {
        float fwdM = 0.0f, upM = 0.0f;
        switch (fppPreset) {
            case FirstPersonPreset::CloseOverShoulder:   fwdM = 1.35f; upM = 0.12f; break;
            case FirstPersonPreset::EyeLevelFirstPerson: fwdM = 2.10f; upM = 0.18f; break;
            case FirstPersonPreset::WideFirstPerson:     fwdM = 2.65f; upM = 0.22f; break;
            case FirstPersonPreset::OffThirdPerson:
            default: break;
        }
        float hmdRight = 0.0f, hmdUp = 0.0f, hmdFwd = 0.0f;
        if ((pose.calibratedHeadPose.validFlags & 2u) != 0u) {
            if (std::isfinite(pose.calibratedHeadPose.px)) hmdRight = (std::min)(0.75f, (std::max)(-0.75f, pose.calibratedHeadPose.px));
            if (std::isfinite(pose.calibratedHeadPose.py)) hmdUp    = (std::min)(0.50f, (std::max)(-0.50f, pose.calibratedHeadPose.py));
            if (std::isfinite(pose.calibratedHeadPose.pz)) hmdFwd   = (std::min)(0.75f, (std::max)(-0.75f, -pose.calibratedHeadPose.pz));
        }
        const bool isLeftHanded = m_dataSpaceCameraAdapter ? m_dataSpaceCameraAdapter->GetDiscoveredLayout().isLeftHanded : true;
        const bool rowMajorMem = m_dataSpaceCameraAdapter ? m_dataSpaceCameraAdapter->GetDiscoveredLayout().rowMajorInMemory : false;
        scanner->SetFppOverride(fppRequested, fwdM + hmdFwd, upM + hmdUp, hmdRight, isLeftHanded, rowMajorMem);
        cbvOverrideApplied = scanner->WasLastWriteApplied();
    }
    if (cbvOverrideApplied) {
        inGame6DofApplied = true;
        camMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
        liveCaps |= (STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_FIRST_PERSON_ATTACH);
    }

    if (fppRequested) {
        if (!m_loggedOcclusionStatus) {
            m_loggedOcclusionStatus = true;
            const bool hasSkeletalPlugin = (liveCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) != 0;
            LOG_INFO("[FPV] Third-person occlusion analysis: %s",
                     hasSkeletalPlugin
                         ? "native skeletal joint/mesh visibility control active via Layer 2 adapter"
                         : "unavailable externally (closed RE Engine .ecode binary without Layer 2 skeletal plugin)");
            LOG_INFO("[FPV] Viewmodel availability detected: native=%d, stereixCustomViewmodel=%d",
                     hasSkeletalPlugin ? 1 : 0, m_fppViewmodelEnabled ? 1 : 0);
        }
        if (pose.trackingValid && !m_loggedHmdFpvPose) {
            m_loggedHmdFpvPose = true;
            LOG_INFO("[FPV] HMD pose received (trackingValid=1, pos=(%.2f,%.2f,%.2f))",
                     pose.calibratedHeadPose.px, pose.calibratedHeadPose.py, pose.calibratedHeadPose.pz);
        }
        if (depthAvailableAndSafe && !m_loggedStereoSync) {
            m_loggedStereoSync = true;
            LOG_INFO("[FPV] Stereo synchronization validated (eyeL_x=%.3f, eyeR_x=%.3f, customViewmodel=%d)",
                     pose.rawEyePose[0].px - pose.rawHeadPose.px,
                     pose.rawEyePose[1].px - pose.rawHeadPose.px,
                     ShouldRenderCustomFppViewmodel() ? 1 : 0);
        }
    }

    if (theaterActive) {
        camMode = STEREIX_CAMERA_MODE_THEATER_2D;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activeAdapterCaps = liveCaps;
        m_telemetry.activeStereoTier = outStereoTier;
        m_telemetry.activeCameraMode = camMode;
        m_telemetry.activeSceneMode = outScene.mode;
        m_telemetry.hmd6DofTracked = pose.trackingValid;
        m_telemetry.inGame6DofActive = inGame6DofApplied;
        m_telemetry.hudSeparationVerified = hudIsolationVerified;
        m_telemetry.originalHudHidden = originalHudHidden;
        m_telemetry.vrHudVisible = outHud.renderVrHudLayer;
    }
}

VrTelemetrySnapshot VrSessionOrchestrator::GetTelemetrySnapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_telemetry;
}

void VrSessionOrchestrator::ToggleVrHud() {
    m_vrHudRuntimeEnabled = !m_vrHudRuntimeEnabled;
    LOG_INFO("VrSessionOrchestrator: VR Custom HUD toggled -> %s", m_vrHudRuntimeEnabled ? "VISIBLE" : "HIDDEN");
}

void VrSessionOrchestrator::ToggleOriginalHud() {
    m_originalHudHideRequested = !m_originalHudHideRequested;
    LOG_INFO("VrSessionOrchestrator: Original PC HUD hide request -> %s (active only when separation verified)",
             m_originalHudHideRequested ? "HIDE_IF_SAFE" : "SHOW");
}

void VrSessionOrchestrator::CycleTheaterOverride() {
    if (m_theaterOverride == TheaterOverrideMode::AUTO) {
        m_theaterOverride = TheaterOverrideMode::FORCE_THEATER;
    } else if (m_theaterOverride == TheaterOverrideMode::FORCE_THEATER) {
        m_theaterOverride = TheaterOverrideMode::FORCE_VR;
    } else {
        m_theaterOverride = TheaterOverrideMode::AUTO;
    }
    LOG_INFO("VrSessionOrchestrator: Theater mode override -> %d (0=Auto, 1=ForceVR, 2=ForceTheater)",
             static_cast<int>(m_theaterOverride));
}

void VrSessionOrchestrator::CycleFirstPersonCamera() {
    if (!m_dataSpaceCameraAdapter) {
        m_dataSpaceCameraAdapter = std::make_unique<DataSpaceCameraAdapter>();
        if (!m_hasAdapter) {
            IStereixEngineAdapter cAbi = m_dataSpaceCameraAdapter->MakeCAbiAdapter();
            RegisterAdapter(&cAbi);
        }
    }
    const FirstPersonPreset next = m_dataSpaceCameraAdapter->CycleFirstPersonPreset();
    m_loggedOcclusionStatus = false;
    m_loggedStereoSync = false;
    if (next == FirstPersonPreset::OffThirdPerson) {
        LOG_INFO("[FPV] First-person mode disabled [F5].");
    }
}

void VrSessionOrchestrator::ToggleFppViewmodel() {
    m_fppViewmodelEnabled = !m_fppViewmodelEnabled;
    LOG_INFO("[FPV] Stereoscopic First-Person Katana Viewmodel toggled -> %s [F4].",
             m_fppViewmodelEnabled ? "ENABLED" : "DISABLED");
}

bool VrSessionOrchestrator::ShouldRenderCustomFppViewmodel() const {
    if (!m_fppViewmodelEnabled) return false;
    if (GetFirstPersonPreset() == FirstPersonPreset::OffThirdPerson) return false;
    if (m_externalBridge.IsPluginConnected() && m_telemetry.inGame6DofActive) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    if ((m_activeAdapterCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) != 0u) return false;
    if (m_telemetry.activeSceneMode == SceneDisplayMode::THEATER_2D) return false;
    return true;
}

void VrSessionOrchestrator::UpdateLockedCameraMemory(
    uint8_t* lockedViewAddress,
    uint8_t* lockedProjAddress,
    bool isDoublePrecision,
    bool isLeftHanded,
    bool rowMajorInMemory,
    const std::vector<uint8_t*>& siblingViewAddresses,
    bool isCompact3x4)
{
    if (!lockedViewAddress) {
        if (m_dataSpaceCameraAdapter) {
            m_dataSpaceCameraAdapter->UpdateLockedAddresses(nullptr, nullptr, false, isLeftHanded, rowMajorInMemory);
        }
        return;
    }
    if (!m_dataSpaceCameraAdapter) {
        m_dataSpaceCameraAdapter = std::make_unique<DataSpaceCameraAdapter>();
        if (!m_hasAdapter) {
            IStereixEngineAdapter cAbi = m_dataSpaceCameraAdapter->MakeCAbiAdapter();
            RegisterAdapter(&cAbi);
        }
    }
    m_dataSpaceCameraAdapter->UpdateLockedAddresses(
        lockedViewAddress, lockedProjAddress, isDoublePrecision, isLeftHanded, rowMajorInMemory, siblingViewAddresses, isCompact3x4);
}

FirstPersonPreset VrSessionOrchestrator::GetFirstPersonPreset() const {
    return m_dataSpaceCameraAdapter ? m_dataSpaceCameraAdapter->GetFirstPersonPreset() : FirstPersonPreset::OffThirdPerson;
}

uint32_t VrSessionOrchestrator::GetFppNonPersistingStreak() const {
    return m_dataSpaceCameraAdapter ? m_dataSpaceCameraAdapter->GetNonPersistingWriteStreak() : 0u;
}

} // namespace vrinject
