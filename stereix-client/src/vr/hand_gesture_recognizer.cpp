#include "vr/hand_gesture_recognizer.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {

float Clamp01(float v) {
    if (!std::isfinite(v)) return 0.0f;
    return (std::max)(0.0f, (std::min)(1.0f, v));
}

bool IsValidJoint(const StereixTrackedHandSnapshot& s, uint32_t idx) {
    return idx < STEREIX_HAND_JOINT_COUNT && (s.joints[idx].pose.validFlags & 3u) == 3u;
}

float Dist3D(const StereixPose6DOF& a, const StereixPose6DOF& b) {
    const float dx = a.px - b.px;
    const float dy = a.py - b.py;
    const float dz = a.pz - b.pz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float ComputeJointFingerCurl(
    const StereixTrackedHandSnapshot& s,
    uint32_t proxIdx,
    uint32_t interIdx,
    uint32_t distIdx,
    uint32_t tipIdx)
{
    if (!IsValidJoint(s, proxIdx) || !IsValidJoint(s, interIdx) ||
        !IsValidJoint(s, distIdx) || !IsValidJoint(s, tipIdx)) {
        return 0.0f;
    }
    const float seg0 = Dist3D(s.joints[proxIdx].pose, s.joints[interIdx].pose);
    const float seg1 = Dist3D(s.joints[interIdx].pose, s.joints[distIdx].pose);
    const float seg2 = Dist3D(s.joints[distIdx].pose, s.joints[tipIdx].pose);
    const float chainLen = seg0 + seg1 + seg2;
    if (!std::isfinite(chainLen) || chainLen < 0.015f) {
        return 0.0f;
    }
    const float chord = Dist3D(s.joints[proxIdx].pose, s.joints[tipIdx].pose);
    const float straightRatio = Clamp01(chord / chainLen);
    return Clamp01((0.92f - straightRatio) / 0.45f);
}

float ComputeThumbCurl(const StereixTrackedHandSnapshot& s) {
    if (!IsValidJoint(s, 2u) || !IsValidJoint(s, 3u) ||
        !IsValidJoint(s, 4u) || !IsValidJoint(s, 5u)) {
        return 0.0f;
    }
    const float seg0 = Dist3D(s.joints[2u].pose, s.joints[3u].pose);
    const float seg1 = Dist3D(s.joints[3u].pose, s.joints[4u].pose);
    const float seg2 = Dist3D(s.joints[4u].pose, s.joints[5u].pose);
    const float chainLen = seg0 + seg1 + seg2;
    if (!std::isfinite(chainLen) || chainLen < 0.012f) {
        return 0.0f;
    }
    const float chord = Dist3D(s.joints[2u].pose, s.joints[5u].pose);
    const float straightRatio = Clamp01(chord / chainLen);
    return Clamp01((0.92f - straightRatio) / 0.40f);
}

} // namespace

void HandGestureRecognizer::Reset() {
    m_states[0] = {};
    m_states[1] = {};
}

void HandGestureRecognizer::ResetHand(uint32_t handIndex) {
    const uint32_t idx = (handIndex == 1u) ? 1u : 0u;
    m_states[idx] = {};
}

