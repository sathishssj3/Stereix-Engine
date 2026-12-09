#pragma once
// SceneModeClassifier — Confidence-Scored Multi-Signal Automatic 2D Theater Fallback
//
// Layer 1 Universal Core:
// - Fuses 4 independent signals: (1) 3D depth-draw activity, (2) OS/UI cursor focus,
//   (3) camera cut/letterbox discontinuity, (4) optional Layer 2 authoritative scene hint.
// - NEVER triggers 2D Theater from camera angular velocity alone (prevents combat false-triggers).
// - Gravity-leveled CinemaAnchor with 2.0s anchor hold across consecutive cutscene cuts.

#include <cstdint>
#include "stereix/engine_adapter_abi.h"

namespace vrinject {

enum class SceneDisplayMode {
    GAMEPLAY_STEREO = 0,
    THEATER_2D      = 1
};

enum class TheaterOverrideMode {
    AUTO          = 0,
    FORCE_VR      = 1,
    FORCE_THEATER = 2
};

struct SceneClassifierInputs {
    float dtSeconds = 1.0f / 72.0f;
    uint32_t depthClearCount = 0;
    uint32_t draw3DCount = 0;
    bool hasValidCameraLock = false;
    bool cursorVisibleInGame = false;
    bool letterboxBarsDetected = false;
    float cameraAngularVelDegPerSec = 0.0f;
    StereixAdapterSceneHint adapterSceneHint = STEREIX_SCENE_HINT_UNKNOWN;
    bool autoTheaterEnabled = true;
    TheaterOverrideMode manualOverride = TheaterOverrideMode::AUTO;
    // Stage A safety & camera backend capability inputs (fail-closed defaults):
    bool profileAllowSyntheticFppViewmodel = false;
    bool thirdPersonObstructionCleared = false;
    bool readOnlyCameraDiscovery = false;
    bool hasValidProjectionMatrix = false;
    bool stereoSessionActive = false;
    bool pageScanActive = false;
    uint32_t trackerCandidateCount = 0;
    bool trackerValidating = false;
};

struct CinemaAnchorPose {
    StereixPose6DOF pose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, -2.5f, 3u};
    bool valid = false;
};

struct SceneClassifierOutput {
    SceneDisplayMode mode = SceneDisplayMode::GAMEPLAY_STEREO;
    float theaterBlendWeight = 0.0f; // Smooth [0..1] transition weight
    float confidenceScore = 0.0f;    // Combined non-gameplay confidence [0..1]
    const char* reason = "gameplay";
};

class SceneModeClassifier {
public:
    static constexpr float kEntryHysteresisSec = 0.15f;
    static constexpr float kExitHysteresisSec  = 0.30f;
    static constexpr float kAnchorHoldSec      = 2.00f;
    static constexpr float kFadeDurationSec    = 0.20f;

    SceneClassifierOutput Update(const SceneClassifierInputs& in);

    // Gravity-leveled cinema anchor with 2.0s hold across consecutive cuts
    CinemaAnchorPose UpdateCinemaAnchor(
        const StereixPose6DOF& headPose,
        bool theaterActive,
        float distanceMeters,
        float dtSeconds,
        bool forceRecenter);

    void Reset();

    SceneDisplayMode GetCurrentMode() const { return m_mode; }
    float GetTheaterWeight() const { return m_blendWeight; }

private:
    SceneDisplayMode m_mode = SceneDisplayMode::GAMEPLAY_STEREO;
    float m_blendWeight = 0.0f;
    float m_enterAccumSec = 0.0f;
    float m_exitAccumSec = 0.0f;
    float m_timeSinceTheaterActiveSec = 99.0f;
    CinemaAnchorPose m_anchor{};
};

} // namespace vrinject
