#include "vr/vr_session_orchestrator.h"
#include "core/logger.h"
#include "core/config_manager.h"
#include "core/subsystem_context.h"
#include "core/engine_scanners/universal_scanner.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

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
    UnregisterHandInteractionAdapter();
    m_externalHandBridge.Shutdown();
    UnregisterAdapter();
}

bool VrSessionOrchestrator::RegisterAdapter(const IStereixEngineAdapter* adapter) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_adapterBreaker.AttachV1WithShim(adapter)) {
        m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
        m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
        return false;
    }

    m_activeAdapterCaps = m_adapterBreaker.GetSupportedCapabilities();
    m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
    m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
    const auto& desc = m_adapterBreaker.GetDescriptor();
    LOG_INFO("VrSessionOrchestrator: Registered Layer 2 adapter '%s' (engine=%s, caps=0x%08X, abi=v1->v2).",
             desc.adapterName, desc.engineFamily, m_activeAdapterCaps);
    return true;
}

bool VrSessionOrchestrator::RegisterAdapterV2(const IStereixEngineAdapterV2* adapter) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_adapterBreaker.AttachV2(adapter)) {
        m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
        m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
        return false;
    }

    m_activeAdapterCaps = m_adapterBreaker.GetSupportedCapabilities();
    m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
    m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
    const auto& desc = m_adapterBreaker.GetDescriptor();
    LOG_INFO("VrSessionOrchestrator: Registered Layer 2 v2 adapter '%s' (engine=%s, caps=0x%08X).",
             desc.adapterName, desc.engineFamily, m_activeAdapterCaps);
    return true;
}

bool VrSessionOrchestrator::RegisterAdapterFromQuery(StereixGetInterfaceFn getInterfaceFn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_adapterBreaker.AttachFromQuery(getInterfaceFn)) {
        m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
        m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
        return false;
    }

    m_activeAdapterCaps = m_adapterBreaker.GetSupportedCapabilities();
    m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
    m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
    return true;
}

void VrSessionOrchestrator::UnregisterAdapter() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_adapterBreaker.RestoreAndDetach();
    m_activeAdapterCaps = STEREIX_CAP_NONE;
    m_lastAdapterSceneHint = STEREIX_SCENE_HINT_UNKNOWN;
    m_cursorVisibleStreak = 0u;
    m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
    m_telemetry.adapterFaultCount = 0u;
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

