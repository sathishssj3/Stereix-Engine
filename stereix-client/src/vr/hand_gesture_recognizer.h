#pragma once
// HandGestureRecognizer — Module 2: Dedicated Gesture Recognition Only
//
// Responsibilities:
// - Converts StereixTrackedHandSnapshot (26-joint optical skeleton OR controller analog fallback)
//   into stable, debounced semantic gestures (OPEN_PALM, PINCH, GRAB_FIST, POINT_POKE, AMBIGUOUS).
// - Enforces hysteresis + multi-frame dwell filtering, rejects ambiguous frames, and clears held
//   latches safely upon tracking loss.
// - Strictly decoupled: zero OpenXR calls, zero rendering, zero game object manipulation.

#include <cstdint>
#include "stereix/hand_interaction_abi.h"

namespace vrinject {

struct RecognizedHandGesture {
    StereixHandGesture gesture = STEREIX_GESTURE_NONE;
    float confidence = 0.0f;
    bool pinchHeld = false;
    bool pinchJustPressed = false;
    bool pinchJustReleased = false;
    bool grabHeld = false;
    bool grabJustPressed = false;
    bool grabJustReleased = false;
    bool pokeHeld = false;
    bool pokeJustPressed = false;
    bool pokeJustReleased = false;
    bool ambiguous = false;
    bool trackingLostAbort = false;
    float fingerCurl[5] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }; // thumb, index, middle, ring, little [0..1]
};

class HandGestureRecognizer {
public:
    HandGestureRecognizer() = default;

    RecognizedHandGesture Update(
        uint32_t handIndex,
        const StereixTrackedHandSnapshot& snapshot,
        float dtSeconds);

    void Reset();
    void ResetHand(uint32_t handIndex);

private:
    struct HandState {
        bool pinchHeld = false;
        bool grabHeld = false;
        bool pokeHeld = false;
        StereixHandGesture candidate = STEREIX_GESTURE_NONE;
        uint32_t dwellFrames = 0u;
        float dwellSec = 0.0f;
    };

    HandState m_states[2]{};
};

} // namespace vrinject
