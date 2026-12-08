#include "openxr/openxr_hand_tracker.h"
#include "core/logger.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vrinject {
namespace openxr {

namespace {

bool IsPoseValidFinite(const XrPosef& p) {
    const float qx = p.orientation.x;
    const float qy = p.orientation.y;
    const float qz = p.orientation.z;
    const float qw = p.orientation.w;
    if (!std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || !std::isfinite(qw) ||
        !std::isfinite(p.position.x) || !std::isfinite(p.position.y) || !std::isfinite(p.position.z)) {
        return false;
    }
    const float normSq = qx * qx + qy * qy + qz * qz + qw * qw;
    return normSq >= 0.25f && normSq <= 4.0f;
}

StereixPose6DOF ToValidPose6Dof(const XrPosef& xp) {
    StereixPose6DOF out{};
    out.qx = xp.orientation.x;
    out.qy = xp.orientation.y;
    out.qz = xp.orientation.z;
    out.qw = xp.orientation.w;
    VrPoseRig::NormalizeQuat(out.qx, out.qy, out.qz, out.qw);
    out.px = xp.position.x;
    out.py = xp.position.y;
    out.pz = xp.position.z;
    out.validFlags = 3u;
    return out;
}

float Clamp01(float v) {
    if (!std::isfinite(v)) return 0.0f;
    return (std::max)(0.0f, (std::min)(1.0f, v));
}

} // namespace

OpenXRHandTracker::~OpenXRHandTracker() {
    Shutdown();
}

bool OpenXRHandTracker::Initialize(XrInstance instance, XrSession session) {
    Shutdown();
    m_instance = instance;
    m_session = session;
    if (instance == XR_NULL_HANDLE || session == XR_NULL_HANDLE) {
        return false;
    }

    xrGetInstanceProcAddr(instance, "xrCreateHandTrackerEXT",
                          reinterpret_cast<PFN_xrVoidFunction*>(&m_pfnCreateHandTracker));
    xrGetInstanceProcAddr(instance, "xrDestroyHandTrackerEXT",
                          reinterpret_cast<PFN_xrVoidFunction*>(&m_pfnDestroyHandTracker));
    xrGetInstanceProcAddr(instance, "xrLocateHandJointsEXT",
                          reinterpret_cast<PFN_xrVoidFunction*>(&m_pfnLocateHandJoints));

    if (!m_pfnCreateHandTracker || !m_pfnDestroyHandTracker || !m_pfnLocateHandJoints) {
        LOG_INFO("OpenXRHandTracker: XR_EXT_hand_tracking procs unavailable; controller pose fallback ready.");
        return false;
    }

    const XrHandEXT hands[2] = { XR_HAND_LEFT_EXT, XR_HAND_RIGHT_EXT };
    uint32_t createdCount = 0u;
    for (int i = 0; i < 2; ++i) {
        XrHandTrackerCreateInfoEXT ci{ XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT };
        ci.hand = hands[i];
        ci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
        XrResult res = m_pfnCreateHandTracker(session, &ci, &m_handTrackers[i]);
        if (XR_SUCCEEDED(res) && m_handTrackers[i] != XR_NULL_HANDLE) {
            ++createdCount;
        } else {
            m_handTrackers[i] = XR_NULL_HANDLE;
        }
    }

    m_opticalSupported = (createdCount > 0u);
    if (m_opticalSupported) {
        LOG_INFO("OpenXRHandTracker: Initialized XR_EXT_hand_tracking (%u/2 hands active).", createdCount);
    } else {
        LOG_INFO("OpenXRHandTracker: System reported no optical hand trackers; using controller fallback when tracked.");
    }
    return m_opticalSupported;
}

void OpenXRHandTracker::Shutdown() {
    if (m_pfnDestroyHandTracker) {
        for (int i = 0; i < 2; ++i) {
            if (m_handTrackers[i] != XR_NULL_HANDLE) {
                m_pfnDestroyHandTracker(m_handTrackers[i]);
                m_handTrackers[i] = XR_NULL_HANDLE;
            }
        }
    } else {
        m_handTrackers[0] = XR_NULL_HANDLE;
        m_handTrackers[1] = XR_NULL_HANDLE;
    }
    m_pfnCreateHandTracker = nullptr;
    m_pfnDestroyHandTracker = nullptr;
    m_pfnLocateHandJoints = nullptr;
    m_instance = XR_NULL_HANDLE;
    m_session = XR_NULL_HANDLE;
    m_opticalSupported = false;
    m_trackingLostFrames[0] = 0u;
    m_trackingLostFrames[1] = 0u;
}

StereixTrackedHandSnapshot OpenXRHandTracker::BuildFromOpenXrJoints(
    uint32_t handIndex,
    const XrHandJointLocationEXT* joints,
    uint32_t jointCount,
    uint32_t prevLostFrames)
{
    StereixTrackedHandSnapshot out{};
    out.handIndex = (handIndex == 1u) ? 1u : 0u;
    out.trackingSource = STEREIX_HAND_SOURCE_OPENXR_EXT_HAND_TRACKING;
    out.trackingLostFrames = prevLostFrames;

    if (!joints || jointCount < STEREIX_HAND_JOINT_COUNT) {
        out.isTracked = 0u;
        out.confidence = 0.0f;
        out.trackingLostFrames = prevLostFrames + 1u;
        return out;
    }

    uint32_t trackedJoints = 0u;
    for (uint32_t j = 0u; j < STEREIX_HAND_JOINT_COUNT; ++j) {
        const auto flags = joints[j].locationFlags;
        const bool oriOk = (flags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
        const bool posOk = (flags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
        const bool trackedBit = (flags & (XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT)) != 0;
        if (oriOk && posOk && IsPoseValidFinite(joints[j].pose)) {
            out.joints[j].pose = ToValidPose6Dof(joints[j].pose);
            out.joints[j].radiusMeters = (std::isfinite(joints[j].radius) && joints[j].radius > 0.0f)
                ? joints[j].radius : 0.01f;
            if (trackedBit) {
                ++trackedJoints;
            }
        } else {
            out.joints[j].pose = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u};
            out.joints[j].radiusMeters = 0.0f;
        }
    }

    const bool palmOk = (out.joints[XR_HAND_JOINT_PALM_EXT].pose.validFlags & 3u) == 3u;
    const bool thumbOk = (out.joints[XR_HAND_JOINT_THUMB_TIP_EXT].pose.validFlags & 3u) == 3u;
    const bool indexOk = (out.joints[XR_HAND_JOINT_INDEX_TIP_EXT].pose.validFlags & 3u) == 3u;

    if (!palmOk || trackedJoints < 8u) {
        out.isTracked = 0u;
        out.hasJoints = 0u;
        out.confidence = 0.0f;
        out.trackingLostFrames = prevLostFrames + 1u;
        return out;
    }

    out.isTracked = 1u;
    out.hasJoints = 1u;
    out.trackingLostFrames = 0u;
    out.confidence = Clamp01(static_cast<float>(trackedJoints) / static_cast<float>(STEREIX_HAND_JOINT_COUNT));
    out.palmPose = out.joints[XR_HAND_JOINT_PALM_EXT].pose;
    out.aimPose = indexOk ? out.joints[XR_HAND_JOINT_INDEX_TIP_EXT].pose : out.palmPose;

    if (thumbOk && indexOk) {
        const auto& t = out.joints[XR_HAND_JOINT_THUMB_TIP_EXT].pose;
        const auto& idx = out.joints[XR_HAND_JOINT_INDEX_TIP_EXT].pose;
        out.pinchPose = out.palmPose;
        out.pinchPose.px = 0.5f * (t.px + idx.px);
        out.pinchPose.py = 0.5f * (t.py + idx.py);
        out.pinchPose.pz = 0.5f * (t.pz + idx.pz);
        out.pinchPose.validFlags = 3u;
    } else {
        out.pinchPose = out.aimPose;
    }
    return out;
}

StereixTrackedHandSnapshot OpenXRHandTracker::BuildFromControllerFallback(
    uint32_t handIndex,
    const VrHandPoseState& ctrlState,
    uint32_t prevLostFrames)
{
    StereixTrackedHandSnapshot out{};
    out.handIndex = (handIndex == 1u) ? 1u : 0u;
    out.trackingSource = STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK;
    out.triggerAnalog = Clamp01(ctrlState.trigger);
    out.gripAnalog = Clamp01(ctrlState.grip);
    out.thumbAnalog = Clamp01(ctrlState.thumb);

    const bool gripValid = VrPoseRig::IsPoseFiniteAndValid(ctrlState.gripPose);
    const bool aimValid = VrPoseRig::IsPoseFiniteAndValid(ctrlState.aimPose);
    if (!ctrlState.isTracked || (!gripValid && !aimValid)) {
        out.isTracked = 0u;
        out.confidence = 0.0f;
        out.trackingLostFrames = prevLostFrames + 1u;
        return out;
    }

    out.isTracked = 1u;
    out.trackingLostFrames = 0u;
    out.confidence = (gripValid && aimValid) ? 1.0f : 0.85f;
    out.palmPose = gripValid ? ctrlState.gripPose : ctrlState.aimPose;
    out.aimPose = aimValid ? ctrlState.aimPose : ctrlState.gripPose;
    out.pinchPose = out.aimPose;
    return out;
}

void OpenXRHandTracker::LocateHands(
    XrSpace referenceSpace,
    XrTime displayTime,
    const VrHandPoseState& leftCtrlFallback,
    const VrHandPoseState& rightCtrlFallback,
    bool allowControllerFallback,
    StereixTrackedHandSnapshot& outLeft,
    StereixTrackedHandSnapshot& outRight)
{
    const VrHandPoseState ctrls[2] = { leftCtrlFallback, rightCtrlFallback };
    StereixTrackedHandSnapshot* outs[2] = { &outLeft, &outRight };

    for (uint32_t i = 0u; i < 2u; ++i) {
        StereixTrackedHandSnapshot snap{};
        snap.handIndex = i;
        bool gotOptical = false;

        if (m_opticalSupported && m_pfnLocateHandJoints && m_handTrackers[i] != XR_NULL_HANDLE &&
            referenceSpace != XR_NULL_HANDLE && displayTime > 0) {
            XrHandJointLocationEXT jointLocs[STEREIX_HAND_JOINT_COUNT]{};
            XrHandJointLocationsEXT locations{ XR_TYPE_HAND_JOINT_LOCATIONS_EXT };
            locations.jointCount = STEREIX_HAND_JOINT_COUNT;
            locations.jointLocations = jointLocs;

            XrHandJointsLocateInfoEXT locateInfo{ XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT };
            locateInfo.baseSpace = referenceSpace;
            locateInfo.time = displayTime;

            if (XR_SUCCEEDED(m_pfnLocateHandJoints(m_handTrackers[i], &locateInfo, &locations)) &&
                locations.isActive == XR_TRUE) {
                snap = BuildFromOpenXrJoints(i, jointLocs, STEREIX_HAND_JOINT_COUNT, m_trackingLostFrames[i]);
                if (snap.isTracked != 0u) {
                    // Blend optional controller analog channels only when optical skeleton omits them
                    snap.triggerAnalog = Clamp01(ctrls[i].trigger);
                    snap.gripAnalog = Clamp01(ctrls[i].grip);
                    snap.thumbAnalog = Clamp01(ctrls[i].thumb);
                    gotOptical = true;
                }
            }
        }

        if (!gotOptical) {
            if (allowControllerFallback) {
                snap = BuildFromControllerFallback(i, ctrls[i], m_trackingLostFrames[i]);
            } else {
                snap.trackingSource = STEREIX_HAND_SOURCE_NONE;
                snap.isTracked = 0u;
                snap.confidence = 0.0f;
                snap.trackingLostFrames = m_trackingLostFrames[i] + 1u;
            }
        }

        m_trackingLostFrames[i] = snap.trackingLostFrames;
        *outs[i] = snap;
    }
}

} // namespace openxr
} // namespace vrinject
