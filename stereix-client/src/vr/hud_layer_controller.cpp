#include "vr/hud_layer_controller.h"
#include "vr/vr_pose_rig.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

float WrapAngleRad(float a) {
    while (a >  kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}
} // namespace

HudLayerOutput HudLayerController::Update(
    const StereixPose6DOF& headPose,
    const HudLayerSettings& settings,
    bool theaterModeActive,
    bool selectiveSeparationVerified,
    float aspectRatio,
    float dtSeconds,
    bool forceRecenter) {
    HudLayerOutput out{};

    const float dt = (std::isfinite(dtSeconds) && dtSeconds > 0.0f)
        ? (std::min)(dtSeconds, 0.25f)
        : (1.0f / 72.0f);
    const float aspect = (std::isfinite(aspectRatio) && aspectRatio >= 0.5f && aspectRatio <= 3.5f)
        ? aspectRatio
        : (16.0f / 9.0f);

    const float dist = std::clamp(std::isfinite(settings.distanceMeters) ? settings.distanceMeters : 1.6f, 0.8f, 4.0f);
    const float scale = std::clamp(std::isfinite(settings.scale) ? settings.scale : 0.85f, 0.35f, 1.8f);
    const float vOff = std::clamp(std::isfinite(settings.verticalOffsetMeters) ? settings.verticalOffsetMeters : -0.10f, -0.6f, 0.6f);
    const float deadzoneRad = std::clamp(settings.yawDeadzoneDeg, 5.0f, 85.0f) * kDegToRad;
    const float stopThresholdRad = 2.0f * kDegToRad;
    const float speed = std::clamp(settings.catchupSpeedRadPerSec, 0.5f, 12.0f);

    // During 2D Theater (menus/cutscenes), suppress floating VR HUD and NEVER hide original UI!
    if (theaterModeActive) {
        out.renderVrHudLayer = false;
        out.requestHideOriginalGameHud = false;
        return out;
    }

    // Safe original-HUD policy: ONLY hide original PC HUD if separation+restoration is verified
    out.requestHideOriginalGameHud = settings.hideOriginalHud && selectiveSeparationVerified;
    out.renderVrHudLayer = settings.showVrHud;
    out.opacity = std::clamp(std::isfinite(settings.opacity) ? settings.opacity : 0.92f, 0.05f, 1.0f);

    // Base quad size scaled at nominal 1.6m distance
    out.quadWidthMeters = 1.45f * scale * (dist / 1.6f);
    out.quadHeightMeters = out.quadWidthMeters / aspect;

    if (!VrPoseRig::IsPoseFiniteAndValid(headPose)) {
        out.quadPose = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, vOff, -dist, 3u};
        return out;
    }

    const float headYaw = VrPoseRig::ExtractYawRad(headPose);
    if (!m_initialized || forceRecenter) {
        m_anchoredYawRad = headYaw;
        m_catchingUp = false;
        m_initialized = true;
    } else {
        const float delta = WrapAngleRad(headYaw - m_anchoredYawRad);
        const float absDelta = std::abs(delta);
        if (!m_catchingUp && absDelta > deadzoneRad) {
            m_catchingUp = true;
        }
        if (m_catchingUp) {
            const float step = speed * dt;
            if (absDelta <= stopThresholdRad || absDelta <= step) {
                m_anchoredYawRad = headYaw;
                m_catchingUp = false;
            } else {
                m_anchoredYawRad = WrapAngleRad(m_anchoredYawRad + (delta > 0.0f ? step : -step));
            }
        }
    }

    const float halfYaw = m_anchoredYawRad * 0.5f;
    const float fwdX = -std::sin(m_anchoredYawRad);
    const float fwdZ = -std::cos(m_anchoredYawRad);

    out.isCatchingUp = m_catchingUp;
    out.quadPose.qx = 0.0f;
    out.quadPose.qy = std::sin(halfYaw);
    out.quadPose.qz = 0.0f;
    out.quadPose.qw = std::cos(halfYaw);
    out.quadPose.px = headPose.px + fwdX * dist;
    out.quadPose.py = headPose.py + vOff;
    out.quadPose.pz = headPose.pz + fwdZ * dist;
    out.quadPose.validFlags = 3u;
    return out;
}

void HudLayerController::Reset() {
    m_initialized = false;
    m_catchingUp = false;
    m_anchoredYawRad = 0.0f;
}

} // namespace vrinject
