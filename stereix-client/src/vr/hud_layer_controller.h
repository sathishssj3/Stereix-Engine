#pragma once
// HudLayerController — Lazy-Follow Yaw-Cone VR HUD Compositor State & Safe Original-HUD Policy
//
// Locked Product Policy:
// - Custom VR HUD defaults ON.
// - Original PC HUD defaults HIDDEN ONLY when selective UI separation AND reliable restoration
//   are explicitly verified; otherwise Original PC HUD is preserved untouched.
// - Independent Show/Hide controls for both VR HUD and Original PC HUD.

#include <cstdint>
#include "stereix/engine_adapter_abi.h"

namespace vrinject {

struct HudLayerSettings {
    bool  showVrHud = true;            // Locked default: ON
    bool  hideOriginalHud = true;      // Engages ONLY when selectiveSeparationVerified == true
    float distanceMeters = 1.60f;      // [1.0 .. 3.5]
    float scale = 0.85f;               // [0.4 .. 1.5]
    float verticalOffsetMeters = -0.10f;
    float opacity = 0.92f;             // [0.1 .. 1.0]
    float curvature = 0.35f;           // [0.0 .. 0.8]
    float yawDeadzoneDeg = 30.0f;      // Half-cone (60 deg total free-look zone)
    float catchupSpeedRadPerSec = 3.0f;
};

struct HudLayerOutput {
    bool  renderVrHudLayer = false;
    bool  requestHideOriginalGameHud = false;
    bool  isCatchingUp = false;
    StereixPose6DOF quadPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, -1.6f, 3u};
    float quadWidthMeters = 1.35f;
    float quadHeightMeters = 0.76f;
    float opacity = 0.92f;
};

class HudLayerController {
public:
    HudLayerOutput Update(
        const StereixPose6DOF& headPose,
        const HudLayerSettings& settings,
        bool theaterModeActive,
        bool selectiveSeparationVerified,
        float aspectRatio,
        float dtSeconds,
        bool forceRecenter = false);

    void Reset();

    float GetAnchoredYawRad() const { return m_anchoredYawRad; }

private:
    bool  m_initialized = false;
    bool  m_catchingUp = false;
    float m_anchoredYawRad = 0.0f;
};

} // namespace vrinject
