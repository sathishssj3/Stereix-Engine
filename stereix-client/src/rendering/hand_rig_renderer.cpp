#include "rendering/hand_rig_renderer.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {

float Clamp01(float v) {
    if (!std::isfinite(v)) return 0.0f;
    return (std::max)(0.0f, (std::min)(1.0f, v));
}

bool HasValidPose(const StereixPose6DOF& p) {
    return (p.validFlags & 3u) == 3u &&
           std::isfinite(p.qx) && std::isfinite(p.qy) && std::isfinite(p.qz) && std::isfinite(p.qw) &&
           std::isfinite(p.px) && std::isfinite(p.py) && std::isfinite(p.pz);
}

} // namespace

void HandRigRenderer::Reset() {
    m_smoothedAlpha[0] = 0.0f;
    m_smoothedAlpha[1] = 0.0f;
    for (int h = 0; h < 2; ++h) {
        m_lastValidPose[h] = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u };
        for (int c = 0; c < 3; ++c) {
            m_smoothedCurl[h][c] = 0.0f;
        }
    }
}

HandRigVisualFrame HandRigRenderer::BuildVisualFrame(
    bool optInEnabled,
    const StereixTrackedHandSnapshot hands[2],
    const RecognizedHandGesture gestures[2],
    const bool confirmedGrabbed[2],
    const bool confirmedHover[2],
    float dtSeconds)
{
    HandRigVisualFrame out{};
    out.enabled = optInEnabled;

    const float dt = (std::isfinite(dtSeconds) && dtSeconds > 0.0f)
        ? (std::max)(1.0f / 240.0f, (std::min)(0.1f, dtSeconds))
        : (1.0f / 72.0f);
    const float fadeOutStep = dt * 6.0f; // Fade cleanly within ~165ms on tracking loss
    const float curlAlpha = 1.0f - std::exp(-18.0f * dt);

    for (int i = 0; i < 2; ++i) {
        const bool tracked = optInEnabled &&
                             (hands[i].isTracked != 0u) &&
                             (hands[i].trackingSource != STEREIX_HAND_SOURCE_NONE);
        StereixPose6DOF chosenPose = hands[i].palmPose;
        if (!HasValidPose(chosenPose)) {
            chosenPose = hands[i].aimPose;
        }
        const bool poseOk = tracked && HasValidPose(chosenPose);

        if (poseOk) {
            m_lastValidPose[i] = chosenPose;
            m_smoothedAlpha[i] = 1.0f;
        } else {
            m_smoothedAlpha[i] = (std::max)(0.0f, m_smoothedAlpha[i] - fadeOutStep);
        }

        const float targetTrig = (hands[i].hasJoints != 0u)
            ? Clamp01(gestures[i].fingerCurl[1])
            : Clamp01(hands[i].triggerAnalog);
        const float targetGrip = (hands[i].hasJoints != 0u)
            ? Clamp01((gestures[i].fingerCurl[2] + gestures[i].fingerCurl[3] + gestures[i].fingerCurl[4]) / 3.0f)
            : Clamp01(hands[i].gripAnalog);
        const float targetThumb = (hands[i].hasJoints != 0u)
            ? Clamp01(gestures[i].fingerCurl[0])
            : Clamp01(hands[i].thumbAnalog);

        m_smoothedCurl[i][0] += (targetTrig - m_smoothedCurl[i][0]) * curlAlpha;
        m_smoothedCurl[i][1] += (targetGrip - m_smoothedCurl[i][1]) * curlAlpha;
        m_smoothedCurl[i][2] += (targetThumb - m_smoothedCurl[i][2]) * curlAlpha;

        HandRigHandVisual& hv = out.hands[i];
        hv.alpha = m_smoothedAlpha[i];
        hv.visible = optInEnabled && (hv.alpha > 0.02f) && HasValidPose(m_lastValidPose[i]);
        hv.rigPose = hv.visible ? m_lastValidPose[i] : StereixPose6DOF{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u };
        hv.triggerCurl = m_smoothedCurl[i][0];
        hv.gripCurl = m_smoothedCurl[i][1];
        hv.thumbCurl = m_smoothedCurl[i][2];

        // Strictly never display a confirmed-grab visual unless tracking is live AND adapter confirmed it.
        hv.showHoverHighlight = poseOk && confirmedHover[i] && !confirmedGrabbed[i];
        hv.showConfirmedGrabVisual = poseOk && confirmedGrabbed[i];

        if (hv.showConfirmedGrabVisual) {
            // Subtle teal confirmation tint for game-confirmed hold
            hv.tintRgb[0] = 0.72f; hv.tintRgb[1] = 0.96f; hv.tintRgb[2] = 0.88f;
        } else if (hv.showHoverHighlight) {
            // Soft amber hover tint for valid interactive target
            hv.tintRgb[0] = 0.98f; hv.tintRgb[1] = 0.90f; hv.tintRgb[2] = 0.70f;
        } else {
            hv.tintRgb[0] = 0.88f; hv.tintRgb[1] = 0.90f; hv.tintRgb[2] = 0.92f;
        }
    }

    return out;
}

} // namespace vrinject
