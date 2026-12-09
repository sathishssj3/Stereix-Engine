#pragma once
// HandRigRenderer — Module 3: Dedicated Visual Hand Rig Presentation State
//
// Responsibilities:
// - Translates tracked hand snapshots, recognized finger curls, and game-confirmed interaction
//   flags into coherent visual state rendered identically into BOTH Left and Right eye views.
// - Never fakes a confirmed-grab visual when the game adapter has not confirmed a grab.
// - Smoothly fades hand visibility to 0 on tracking loss without leaving frozen phantom hands.
// - Strictly decoupled: zero OpenXR API calls, zero memory writes into game physics/objects.

#include <cstdint>
#include "stereix/hand_interaction_abi.h"
#include "vr/hand_gesture_recognizer.h"

namespace vrinject {

struct HandRigHandVisual {
    bool  visible = false;
    float alpha = 0.0f;
    StereixPose6DOF rigPose{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u };
    float triggerCurl = 0.0f;
    float gripCurl = 0.0f;
    float thumbCurl = 0.0f;
    bool  showHoverHighlight = false;
    bool  showConfirmedGrabVisual = false; // TRUE ONLY when game adapter confirmed hold
    float tintRgb[3] = { 0.88f, 0.90f, 0.92f };
};

struct HandRigVisualFrame {
    bool enabled = false;
    HandRigHandVisual hands[2]{}; // 0 = left, 1 = right
};

class HandRigRenderer {
public:
    HandRigRenderer() = default;

    HandRigVisualFrame BuildVisualFrame(
        bool optInEnabled,
        const StereixTrackedHandSnapshot hands[2],
        const RecognizedHandGesture gestures[2],
        const bool confirmedGrabbed[2],
        const bool confirmedHover[2],
        float dtSeconds);

    void Reset();

private:
    float m_smoothedAlpha[2] = { 0.0f, 0.0f };
    float m_smoothedCurl[2][3] = {};
    StereixPose6DOF m_lastValidPose[2] = {
        { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u },
        { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u }
    };
};

} // namespace vrinject
