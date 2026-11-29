#include "vr/scene_mode_classifier.h"
#include "vr/vr_pose_rig.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

SceneClassifierOutput SceneModeClassifier::Update(const SceneClassifierInputs& in) {
    const float dt = (std::isfinite(in.dtSeconds) && in.dtSeconds > 0.0f)
        ? (std::min)(in.dtSeconds, 0.25f)
        : (1.0f / 72.0f);

    SceneClassifierOutput out{};

    if (in.manualOverride == TheaterOverrideMode::FORCE_THEATER) {
        m_mode = SceneDisplayMode::THEATER_2D;
        m_blendWeight = 1.0f;
        m_enterAccumSec = m_exitAccumSec = 0.0f;
        out.mode = m_mode;
        out.theaterBlendWeight = 1.0f;
        out.confidenceScore = 1.0f;
        out.reason = "manual_force_theater";
        return out;
    }

    if (in.manualOverride == TheaterOverrideMode::FORCE_VR || !in.autoTheaterEnabled) {
        m_mode = SceneDisplayMode::GAMEPLAY_STEREO;
        m_blendWeight = 0.0f;
        m_enterAccumSec = m_exitAccumSec = 0.0f;
        out.mode = m_mode;
        out.theaterBlendWeight = 0.0f;
        out.confidenceScore = 0.0f;
        out.reason = (in.manualOverride == TheaterOverrideMode::FORCE_VR) ? "manual_force_vr" : "auto_disabled";
        return out;
    }

    // Confidence scoring: NEVER trigger from camera angular velocity alone!
    float nonGameplayScore = 0.0f;
    const char* primaryReason = "gameplay";

    // Signal 4 (Authoritative Layer 2 adapter hint, highest weight when present)
    if (in.adapterSceneHint == STEREIX_SCENE_HINT_GAMEPLAY) {
        nonGameplayScore = 0.0f;
        primaryReason = "adapter_gameplay";
    } else if (in.adapterSceneHint != STEREIX_SCENE_HINT_UNKNOWN) {
        nonGameplayScore = 1.0f;
        switch (in.adapterSceneHint) {
            case STEREIX_SCENE_HINT_MAIN_MENU:         primaryReason = "adapter_main_menu"; break;
            case STEREIX_SCENE_HINT_PAUSE_OR_SETTINGS: primaryReason = "adapter_pause_menu"; break;
            case STEREIX_SCENE_HINT_LOADING:           primaryReason = "adapter_loading"; break;
            case STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE: primaryReason = "adapter_cutscene"; break;
            default:                                   primaryReason = "adapter_non_gameplay"; break;
        }
    } else {
        // Universal Layer 1 multi-signal fusion (confidence threshold >= 0.65)
        // Signal 1: Zero 3D depth-stencil clears & minimal 3D draws (Main Menu / Loading).
        // Do NOT falsely trigger Theater Mode when a 3D camera is actively locked and no OS cursor
        // is shown (guards GPU-driven DX12 engines using ExecuteIndirect / BeginRenderPass).
        if (in.depthClearCount == 0 && in.draw3DCount < 16 && (!in.hasValidCameraLock || in.cursorVisibleInGame)) {
            nonGameplayScore += 0.70f;
            primaryReason = "no_3d_depth_activity";
        } else if (in.depthClearCount == 0 && !in.hasValidCameraLock) {
            nonGameplayScore += 0.45f;
            primaryReason = "no_depth_or_camera";
        }

        // Signal 2: Visible OS/game cursor (Pause Menu / Settings / Inventory)
        if (in.cursorVisibleInGame) {
            nonGameplayScore += 0.50f;
            if (nonGameplayScore >= 0.65f || primaryReason[0] == 'g') {
                primaryReason = "menu_cursor_active";
            }
        }

        // Signal 3: Letterbox cinematic bars (supplementary) + high camera cut discontinuity
        if (in.letterboxBarsDetected) {
            nonGameplayScore += 0.45f;
            primaryReason = "cinematic_letterbox";
        }
        // Camera angular velocity ONLY contributes a bounded 0.25 supplementary bonus —
        // mathematically incapable of reaching the 0.65 threshold on its own!
        if (in.cameraAngularVelDegPerSec > 240.0f) {
            nonGameplayScore += 0.25f;
        }
    }

    nonGameplayScore = std::clamp(nonGameplayScore, 0.0f, 1.0f);
    const bool wantsTheater = (nonGameplayScore >= 0.65f);

    if (m_mode == SceneDisplayMode::GAMEPLAY_STEREO) {
        if (wantsTheater) {
            m_enterAccumSec += dt;
            if (m_enterAccumSec >= kEntryHysteresisSec) {
                m_mode = SceneDisplayMode::THEATER_2D;
                m_enterAccumSec = 0.0f;
                m_exitAccumSec = 0.0f;
            }
        } else {
            m_enterAccumSec = 0.0f;
        }
    } else {
        if (!wantsTheater) {
            m_exitAccumSec += dt;
            if (m_exitAccumSec >= kExitHysteresisSec) {
                m_mode = SceneDisplayMode::GAMEPLAY_STEREO;
                m_exitAccumSec = 0.0f;
                m_enterAccumSec = 0.0f;
            }
        } else {
            m_exitAccumSec = 0.0f;
        }
    }

    const float targetWeight = (m_mode == SceneDisplayMode::THEATER_2D) ? 1.0f : 0.0f;
    const float maxStep = dt / kFadeDurationSec;
    if (m_blendWeight < targetWeight) {
        m_blendWeight = (std::min)(targetWeight, m_blendWeight + maxStep);
    } else if (m_blendWeight > targetWeight) {
        m_blendWeight = (std::max)(targetWeight, m_blendWeight - maxStep);
    }

    out.mode = m_mode;
    out.theaterBlendWeight = m_blendWeight;
    out.confidenceScore = nonGameplayScore;
    out.reason = (m_mode == SceneDisplayMode::THEATER_2D) ? primaryReason : "gameplay";
    return out;
}