RecognizedHandGesture HandGestureRecognizer::Update(
    uint32_t handIndex,
    const StereixTrackedHandSnapshot& snapshot,
    float dtSeconds)
{
    const uint32_t idx = (handIndex == 1u) ? 1u : 0u;
    HandState& st = m_states[idx];
    RecognizedHandGesture out{};

    const bool trackedValid =
        (snapshot.isTracked != 0u) &&
        (snapshot.trackingSource != STEREIX_HAND_SOURCE_NONE) &&
        std::isfinite(snapshot.confidence) &&
        (snapshot.confidence >= 0.35f) &&
        ((snapshot.palmPose.validFlags & 3u) == 3u || (snapshot.aimPose.validFlags & 3u) == 3u);

    if (!trackedValid) {
        const bool hadHeld = st.pinchHeld || st.grabHeld || st.pokeHeld;
        out.pinchJustReleased = st.pinchHeld;
        out.grabJustReleased = st.grabHeld;
        out.pokeJustReleased = st.pokeHeld;
        out.trackingLostAbort = hadHeld;
        out.gesture = STEREIX_GESTURE_NONE;
        out.confidence = 0.0f;
        st = {};
        return out;
    }

    const float dt = (std::isfinite(dtSeconds) && dtSeconds > 0.0f)
        ? (std::max)(1.0f / 240.0f, (std::min)(0.1f, dtSeconds))
        : (1.0f / 72.0f);
    const float trackConf = Clamp01(snapshot.confidence);

    bool rawPinch = false;
    bool rawGrab = false;
    bool rawPoke = false;
    bool rawConflict = false;

    if (snapshot.hasJoints != 0u) {
        out.fingerCurl[0] = ComputeThumbCurl(snapshot);
        out.fingerCurl[1] = ComputeJointFingerCurl(snapshot, 7u, 8u, 9u, 10u);
        out.fingerCurl[2] = ComputeJointFingerCurl(snapshot, 12u, 13u, 14u, 15u);
        out.fingerCurl[3] = ComputeJointFingerCurl(snapshot, 17u, 18u, 19u, 20u);
        out.fingerCurl[4] = ComputeJointFingerCurl(snapshot, 22u, 23u, 24u, 25u);

        const float graspCurlAvg = (out.fingerCurl[2] + out.fingerCurl[3] + out.fingerCurl[4]) / 3.0f;
        const float grabThresh = st.grabHeld ? 0.45f : 0.72f;
        rawGrab = (graspCurlAvg >= grabThresh) && (out.fingerCurl[1] >= (st.grabHeld ? 0.40f : 0.65f));

        if (IsValidJoint(snapshot, 5u) && IsValidJoint(snapshot, 10u)) {
            const float pinchDist = Dist3D(snapshot.joints[5u].pose, snapshot.joints[10u].pose);
            const float pinchThresh = st.pinchHeld ? 0.040f : 0.025f;
            rawPinch = (pinchDist <= pinchThresh);
        }

        const bool indexExtended = out.fingerCurl[1] < (st.pokeHeld ? 0.40f : 0.30f);
        const bool otherFingersCurled = graspCurlAvg >= (st.pokeHeld ? 0.45f : 0.65f);
        rawPoke = indexExtended && otherFingersCurled && !rawPinch;

        if (!st.pinchHeld && !st.grabHeld && rawPinch && rawGrab) {
            rawConflict = true;
        }
    } else {
        const float trig = Clamp01(snapshot.triggerAnalog);
        const float grip = Clamp01(snapshot.gripAnalog);
        const float thumb = Clamp01(snapshot.thumbAnalog);

        const float pinchThresh = st.pinchHeld ? 0.45f : 0.75f;
        const float grabThresh = st.grabHeld ? 0.45f : 0.72f;
        rawPinch = (trig >= pinchThresh);
        rawGrab = (grip >= grabThresh);
        rawPoke = !rawGrab && !rawPinch && (trig >= (st.pokeHeld ? 0.25f : 0.35f));

        if (!st.pinchHeld && !st.grabHeld && rawPinch && rawGrab && std::fabs(trig - grip) < 0.25f) {
            rawConflict = true;
        } else if (rawPinch && rawGrab && !st.pinchHeld && !st.grabHeld) {
            if (grip > trig) rawPinch = false;
            else rawGrab = false;
        }

        out.fingerCurl[0] = thumb;
        out.fingerCurl[1] = trig;
        out.fingerCurl[2] = grip;
        out.fingerCurl[3] = grip;
        out.fingerCurl[4] = grip;
    }

    // Ambiguous low-confidence or conflicting optical gestures never trigger fresh press edges
    if (trackConf < 0.55f || rawConflict) {
        out.ambiguous = true;
        out.gesture = STEREIX_GESTURE_AMBIGUOUS;
        out.confidence = trackConf;
        out.pinchJustReleased = st.pinchHeld;
        out.grabJustReleased = st.grabHeld;
        out.pokeJustReleased = st.pokeHeld;
        st.pinchHeld = false;
        st.grabHeld = false;
        st.pokeHeld = false;
        st.candidate = STEREIX_GESTURE_NONE;
        st.dwellFrames = 0u;
        st.dwellSec = 0.0f;
        return out;
    }

    StereixHandGesture targetGesture = STEREIX_GESTURE_OPEN_PALM;
    if (rawGrab && (!st.pinchHeld || !rawPinch)) {
        targetGesture = STEREIX_GESTURE_GRAB_FIST;
    } else if (rawPinch) {
        targetGesture = STEREIX_GESTURE_PINCH;
    } else if (rawPoke) {
        targetGesture = STEREIX_GESTURE_POINT_POKE;
    }

    if (st.candidate == targetGesture) {
        ++st.dwellFrames;
        st.dwellSec += dt;
    } else {
        st.candidate = targetGesture;
        st.dwellFrames = 1u;
        st.dwellSec = dt;
    }

    const bool dwellPassed = (st.dwellFrames >= 2u && st.dwellSec >= 0.020f);
    const bool prevPinch = st.pinchHeld;
    const bool prevGrab = st.grabHeld;
    const bool prevPoke = st.pokeHeld;

    bool nextPinch = prevPinch && rawPinch;
    bool nextGrab = prevGrab && rawGrab;
    bool nextPoke = prevPoke && rawPoke;

    if (dwellPassed) {
        nextPinch = (targetGesture == STEREIX_GESTURE_PINCH);
        nextGrab = (targetGesture == STEREIX_GESTURE_GRAB_FIST);
        nextPoke = (targetGesture == STEREIX_GESTURE_POINT_POKE);
    }

    out.pinchHeld = nextPinch;
    out.grabHeld = nextGrab;
    out.pokeHeld = nextPoke;
    out.pinchJustPressed = (!prevPinch && nextPinch);
    out.pinchJustReleased = (prevPinch && !nextPinch);
    out.grabJustPressed = (!prevGrab && nextGrab);
    out.grabJustReleased = (prevGrab && !nextGrab);
    out.pokeJustPressed = (!prevPoke && nextPoke);
    out.pokeJustReleased = (prevPoke && !nextPoke);

    if (nextGrab) out.gesture = STEREIX_GESTURE_GRAB_FIST;
    else if (nextPinch) out.gesture = STEREIX_GESTURE_PINCH;
    else if (nextPoke) out.gesture = STEREIX_GESTURE_POINT_POKE;
    else out.gesture = STEREIX_GESTURE_OPEN_PALM;

    out.confidence = trackConf;

    st.pinchHeld = nextPinch;
    st.grabHeld = nextGrab;
    st.pokeHeld = nextPoke;
    return out;
}

} // namespace vrinject