const char* VrSessionOrchestrator::FppCameraStateName(FppCameraState state) {
    switch (state) {
        case FppCameraState::SCANNING:             return "SCANNING";
        case FppCameraState::CANDIDATE_FOUND:      return "CANDIDATE_FOUND";
        case FppCameraState::CANDIDATE_VALIDATING: return "CANDIDATE_VALIDATING";
        case FppCameraState::CAMERA_ATTACHED:      return "CAMERA_ATTACHED";
        case FppCameraState::OVERRIDE_ACTIVE:      return "OVERRIDE_ACTIVE";
        case FppCameraState::OVERRIDE_FAILED:      return "OVERRIDE_FAILED";
        case FppCameraState::NO_CAMERA_BACKEND:
        default:                                   return "NO_CAMERA_BACKEND";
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
            (extDesc.supportedCapabilities & STEREIX_CAP_FIRST_PERSON_ATTACH) != 0u) {
            if (m_dataSpaceCameraAdapter->GetFirstPersonPreset() == FirstPersonPreset::OffThirdPerson) {
                m_dataSpaceCameraAdapter->SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
                LOG_INFO("[FPV] External Layer 2 skeletal adapter '%s' connected -> auto-activating FPP (EyeLevelFirstPerson preset).",
                         extDesc.adapterName);
            }
            m_externalFppAutoEnabled = true;
        }
    }
    const FirstPersonPreset currentFppPreset = GetFirstPersonPreset();
    auto* scanner = SubsystemContext::Get().GetUniversalScanner();
    const bool cbvAttached = (scanner && scanner->HasLockedCamera());
    const bool dsAttached = (m_dataSpaceCameraAdapter && m_dataSpaceCameraAdapter->HasAttachedCamera());
    bool customAdapterAttached = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        customAdapterAttached =
            m_adapterBreaker.IsAttached() &&
            !m_adapterBreaker.IsTripped() &&
            (m_adapterBreaker.GetActiveUserContext() != m_dataSpaceCameraAdapter.get());
    }
    const bool extOrCustomAttached = externalLayer2Connected || customAdapterAttached;
    const bool anyBackendAttached = extOrCustomAttached || dsAttached || cbvAttached;
    if (mergedScene.cursorVisibleInGame) {
        ++m_cursorVisibleStreak;
    } else {
        m_cursorVisibleStreak = 0u;
    }
    const StereixAdapterSceneHint effectivePreHint =
        (mergedScene.adapterSceneHint != STEREIX_SCENE_HINT_UNKNOWN)
            ? mergedScene.adapterSceneHint
            : m_lastAdapterSceneHint;
    // Layer 2 adapters report authoritative game scene/menu state directly; never let Win32
    // cursor polling or transient edge-luminance letterbox heuristics drop FPP during active gameplay.
    const bool sustainedCursorBlock = extOrCustomAttached ? false : mergedScene.cursorVisibleInGame;
    const bool effectiveLetterboxBlock = extOrCustomAttached ? false : mergedScene.letterboxBarsDetected;
    const bool gameplayBlockedByScene =
        (mergedScene.manualOverride == TheaterOverrideMode::FORCE_THEATER) ||
        sustainedCursorBlock ||
        effectiveLetterboxBlock ||
        (effectivePreHint != STEREIX_SCENE_HINT_UNKNOWN &&
         effectivePreHint != STEREIX_SCENE_HINT_GAMEPLAY);

    const bool readOnlyDiscoveryActive = mergedScene.readOnlyCameraDiscovery;
    const bool allowExtOrCustomWrite =
        !readOnlyDiscoveryActive &&
        extOrCustomAttached &&
        (currentFppPreset != FirstPersonPreset::OffThirdPerson) &&
        !gameplayBlockedByScene;
    const bool allowDataSpaceWrite =
        !readOnlyDiscoveryActive &&
        !extOrCustomAttached &&
        dsAttached &&
        (currentFppPreset != FirstPersonPreset::OffThirdPerson) &&
        !gameplayBlockedByScene &&
        !(m_dataSpaceCameraAdapter && m_dataSpaceCameraAdapter->DidOverrideFail());

    if (m_dataSpaceCameraAdapter) {
        m_dataSpaceCameraAdapter->SetWriteAuthorized(allowDataSpaceWrite);
    }

    const uint32_t adapterFirstPersonReq = extOrCustomAttached
        ? (allowExtOrCustomWrite ? static_cast<uint32_t>(currentFppPreset) : 0u)
        : (allowDataSpaceWrite ? 1u : 0u);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        vramBudget = m_telemetry.dedicatedVramBudgetBytes;
        if (m_adapterBreaker.IsAttached() && !m_adapterBreaker.IsTripped()) {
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
            in.framePoseId = pose.framePoseId;

            StereixAdapterFrameOutput out{};
            out.structSize = sizeof(StereixAdapterFrameOutput);
            out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
            if (m_adapterBreaker.InvokeFrameUpdate(&in, &out)) {
                liveCaps = out.activeCapabilities;
                if (out.sceneHint != STEREIX_SCENE_HINT_UNKNOWN) {
                    mergedScene.adapterSceneHint = static_cast<StereixAdapterSceneHint>(out.sceneHint);
                    m_lastAdapterSceneHint = mergedScene.adapterSceneHint;
                }
                hudIsolationVerified = (liveCaps & STEREIX_CAP_HUD_SELECTIVE_ISOLATION) != 0;
                originalHudHidden = (out.originalHudSafelyHidden != 0) && hudIsolationVerified;
                inGame6DofApplied = (out.cameraWriteApplied != 0);
                if (inGame6DofApplied) {
                    liveCaps |= STEREIX_CAP_CAMERA_WRITE_6DOF;
                }
                camMode = static_cast<StereixCameraControlMode>(out.activeCameraMode);

                bool authOk = (out.hasAuthoritativeCamera != 0u) &&
                              std::isfinite(out.cameraFovDeg) &&
                              out.cameraFovDeg > 5.0f && out.cameraFovDeg < 160.0f;
                if (authOk) {
                    for (int k = 0; k < 16; ++k) {
                        if (!std::isfinite(out.viewMatrix[k])) {
                            authOk = false;
                            break;
                        }
                    }
                }
                if (authOk) {
                    m_authCamera.valid = true;
                    m_authCamera.renderedPoseId = out.renderedPoseId;
                    m_authCamera.reversedZ = (out.cameraReversedZ != 0u);
                    m_authCamera.leftHanded = (out.cameraLeftHanded != 0u);
                    m_authCamera.fovIsVertical = (out.cameraFovIsVertical != 0u);
                    m_authCamera.fovDeg = out.cameraFovDeg;
                    m_authCamera.nearPlane = (std::isfinite(out.cameraNearPlane) && out.cameraNearPlane > 0.001f && out.cameraNearPlane < 5.0f)
                        ? out.cameraNearPlane : 0.08f;
                    m_authCamera.farPlane = (std::isfinite(out.cameraFarPlane) && out.cameraFarPlane > m_authCamera.nearPlane)
                        ? out.cameraFarPlane : 1000.0f;
                    m_authCamera.aspectHint = (std::isfinite(out.cameraAspectHint) && out.cameraAspectHint > 0.2f && out.cameraAspectHint < 5.0f)
                        ? out.cameraAspectHint : 0.0f;
                    std::memcpy(m_authCamera.viewMatrix, out.viewMatrix, sizeof(m_authCamera.viewMatrix));
                } else {
                    m_authCamera.valid = false;
                    m_authCamera.renderedPoseId = 0u;
                }
            } else {
                m_authCamera.valid = false;
                m_authCamera.renderedPoseId = 0u;
                if (m_adapterBreaker.IsTripped()) {
                    liveCaps = STEREIX_CAP_NONE;
                    m_activeAdapterCaps = STEREIX_CAP_NONE;
                    hudIsolationVerified = false;
                    originalHudHidden = false;
                    inGame6DofApplied = false;
                    camMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
                }
            }
        } else {
            m_authCamera.valid = false;
            m_authCamera.renderedPoseId = 0u;
        }
        m_telemetry.adapterBreakerState = AdapterCircuitBreaker::StateName(m_adapterBreaker.GetState());
        m_telemetry.adapterFaultCount = m_adapterBreaker.GetFaultCount();
    }

    if (extOrCustomAttached && mergedScene.adapterSceneHint == STEREIX_SCENE_HINT_GAMEPLAY) {
        mergedScene.cursorVisibleInGame = false;
        mergedScene.letterboxBarsDetected = false;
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
    const bool cbvOverrideFailed = (scanner && scanner->WasOverrideAttemptFailed());
    const bool allowCbvWrite =
        !readOnlyDiscoveryActive &&
        cbvAttached &&
        (fppPreset != FirstPersonPreset::OffThirdPerson) &&
        !theaterActive &&
        !gameplayBlockedByScene &&
        !cbvOverrideFailed;
    const bool anyFppWriteAuthorized = allowExtOrCustomWrite || allowDataSpaceWrite || allowCbvWrite;

    bool cbvOverrideApplied = false;
    if (scanner) {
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
        scanner->SetFppOverride(allowCbvWrite, fwdM + hmdFwd, upM + hmdUp, hmdRight, isLeftHanded, rowMajorMem, allowCbvWrite);
        cbvOverrideApplied = allowCbvWrite && scanner->WasLastWriteApplied();
    }
    if (cbvOverrideApplied) {
        inGame6DofApplied = true;
        camMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
        liveCaps |= (STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_FIRST_PERSON_ATTACH);
    }

    FppCameraState nextCamState = FppCameraState::NO_CAMERA_BACKEND;
    std::string nextCamReason = "no_camera_backend_attached";
    const bool dsOverrideFailed = (m_dataSpaceCameraAdapter && m_dataSpaceCameraAdapter->DidOverrideFail());

    if (inGame6DofApplied && anyFppWriteAuthorized) {
        nextCamState = FppCameraState::OVERRIDE_ACTIVE;
        nextCamReason = cbvOverrideApplied ? "cbv_override_active"
            : (extOrCustomAttached ? "adapter_override_active" : "dataspace_override_active");
    } else if (fppPreset != FirstPersonPreset::OffThirdPerson && (dsOverrideFailed || cbvOverrideFailed)) {
        nextCamState = FppCameraState::OVERRIDE_FAILED;
        nextCamReason = dsOverrideFailed ? "dataspace_write_overwritten_by_game" : "cbv_write_failed";
    } else if (anyBackendAttached) {
        nextCamState = FppCameraState::CAMERA_ATTACHED;
        if (fppPreset == FirstPersonPreset::OffThirdPerson) {
            nextCamReason = "preset_off_third_person";
        } else if (readOnlyDiscoveryActive) {
            nextCamReason = "read_only_discovery_mode";
        } else if (theaterActive || mergedScene.manualOverride == TheaterOverrideMode::FORCE_THEATER) {
            nextCamReason = "theater_mode_active";
        } else if (gameplayBlockedByScene) {
            nextCamReason = "non_gameplay_scene";
        } else {
            nextCamReason = "awaiting_write_verification";
        }
    } else {
        const bool validating = mergedScene.trackerValidating || (scanner && scanner->IsValidatingCandidates());
        const bool candidatesFound = (mergedScene.trackerCandidateCount > 0u) || (scanner && scanner->GetCandidateCount() > 0u);
        if (validating) {
            nextCamState = FppCameraState::CANDIDATE_VALIDATING;
            nextCamReason = "validating_camera_candidates";
        } else if (candidatesFound) {
            nextCamState = FppCameraState::CANDIDATE_FOUND;
            nextCamReason = "candidates_awaiting_lock";
        } else if (mergedScene.pageScanActive) {
            nextCamState = FppCameraState::SCANNING;
            nextCamReason = "scanning_memory_for_camera";
        } else {
            nextCamState = FppCameraState::NO_CAMERA_BACKEND;
            nextCamReason = "no_camera_backend_attached";
        }
    }

    const FirstPersonPreset effectiveFppPreset =
        (nextCamState == FppCameraState::OVERRIDE_ACTIVE) ? fppPreset : FirstPersonPreset::OffThirdPerson;

    if (theaterActive) {
        camMode = STEREIX_CAMERA_MODE_THEATER_2D;
    } else if (nextCamState != FppCameraState::OVERRIDE_ACTIVE && camMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP) {
        // Honest fallback: never report NATIVE_6DOF_FPP unless OVERRIDE_ACTIVE succeeded.
        camMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        inGame6DofApplied = false;
    }

    // Stage A 9-Prerequisite Capability Gate for [F4] Synthetic FPP Viewmodel
    FppViewmodelPrereqStatus prereqs{};
    prereqs.profilePermitted = mergedScene.profileAllowSyntheticFppViewmodel;
    prereqs.cameraBackendAttached = anyBackendAttached;
    prereqs.effectiveOverrideActive = (nextCamState == FppCameraState::OVERRIDE_ACTIVE) && inGame6DofApplied;
    prereqs.validCameraAndProj = mergedScene.hasValidCameraLock && mergedScene.hasValidProjectionMatrix;
    prereqs.validStereoSession = mergedScene.stereoSessionActive && depthAvailableAndSafe && !theaterActive;
    prereqs.activeGameplayScene =
        (outScene.mode == SceneDisplayMode::GAMEPLAY_STEREO) &&
        (outScene.theaterBlendWeight <= 0.01f) &&
        (mergedScene.draw3DCount >= 16u);
    prereqs.noMenuDeathLoadingCutsceneTrans =
        !mergedScene.cursorVisibleInGame &&
        !mergedScene.letterboxBarsDetected &&
        (mergedScene.adapterSceneHint == STEREIX_SCENE_HINT_UNKNOWN ||
         mergedScene.adapterSceneHint == STEREIX_SCENE_HINT_GAMEPLAY) &&
        (outScene.confidenceScore < 0.30f);
    prereqs.noConflictingNativeViewmodel =
        !(externalLayer2Connected && inGame6DofApplied) &&
        ((liveCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) == 0u);
    prereqs.noThirdPersonObstruction = mergedScene.thirdPersonObstructionCleared;
    prereqs.userToggleEnabled = m_fppViewmodelEnabled;

    if (!prereqs.userToggleEnabled) {
        prereqs.denialReason = "f4_toggle_off";
    } else if (!prereqs.profilePermitted) {
        prereqs.denialReason = "profile_disallowed";
    } else if (!prereqs.cameraBackendAttached) {
        prereqs.denialReason = "no_camera_backend";
    } else if (!prereqs.effectiveOverrideActive) {
        prereqs.denialReason = (nextCamState == FppCameraState::OVERRIDE_FAILED)
            ? "fpp_override_failed"
            : "fpp_override_inactive";
    } else if (!prereqs.validCameraAndProj) {
        prereqs.denialReason = "invalid_camera_or_projection";
    } else if (!prereqs.validStereoSession) {
        prereqs.denialReason = "stereo_or_depth_inactive";
    } else if (!prereqs.activeGameplayScene) {
        prereqs.denialReason = "non_gameplay_or_theater";
    } else if (!prereqs.noMenuDeathLoadingCutsceneTrans) {
        prereqs.denialReason = "menu_cutscene_death_or_transition";
    } else if (!prereqs.noConflictingNativeViewmodel) {
        prereqs.denialReason = "native_viewmodel_active";
    } else if (!prereqs.noThirdPersonObstruction) {
        prereqs.denialReason = "third_person_obstruction";
    } else {
        prereqs.allPassed = true;
        prereqs.denialReason = "permitted";
    }

    if (m_lastLoggedFppState != nextCamState || (fppPreset != FirstPersonPreset::OffThirdPerson && (frameIndex % 360ULL) == 0ULL)) {
        m_lastLoggedFppState = nextCamState;
        LOG_INFO("[FPV] state=%s reason=%s requested=%s effective=%s writeAuth=%d attached=(ext=%d,ds=%d,cbv=%d) applied=%d f4=%s(%s)",
                 FppCameraStateName(nextCamState),
                 nextCamReason.c_str(),
                 DataSpaceCameraAdapter::PresetName(fppPreset),
                 DataSpaceCameraAdapter::PresetName(effectiveFppPreset),
                 anyFppWriteAuthorized ? 1 : 0,
                 extOrCustomAttached ? 1 : 0,
                 dsAttached ? 1 : 0,
                 cbvAttached ? 1 : 0,
                 inGame6DofApplied ? 1 : 0,
                 prereqs.allPassed ? "ACTIVE" : "BLOCKED",
                 prereqs.denialReason.c_str());
    }

    if (nextCamState == FppCameraState::OVERRIDE_ACTIVE) {
        if (!m_loggedOcclusionStatus) {
            m_loggedOcclusionStatus = true;
            const bool hasSkeletalPlugin = (liveCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) != 0;
            LOG_INFO("[FPV] Third-person occlusion analysis: %s (cleared=%d)",
                     hasSkeletalPlugin
                         ? "native skeletal joint/mesh visibility control active via Layer 2 adapter"
                         : "no Layer 2 skeletal mesh hiding active",
                     prereqs.noThirdPersonObstruction ? 1 : 0);
            LOG_INFO("[FPV] Viewmodel availability: native=%d, stereixCustomRequested=%d, customActive=%d (%s)",
                     hasSkeletalPlugin ? 1 : 0,
                     m_fppViewmodelEnabled ? 1 : 0,
                     prereqs.allPassed ? 1 : 0,
                     prereqs.denialReason.c_str());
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
                     prereqs.allPassed ? 1 : 0);
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_activeAdapterCaps = liveCaps;
        m_fppCameraState = nextCamState;
        m_fppCameraStateReason = nextCamReason;
        m_fppWriteAuthorized = anyFppWriteAuthorized;
        m_fppViewmodelPrereqs = prereqs;

        m_telemetry.activeStereoTier = outStereoTier;
        m_telemetry.activeCameraMode = camMode;
        m_telemetry.activeSceneMode = outScene.mode;
        m_telemetry.hmd6DofTracked = pose.trackingValid;
        m_telemetry.inGame6DofActive = inGame6DofApplied;
        m_telemetry.hudSeparationVerified = hudIsolationVerified;
        m_telemetry.originalHudHidden = originalHudHidden;
        m_telemetry.vrHudVisible = outHud.renderVrHudLayer;

        m_telemetry.fppCameraState = nextCamState;
        m_telemetry.fppCameraStateReason = nextCamReason;
        m_telemetry.requestedFppPreset = fppPreset;
        m_telemetry.effectiveFppPreset = effectiveFppPreset;
        m_telemetry.fppWriteAuthorized = anyFppWriteAuthorized;
        m_telemetry.fppViewmodelToggleRequested = m_fppViewmodelEnabled;
        m_telemetry.fppViewmodelActive = prereqs.allPassed;
        m_telemetry.fppViewmodelDenialReason = prereqs.denialReason;
    }

    // Opt-in modular hand-based object interaction pipeline (Tracking -> Gesture -> Adapter Control -> Rig Render)
    if ((frameIndex % 30ULL) == 0ULL && !m_externalHandBridge.IsPluginConnected()) {
        if (m_externalHandBridge.TryProbeExternalPlugin()) {
            IStereixHandInteractionAdapter extHandAbi = m_externalHandBridge.MakeCAbiAdapter();
            RegisterHandInteractionAdapter(&extHandAbi);
        }
    }

    HandInteractionConfig handCfg{};
    if (const auto* cfgMgrHand = SubsystemContext::Get().GetConfig()) {
        const auto& c = cfgMgrHand->GetConfig();
        handCfg.enabled = c.enableHandInteraction;
        handCfg.allowControllerFallback = c.handInteractionControllerFallback;
        handCfg.allowInputActivateFallback = c.handInteractionAllowInputActivateFallback;
    }

    StereixTrackedHandSnapshot handsSnap[2]{};
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        handsSnap[0] = m_latestTrackedHands[0];
        handsSnap[1] = m_latestTrackedHands[1];
    }

    const float handDt = (std::isfinite(sceneInputs.dtSeconds) && sceneInputs.dtSeconds > 0.0f)
        ? sceneInputs.dtSeconds : (1.0f / 72.0f);
    RecognizedHandGesture gestures[2]{};
    gestures[0] = m_handGestureRecognizer.Update(0u, handsSnap[0], handDt);
    gestures[1] = m_handGestureRecognizer.Update(1u, handsSnap[1], handDt);

    const bool sceneAllowsHandGameplay =
        (outScene.mode == SceneDisplayMode::GAMEPLAY_STEREO) &&
        !theaterActive &&
        !gameplayBlockedByScene;

    HandInteractionStatus interactStatus[2]{};
    m_handInteractionController.Update(
        frameIndex, handCfg, sceneAllowsHandGameplay,
        handsSnap, gestures, interactStatus);

    const bool confirmedGrabbed[2] = {
        (interactStatus[0].state == HandInteractionState::GrabbedConfirmed && interactStatus[0].heldObjectId != 0u),
        (interactStatus[1].state == HandInteractionState::GrabbedConfirmed && interactStatus[1].heldObjectId != 0u)
    };
    const bool confirmedHover[2] = {
        (interactStatus[0].state == HandInteractionState::HoveringConfirmed && interactStatus[0].hoveredObjectId != 0u),
        (interactStatus[1].state == HandInteractionState::HoveringConfirmed && interactStatus[1].hoveredObjectId != 0u)
    };
    const HandRigVisualFrame visualFrame = m_handRigRenderer.BuildVisualFrame(
        handCfg.enabled, handsSnap, gestures, confirmedGrabbed, confirmedHover, handDt);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_latestHandGestures[0] = gestures[0];
        m_latestHandGestures[1] = gestures[1];
        m_latestHandInteractStatus[0] = interactStatus[0];
        m_latestHandInteractStatus[1] = interactStatus[1];
        m_latestHandRigFrame = visualFrame;
    }
}