CinemaAnchorPose SceneModeClassifier::UpdateCinemaAnchor(
    const StereixPose6DOF& headPose,
    bool theaterActive,
    float distanceMeters,
    float dtSeconds,
    bool forceRecenter) {
    const float dt = (std::isfinite(dtSeconds) && dtSeconds > 0.0f) ? (std::min)(dtSeconds, 0.25f) : (1.0f / 72.0f);
    const float dist = std::clamp(std::isfinite(distanceMeters) ? distanceMeters : 2.5f, 1.0f, 10.0f);

    if (!theaterActive) {
        m_timeSinceTheaterActiveSec += dt;
        return m_anchor;
    }

    const bool shouldPlace = forceRecenter || !m_anchor.valid || (m_timeSinceTheaterActiveSec > kAnchorHoldSec);
    m_timeSinceTheaterActiveSec = 0.0f;

    if (shouldPlace && VrPoseRig::IsPoseFiniteAndValid(headPose)) {
        const float yaw = VrPoseRig::ExtractYawRad(headPose);
        const float halfYaw = yaw * 0.5f;
        const float fwdX = -std::sin(yaw);
        const float fwdZ = -std::cos(yaw);

        m_anchor.pose.qx = 0.0f;
        m_anchor.pose.qy = std::sin(halfYaw);
        m_anchor.pose.qz = 0.0f;
        m_anchor.pose.qw = std::cos(halfYaw);
        m_anchor.pose.px = headPose.px + fwdX * dist;
        m_anchor.pose.py = headPose.py;
        m_anchor.pose.pz = headPose.pz + fwdZ * dist;
        m_anchor.pose.validFlags = 3u;
        m_anchor.valid = true;
    }

    return m_anchor;
}

void SceneModeClassifier::Reset() {
    m_mode = SceneDisplayMode::GAMEPLAY_STEREO;
    m_blendWeight = 0.0f;
    m_enterAccumSec = 0.0f;
    m_exitAccumSec = 0.0f;
    m_timeSinceTheaterActiveSec = 99.0f;
    m_anchor = CinemaAnchorPose{};
}

} // namespace vrinject
