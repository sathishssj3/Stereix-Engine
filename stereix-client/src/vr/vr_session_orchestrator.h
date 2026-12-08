#pragma once
// VrSessionOrchestrator — Single Layer 1 Universal Facade owned by FrameCoordinator
//
// Architectural Role:
// - Keeps FrameCoordinator coupling degree <= 49/50 and adds ZERO new singletons.
// - Owns VrPoseRig, SceneModeClassifier, HudLayerController, optional IStereixEngineAdapter host,
//   5-step stereo tier selection, and honest live telemetry snapshot (VDXR/OpenXR/VRAM/GPU/CPU).

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include "stereix/engine_adapter_abi.h"
#include "stereix/hand_interaction_abi.h"
#include "rendering/hand_rig_renderer.h"
#include "vr/vr_pose_rig.h"
#include "vr/scene_mode_classifier.h"
#include "vr/hud_layer_controller.h"
#include "vr/data_space_camera_adapter.h"
#include "vr/external_adapter_bridge.h"
#include "vr/adapter_circuit_breaker.h"
#include "vr/hand_gesture_recognizer.h"
#include "vr/hand_object_interaction_controller.h"
#include "vr/external_hand_interaction_bridge.h"

namespace vrinject {

enum class FppCameraState : uint8_t {
    NO_CAMERA_BACKEND = 0,
    SCANNING = 1,
    CANDIDATE_FOUND = 2,
    CANDIDATE_VALIDATING = 3,
    CAMERA_ATTACHED = 4,
    OVERRIDE_ACTIVE = 5,
    OVERRIDE_FAILED = 6
};

struct FppViewmodelPrereqStatus {
    bool profilePermitted = false;
    bool cameraBackendAttached = false;
    bool effectiveOverrideActive = false;
    bool validCameraAndProj = false;
    bool validStereoSession = false;
    bool activeGameplayScene = false;
    bool noMenuDeathLoadingCutsceneTrans = false;
    bool noConflictingNativeViewmodel = false;
    bool noThirdPersonObstruction = false;
    bool userToggleEnabled = false;
    bool allPassed = false;
    std::string denialReason = "f4_toggle_off";
};

struct VrTelemetrySnapshot {
    std::string activeOpenXrRuntime = "Unknown";
    std::string activeSystemName = "Unknown";
    std::string activeInteractionProfile = "Unbound";
    uint32_t recommendedEyeWidth = 0;
    uint32_t recommendedEyeHeight = 0;
    float    activeRefreshHz = 0.0f;

    StereixStereoTier activeStereoTier = STEREIX_STEREO_TIER_5_MONO_THEATER;
    StereixCameraControlMode activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
    SceneDisplayMode activeSceneMode = SceneDisplayMode::GAMEPLAY_STEREO;

    bool     hmd6DofTracked = false;
    bool     inGame6DofActive = false;
    bool     hudSeparationVerified = false;
    bool     originalHudHidden = false;
    bool     vrHudVisible = true;
    bool     dlssFrameGenWarning = false;

    float    cpuFrameMs = 0.0f;
    float    gpuStereoPassMs = 0.0f;
    float    p95FrameMs = 0.0f;
    uint64_t dedicatedVramUsageBytes = 0;
    uint64_t dedicatedVramBudgetBytes = 0;
    uint64_t sharedVramUsageBytes = 0;

    std::string vrsMode = "Off";
    std::string aswState = "Stereix_ASW_Ready";
    std::string adapterBreakerState = "Disabled";
    uint32_t    adapterFaultCount = 0u;
    bool        depthLayerActive = false;
    bool        spaceWarpLayerActive = false;
    std::string buildKey = "unindexed";

    FppCameraState fppCameraState = FppCameraState::NO_CAMERA_BACKEND;
    std::string fppCameraStateReason = "no_camera_backend_attached";
    FirstPersonPreset requestedFppPreset = FirstPersonPreset::OffThirdPerson;
    FirstPersonPreset effectiveFppPreset = FirstPersonPreset::OffThirdPerson;
    bool     fppWriteAuthorized = false;
    bool     fppViewmodelToggleRequested = false;
    bool     fppViewmodelActive = false;
    std::string fppViewmodelDenialReason = "f4_toggle_off";
};

class VrSessionOrchestrator {
public:
    VrSessionOrchestrator() = default;
    ~VrSessionOrchestrator();