void VrSessionOrchestrator::SetTrackedHandsSnapshot(const StereixTrackedHandSnapshot hands[2]) {
    if (!hands) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_latestTrackedHands[0] = hands[0];
    m_latestTrackedHands[1] = hands[1];
}

bool VrSessionOrchestrator::RegisterHandInteractionAdapter(const IStereixHandInteractionAdapter* adapter) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_handInteractionController.RegisterAdapter(adapter);
}

void VrSessionOrchestrator::UnregisterHandInteractionAdapter() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_handInteractionController.UnregisterAdapter();
}

HandRigVisualFrame VrSessionOrchestrator::GetHandRigVisualFrame() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_latestHandRigFrame;
}

HandInteractionStatus VrSessionOrchestrator::GetHandInteractionStatus(int handIdx) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int idx = (handIdx == 1) ? 1 : 0;
    return m_latestHandInteractStatus[idx];
}

bool VrSessionOrchestrator::ConsumeVerifiedHandActivatePulse() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_handInteractionController.ConsumeVerifiedActivateInputPulse();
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
        m_theaterOverride = TheaterOverrideMode::FORCE_VR;
    } else if (m_theaterOverride == TheaterOverrideMode::FORCE_VR) {
        m_theaterOverride = TheaterOverrideMode::FORCE_THEATER;
    } else {
        m_theaterOverride = TheaterOverrideMode::AUTO;
    }
    LOG_INFO("VrSessionOrchestrator: Theater mode override -> %d (0=Auto, 1=ForceVR, 2=ForceTheater)",
             static_cast<int>(m_theaterOverride));
}

