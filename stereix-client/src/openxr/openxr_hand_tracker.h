#pragma once
// OpenXRHandTracker — Module 1: Dedicated Hand Tracking Only
//
// Responsibilities:
// - Optionally acquires 26-joint hand skeletons via XR_EXT_hand_tracking when supported by the runtime/headset.
// - Falls back cleanly to OpenXR controller grip/aim poses + analog trigger/grip when optical hand tracking
//   is unavailable or not enabled.
// - Strictly decoupled: never performs gesture semantics, rendering, or game object control.

#include <cstdint>
#include "stereix/hand_interaction_abi.h"
#include "vr/vr_pose_rig.h"
#include "rendering/openxr/openxr.h"

namespace vrinject {
namespace openxr {

class OpenXRHandTracker {
public:
    OpenXRHandTracker() = default;
    ~OpenXRHandTracker();

    // Non-fatal initialization: returns true if XR_EXT_hand_tracking trackers were created,
    // false if only controller fallback / tracking-unavailable will be used.
    bool Initialize(XrInstance instance, XrSession session);
    void Shutdown();

    bool IsOpticalHandTrackingActive() const { return m_opticalSupported; }

    // Acquires current L/R hand snapshots using optical XR_EXT_hand_tracking first, or controller fallback.
    void LocateHands(
        XrSpace referenceSpace,
        XrTime displayTime,
        const VrHandPoseState& leftCtrlFallback,
        const VrHandPoseState& rightCtrlFallback,
        bool allowControllerFallback,
        StereixTrackedHandSnapshot& outLeft,
        StereixTrackedHandSnapshot& outRight);

    // Pure snapshot builders (unit-tested offline without requiring a live headset/runtime)
    static StereixTrackedHandSnapshot BuildFromOpenXrJoints(
        uint32_t handIndex,
        const XrHandJointLocationEXT* joints,
        uint32_t jointCount,
        uint32_t prevLostFrames);

    static StereixTrackedHandSnapshot BuildFromControllerFallback(
        uint32_t handIndex,
        const VrHandPoseState& ctrlState,
        uint32_t prevLostFrames);

private:
    XrInstance m_instance = XR_NULL_HANDLE;
    XrSession m_session = XR_NULL_HANDLE;
    XrHandTrackerEXT m_handTrackers[2] = { XR_NULL_HANDLE, XR_NULL_HANDLE };

    PFN_xrCreateHandTrackerEXT m_pfnCreateHandTracker = nullptr;
    PFN_xrDestroyHandTrackerEXT m_pfnDestroyHandTracker = nullptr;
    PFN_xrLocateHandJointsEXT m_pfnLocateHandJoints = nullptr;

    uint32_t m_trackingLostFrames[2] = { 0u, 0u };
    bool m_opticalSupported = false;
};

} // namespace openxr
} // namespace vrinject