    // Attach an optional Layer 2 engine adapter (never required by Layer 1).
    // Immediately runs read-only ProbeCapabilities(); rejects incompatible adapters cleanly.
    bool RegisterAdapter(const IStereixEngineAdapter* adapter);
    bool RegisterAdapterV2(const IStereixEngineAdapterV2* adapter);
    bool RegisterAdapterFromQuery(StereixGetInterfaceFn getInterfaceFn);
    void UnregisterAdapter();
    AdapterBreakerState GetAdapterBreakerState() const { return m_adapterBreaker.GetState(); }
    uint32_t GetAdapterFaultCount() const { return m_adapterBreaker.GetFaultCount(); }

    // Compute exact active stereo tier along the locked 5-step hierarchy without false promotion:
    // Tier 1 Native Dual-Eye -> Tier 2 AER -> Tier 3 OSR -> Tier 4 Depth Reproj -> Tier 5 Mono/Theater
    static StereixStereoTier ResolveStereoTier(
        const std::string& preference,
        uint32_t adapterCaps,
        bool depthAvailableAndSafe,
        bool osrReady,
        bool theaterActive,
        uint64_t dedicatedVramBudgetBytes,
        bool prefer72HzStabilityOnLowVram);

    static const char* StereoTierName(StereixStereoTier tier);
    static const char* CameraModeName(StereixCameraControlMode mode);
    static const char* FppCameraStateName(FppCameraState state);

    // Accessors to owned Layer 1 modules (zero singletons)
    VrPoseRig& GetPoseRig() { return m_poseRig; }
    const VrPoseRig& GetPoseRig() const { return m_poseRig; }

    SceneModeClassifier& GetSceneClassifier() { return m_sceneClassifier; }
    HudLayerController& GetHudController() { return m_hudController; }

    // Hand-based object interaction (4 decoupled modules; opt-in and adapter-confirmed)
    void SetTrackedHandsSnapshot(const StereixTrackedHandSnapshot hands[2]);
    bool RegisterHandInteractionAdapter(const IStereixHandInteractionAdapter* adapter);
    void UnregisterHandInteractionAdapter();
    HandRigVisualFrame GetHandRigVisualFrame() const;
    HandInteractionStatus GetHandInteractionStatus(int handIdx) const;
    bool ConsumeVerifiedHandActivatePulse();

    // Update OpenXR / hardware / VRAM telemetry fields
    void UpdateRuntimeInfo(
        const std::string& runtimeName,
        const std::string& systemName,
        uint32_t recWidth,
        uint32_t recHeight,
        float refreshHz);
    void UpdateInteractionProfile(const std::string& profilePath);
    void UpdatePerformanceTelemetry(
        float cpuFrameMs,
        float gpuStereoPassMs,
        uint64_t vramUsageBytes,
        uint64_t vramBudgetBytes,
        uint64_t sharedVramBytes);
    void UpdateDiagnosticsMetadata(
        const std::string& vrsMode,
        const std::string& aswState,
        bool depthLayerActive,
        bool spaceWarpLayerActive,
        const std::string& buildKey = "");
    void SetDlssFrameGenWarning(bool detected);

    // Per-frame orchestration step (Layer 1 + optional Layer 2 adapter call)
    void UpdateFrame(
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
        StereixStereoTier& outStereoTier);

    VrTelemetrySnapshot GetTelemetrySnapshot() const;

    // Runtime quick-toggles
    void ToggleVrHud();
    void ToggleOriginalHud();
    void CycleTheaterOverride();
    void CycleFirstPersonCamera();
    void ToggleFppViewmodel();
    bool IsFppViewmodelEnabled() const { return m_fppViewmodelEnabled; }
    bool ShouldRenderCustomFppViewmodel() const;
    bool IsExternalPluginConnected() const { return m_externalBridge.IsPluginConnected(); }
    void UpdateLockedCameraMemory(
        uint8_t* lockedViewAddress,
        uint8_t* lockedProjAddress,
        bool isDoublePrecision,
        bool isLeftHanded,
        bool rowMajorInMemory,
        const std::vector<uint8_t*>& siblingViewAddresses = {},
        bool isCompact3x4 = false);
    bool IsVrHudToggleActive() const { return m_vrHudRuntimeEnabled; }
    bool IsOriginalHudHideRequested() const { return m_originalHudHideRequested; }
    TheaterOverrideMode GetTheaterOverride() const { return m_theaterOverride; }
    FirstPersonPreset GetFirstPersonPreset() const;
    FirstPersonPreset GetRequestedFirstPersonPreset() const { return GetFirstPersonPreset(); }
    FirstPersonPreset GetEffectiveFirstPersonPreset() const;
    FppCameraState GetFppCameraState() const;
    std::string GetFppCameraStateReason() const;
    FppViewmodelPrereqStatus GetFppViewmodelPrereqStatus() const;
    uint32_t GetFppNonPersistingStreak() const;