void VrSessionOrchestrator::CycleFirstPersonCamera() {
    if (!m_dataSpaceCameraAdapter) {
        m_dataSpaceCameraAdapter = std::make_unique<DataSpaceCameraAdapter>();
        if (!m_adapterBreaker.IsAttached()) {
            IStereixEngineAdapter cAbi = m_dataSpaceCameraAdapter->MakeCAbiAdapter();
            RegisterAdapter(&cAbi);
        }
    }
    const FirstPersonPreset next = m_dataSpaceCameraAdapter->CycleFirstPersonPreset();
    if (next != FirstPersonPreset::OffThirdPerson &&
        m_theaterOverride == TheaterOverrideMode::FORCE_THEATER) {
        m_theaterOverride = TheaterOverrideMode::AUTO;
        LOG_INFO("[FPV] [F5] Cleared ForceTheater override -> Auto so First-Person preset '%s' can activate.",
                 DataSpaceCameraAdapter::PresetName(next));
    }
    m_loggedOcclusionStatus = false;
    m_loggedStereoSync = false;
    const FppCameraState curState = GetFppCameraState();
    const FirstPersonPreset effective = (curState == FppCameraState::OVERRIDE_ACTIVE) ? next : FirstPersonPreset::OffThirdPerson;
    LOG_INFO("[FPV] [F5] requested=%s effective=%s state=%s reason=%s",
             DataSpaceCameraAdapter::PresetName(next),
             DataSpaceCameraAdapter::PresetName(effective),
             FppCameraStateName(curState),
             GetFppCameraStateReason().c_str());
}