    struct AuthoritativeLayer2Camera {
        bool     valid = false;
        uint64_t renderedPoseId = 0;
        bool     reversedZ = true;
        bool     leftHanded = false;
        bool     fovIsVertical = true;
        float    fovDeg = 90.0f;
        float    nearPlane = 0.08f;
        float    farPlane = 1000.0f;
        float    aspectHint = 0.0f;
        float    viewMatrix[16]{};
    };

    bool GetAuthoritativeCamera(AuthoritativeLayer2Camera& outCam) const;
    uint64_t GetLatestRenderedPoseId() const;
    void RecordFrameDiagnostics(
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
        uint64_t vramBudgetBytes);
    float GetMeasuredFps() const;

private:
    VrPoseRig m_poseRig;
    SceneModeClassifier m_sceneClassifier;
    HudLayerController m_hudController;
    std::unique_ptr<DataSpaceCameraAdapter> m_dataSpaceCameraAdapter;
    ExternalAdapterBridge m_externalBridge;
    HandGestureRecognizer m_handGestureRecognizer;
    HandObjectInteractionController m_handInteractionController;
    ExternalHandInteractionBridge m_externalHandBridge;
    HandRigRenderer m_handRigRenderer;
    StereixTrackedHandSnapshot m_latestTrackedHands[2]{};
    RecognizedHandGesture m_latestHandGestures[2]{};
    HandInteractionStatus m_latestHandInteractStatus[2]{};
    HandRigVisualFrame m_latestHandRigFrame{};
    bool m_f5WasDown = false;
    bool m_f4WasDown = false;
    bool m_fppViewmodelEnabled = false;
    bool m_loggedOcclusionStatus = false;
    bool m_loggedHmdFpvPose = false;
    bool m_loggedStereoSync = false;
    bool m_externalFppAutoEnabled = false;
    uint32_t m_cursorVisibleStreak = 0u;
    StereixAdapterSceneHint m_lastAdapterSceneHint = STEREIX_SCENE_HINT_UNKNOWN;

    mutable std::mutex m_mutex;
    AdapterCircuitBreaker m_adapterBreaker;
    uint32_t m_activeAdapterCaps = STEREIX_CAP_NONE;
    uint32_t m_aerEyeToggle = 0;

    bool m_vrHudRuntimeEnabled = true;
    bool m_originalHudHideRequested = true;
    TheaterOverrideMode m_theaterOverride = TheaterOverrideMode::AUTO;

    FppCameraState m_fppCameraState = FppCameraState::NO_CAMERA_BACKEND;
    FppCameraState m_lastLoggedFppState = FppCameraState::NO_CAMERA_BACKEND;
    std::string m_fppCameraStateReason = "no_camera_backend_attached";
    bool m_fppWriteAuthorized = false;
    FppViewmodelPrereqStatus m_fppViewmodelPrereqs{};

    VrTelemetrySnapshot m_telemetry{};
    AuthoritativeLayer2Camera m_authCamera{};

    struct PerfDiagWindow {
        static constexpr size_t kWindowSize = 120u;
        std::array<float, kWindowSize> frameMsSamples{};
        size_t count = 0;
        double sumFrameMs = 0.0;
        double sumCpuMs = 0.0;
        double sumGpuMs = 0.0;
        double sumXrWaitMs = 0.0;
        double sumPoseAge = 0.0;
        float  maxFrameMs = 0.0f;
        uint64_t maxPoseAge = 0;
        uint64_t pairedCount = 0;
        uint64_t camOkCount = 0;
        uint64_t stereoOkCount = 0;
        uint64_t osrOkCount = 0;
        uint64_t prevDroppedTotal = 0;
        bool     hasPrevDropped = false;
        float    lastMeasuredFps = 0.0f;
    } m_perfDiag{};
};

} // namespace vrinject