void VrSessionOrchestrator::ToggleFppViewmodel() {
    m_fppViewmodelEnabled = !m_fppViewmodelEnabled;
    bool nowActive = false;
    std::string reason = "f4_toggle_off";
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_fppViewmodelPrereqs.userToggleEnabled = m_fppViewmodelEnabled;
        if (!m_fppViewmodelEnabled) {
            m_fppViewmodelPrereqs.allPassed = false;
            m_fppViewmodelPrereqs.denialReason = "f4_toggle_off";
        } else {
            const bool gatesOk =
                m_fppViewmodelPrereqs.profilePermitted &&
                m_fppViewmodelPrereqs.cameraBackendAttached &&
                m_fppViewmodelPrereqs.effectiveOverrideActive &&
                m_fppViewmodelPrereqs.validCameraAndProj &&
                m_fppViewmodelPrereqs.validStereoSession &&
                m_fppViewmodelPrereqs.activeGameplayScene &&
                m_fppViewmodelPrereqs.noMenuDeathLoadingCutsceneTrans &&
                m_fppViewmodelPrereqs.noConflictingNativeViewmodel &&
                m_fppViewmodelPrereqs.noThirdPersonObstruction;
            m_fppViewmodelPrereqs.allPassed = gatesOk;
            if (gatesOk) {
                m_fppViewmodelPrereqs.denialReason = "permitted";
            } else if (!m_fppViewmodelPrereqs.profilePermitted) {
                m_fppViewmodelPrereqs.denialReason = "profile_disallowed";
            } else if (!m_fppViewmodelPrereqs.cameraBackendAttached) {
                m_fppViewmodelPrereqs.denialReason = "no_camera_backend";
            } else if (!m_fppViewmodelPrereqs.effectiveOverrideActive) {
                m_fppViewmodelPrereqs.denialReason = "fpp_override_inactive";
            } else if (!m_fppViewmodelPrereqs.validCameraAndProj) {
                m_fppViewmodelPrereqs.denialReason = "invalid_camera_or_projection";
            } else if (!m_fppViewmodelPrereqs.validStereoSession) {
                m_fppViewmodelPrereqs.denialReason = "stereo_or_depth_inactive";
            } else if (!m_fppViewmodelPrereqs.activeGameplayScene) {
                m_fppViewmodelPrereqs.denialReason = "non_gameplay_or_theater";
            } else if (!m_fppViewmodelPrereqs.noMenuDeathLoadingCutsceneTrans) {
                m_fppViewmodelPrereqs.denialReason = "menu_cutscene_death_or_transition";
            } else if (!m_fppViewmodelPrereqs.noConflictingNativeViewmodel) {
                m_fppViewmodelPrereqs.denialReason = "native_viewmodel_active";
            } else {
                m_fppViewmodelPrereqs.denialReason = "third_person_obstruction";
            }
        }
        nowActive = m_fppViewmodelPrereqs.allPassed;
        reason = m_fppViewmodelPrereqs.denialReason;
        m_telemetry.fppViewmodelToggleRequested = m_fppViewmodelEnabled;
        m_telemetry.fppViewmodelActive = nowActive;
        m_telemetry.fppViewmodelDenialReason = reason;
    }
    LOG_INFO("[FPV] [F4] Viewmodel requested=%s effective=%s reason=%s",
             m_fppViewmodelEnabled ? "ENABLED" : "DISABLED",
             nowActive ? "ACTIVE" : "BLOCKED",
             reason.c_str());
}

bool VrSessionOrchestrator::ShouldRenderCustomFppViewmodel() const {
    if (!m_fppViewmodelEnabled) return false;
    if (GetFirstPersonPreset() == FirstPersonPreset::OffThirdPerson) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fppCameraState != FppCameraState::OVERRIDE_ACTIVE) return false;
    if (!m_telemetry.inGame6DofActive) return false;
    if (m_externalBridge.IsPluginConnected() && m_telemetry.inGame6DofActive) return false;
    if ((m_activeAdapterCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) != 0u) return false;
    if (m_telemetry.activeSceneMode == SceneDisplayMode::THEATER_2D) return false;
    return m_fppViewmodelPrereqs.allPassed &&
           m_fppViewmodelPrereqs.profilePermitted &&
           m_fppViewmodelPrereqs.cameraBackendAttached &&
           m_fppViewmodelPrereqs.effectiveOverrideActive &&
           m_fppViewmodelPrereqs.validCameraAndProj &&
           m_fppViewmodelPrereqs.validStereoSession &&
           m_fppViewmodelPrereqs.activeGameplayScene &&
           m_fppViewmodelPrereqs.noMenuDeathLoadingCutsceneTrans &&
           m_fppViewmodelPrereqs.noConflictingNativeViewmodel &&
           m_fppViewmodelPrereqs.noThirdPersonObstruction;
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
        if (!m_adapterBreaker.IsAttached()) {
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

FirstPersonPreset VrSessionOrchestrator::GetEffectiveFirstPersonPreset() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fppCameraState != FppCameraState::OVERRIDE_ACTIVE) {
        return FirstPersonPreset::OffThirdPerson;
    }
    return m_telemetry.effectiveFppPreset;
}

FppCameraState VrSessionOrchestrator::GetFppCameraState() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fppCameraState;
}

std::string VrSessionOrchestrator::GetFppCameraStateReason() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fppCameraStateReason;
}

FppViewmodelPrereqStatus VrSessionOrchestrator::GetFppViewmodelPrereqStatus() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fppViewmodelPrereqs;
}

uint32_t VrSessionOrchestrator::GetFppNonPersistingStreak() const {
    return m_dataSpaceCameraAdapter ? m_dataSpaceCameraAdapter->GetNonPersistingWriteStreak() : 0u;
}

bool VrSessionOrchestrator::GetAuthoritativeCamera(AuthoritativeLayer2Camera& outCam) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    outCam = m_authCamera;
    return m_authCamera.valid;
}

uint64_t VrSessionOrchestrator::GetLatestRenderedPoseId() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_authCamera.valid ? m_authCamera.renderedPoseId : 0ULL;
}

float VrSessionOrchestrator::GetMeasuredFps() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_perfDiag.lastMeasuredFps;
}

void VrSessionOrchestrator::RecordFrameDiagnostics(
    float frameMs,
    float cpuMs,
    float gpuStereoMs,
    float xrWaitMs,
    uint64_t totalDroppedFrames,
    uint64_t poseAgeFrames,
    bool posePaired,
    bool camValid,
    bool stereoValid,
    bool osrExecuted,
    uint64_t vramUsedBytes,
    uint64_t vramBudgetBytes) {
    const float safeFrameMs = (std::isfinite(frameMs) && frameMs > 0.01f && frameMs < 10000.0f) ? frameMs : 13.89f;
    const float safeCpuMs = (std::isfinite(cpuMs) && cpuMs >= 0.0f && cpuMs < 10000.0f) ? cpuMs : 0.0f;
    const float safeGpuMs = (std::isfinite(gpuStereoMs) && gpuStereoMs >= 0.0f && gpuStereoMs < 10000.0f) ? gpuStereoMs : 0.0f;
    const float safeXrWaitMs = (std::isfinite(xrWaitMs) && xrWaitMs >= 0.0f && xrWaitMs < 10000.0f) ? xrWaitMs : 0.0f;

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& w = m_perfDiag;
    if (!w.hasPrevDropped) {
        w.prevDroppedTotal = totalDroppedFrames;
        w.hasPrevDropped = true;
    }

    w.frameMsSamples[w.count] = safeFrameMs;
    w.sumFrameMs += safeFrameMs;
    w.sumCpuMs += safeCpuMs;
    w.sumGpuMs += safeGpuMs;
    w.sumXrWaitMs += safeXrWaitMs;
    w.sumPoseAge += static_cast<double>(poseAgeFrames);
    if (safeFrameMs > w.maxFrameMs) w.maxFrameMs = safeFrameMs;
    if (poseAgeFrames > w.maxPoseAge) w.maxPoseAge = poseAgeFrames;
    if (posePaired) ++w.pairedCount;
    if (camValid) ++w.camOkCount;
    if (stereoValid) ++w.stereoOkCount;
    if (osrExecuted) ++w.osrOkCount;
    ++w.count;

    if (w.count < PerfDiagWindow::kWindowSize) {
        return;
    }

    const double n = static_cast<double>(w.count);
    const double avgFrame = w.sumFrameMs / n;
    double varSum = 0.0;
    for (size_t i = 0; i < w.count; ++i) {
        const double d = static_cast<double>(w.frameMsSamples[i]) - avgFrame;
        varSum += d * d;
    }
    const double sdFrame = std::sqrt(varSum / n);
    std::array<float, PerfDiagWindow::kWindowSize> sorted = w.frameMsSamples;
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(w.count));
    const size_t p95Idx = (w.count > 1u) ? ((w.count * 95u) / 100u) : 0u;
    const float p95Frame = sorted[p95Idx];
    const float measuredFps = (avgFrame > 0.01) ? static_cast<float>(1000.0 / avgFrame) : 0.0f;
    w.lastMeasuredFps = measuredFps;
    m_telemetry.p95FrameMs = p95Frame;

    const uint64_t dropDelta = (totalDroppedFrames >= w.prevDroppedTotal) ? (totalDroppedFrames - w.prevDroppedTotal) : 0ULL;
    w.prevDroppedTotal = totalDroppedFrames;

    const double avgCpu = w.sumCpuMs / n;
    const double avgGpu = w.sumGpuMs / n;
    const double avgXrWait = w.sumXrWaitMs / n;
    const double avgPoseAge = w.sumPoseAge / n;
    const double pairPct = (100.0 * static_cast<double>(w.pairedCount)) / n;
    const double camPct = (100.0 * static_cast<double>(w.camOkCount)) / n;
    const double stereoPct = (100.0 * static_cast<double>(w.stereoOkCount)) / n;
    const double osrPct = (100.0 * static_cast<double>(w.osrOkCount)) / n;
    const unsigned long long vramUsedMB = static_cast<unsigned long long>(vramUsedBytes / (1024ULL * 1024ULL));
    const unsigned long long vramBudgetMB = static_cast<unsigned long long>(vramBudgetBytes / (1024ULL * 1024ULL));

    LOG_INFO("[PERF-DIAG] fps=%.1f frameMs=(avg=%.2f p95=%.2f max=%.2f sd=%.2f) cpuMs=%.2f gpuMs=%.2f xrWaitMs=%.2f drop=%llu poseAge=(avg=%.1f max=%llu pair=%.0f%%) camOk=%.0f%% stereoOk=%.0f%% osr=%.0f%% vram=%llu/%lluMB",
             measuredFps,
             avgFrame,
             p95Frame,
             w.maxFrameMs,
             sdFrame,
             avgCpu,
             avgGpu,
             avgXrWait,
             static_cast<unsigned long long>(dropDelta),
             avgPoseAge,
             static_cast<unsigned long long>(w.maxPoseAge),
             pairPct,
             camPct,
             stereoPct,
             osrPct,
             vramUsedMB,
             vramBudgetMB);

    w.count = 0;
    w.sumFrameMs = 0.0;
    w.sumCpuMs = 0.0;
    w.sumGpuMs = 0.0;
    w.sumXrWaitMs = 0.0;
    w.sumPoseAge = 0.0;
    w.maxFrameMs = 0.0f;
    w.maxPoseAge = 0;
    w.pairedCount = 0;
    w.camOkCount = 0;
    w.stereoOkCount = 0;
    w.osrOkCount = 0;
}

void VrSessionOrchestrator::UpdateDiagnosticsMetadata(
    const std::string& vrsMode,
    const std::string& aswState,
    bool depthLayerActive,
    bool spaceWarpLayerActive,
    const std::string& buildKey)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!vrsMode.empty()) m_telemetry.vrsMode = vrsMode;
    if (!aswState.empty()) m_telemetry.aswState = aswState;
    m_telemetry.depthLayerActive = depthLayerActive;
    m_telemetry.spaceWarpLayerActive = spaceWarpLayerActive;
    if (!buildKey.empty()) m_telemetry.buildKey = buildKey;
}

} // namespace vrinject
