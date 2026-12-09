#pragma once
// VrPoseRig — Coherent 6DOF OpenXR Pose Acquisition, Atomic Seqlock Packet & Seated/Standing Recenter
//
// Layer 1 Universal Core:
// - Latches head pose, L/R eye poses & asymmetric FOVs, and L/R hand grip + aim poses
//   at ONE single predictedDisplayTime inside a lock-free seqlock packet.
// - Never confuses HMD 6DOF tracking with in-game 6DOF camera control.

#include <atomic>
#include <cstdint>
#include <mutex>
#include "stereix/engine_adapter_abi.h"

namespace vrinject {

struct VrHandPoseState {
    StereixPose6DOF gripPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u};
    StereixPose6DOF aimPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u};
    bool isTracked = false;
    float trigger = 0.0f; // 0..1 index trigger analog curl
    float grip = 0.0f;    // 0..1 grip analog curl
    float thumb = 0.0f;   // 0..1 thumb/face button curl
};

struct VrFramePosePacket {
    uint64_t framePoseId = 0;
    int64_t  predictedDisplayTimeNs = 0;

    // Raw OpenXR reference-space poses (exact poses submitted to xrEndFrame)
    StereixPose6DOF rawHeadPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u};
    StereixPose6DOF rawEyePose[2] = {
        {0.0f, 0.0f, 0.0f, 1.0f, -0.032f, 0.0f, 0.0f, 0u},
        {0.0f, 0.0f, 0.0f, 1.0f,  0.032f, 0.0f, 0.0f, 0u}
    };
    StereixFovTangents eyeFovTan[2] = {
        {-1.0f, 1.0f, -1.0f, 1.0f},
        {-1.0f, 1.0f, -1.0f, 1.0f}
    };

    // Recentered / calibrated 6DOF poses (for camera/IK consumers)
    StereixPose6DOF calibratedHeadPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0u};
    VrHandPoseState hands[2]; // 0 = left, 1 = right

    float measuredIpdMeters = 0.064f;
    float smoothTurnYawRad = 0.0f;
    bool  seatedMode = false;
    bool  trackingValid = false;
};

class VrPoseRig {
public:
    VrPoseRig() = default;

    // Publish one coherent frame packet (single writer on render/OpenXR thread).
    // Validates finiteness & unit quaternion norms; preserves last good pose on tracking drop.
    bool PublishFrame(
        int64_t predictedDisplayTimeNs,
        const StereixPose6DOF& rawLeftEye,
        const StereixFovTangents& leftFovTan,
        const StereixPose6DOF& rawRightEye,
        const StereixFovTangents& rightFovTan,
        const VrHandPoseState& rawLeftHand,
        const VrHandPoseState& rawRightHand,
        bool seatedMode);

    // Lock-free coherent snapshot read (safe from any reader thread).
    VrFramePosePacket ReadLatest() const;

    // Lookup an earlier OpenXR stereo eye pose pair by monotonic poseId (maxAgeFrames window)
    bool LookupLedgerPose(
        uint64_t poseId,
        uint64_t maxAgeFrames,
        StereixPose6DOF outEyePose[2],
        uint64_t* outAgeFrames = nullptr) const;

    // Gravity-leveled recenter: zeroes horizontal yaw and XYZ origin at current head pose
    // without tilting pitch or roll.
    void RequestRecenter();
    void ApplySnapOrSmoothTurnDeg(float deltaYawDeg);
    void ResetCalibration();

    void SetMenuPointerState(bool active, bool inBounds) {
        m_menuPointerActive.store(active, std::memory_order_release);
        m_menuPointerInBounds.store(inBounds, std::memory_order_release);
    }
    bool IsMenuPointerActive() const { return m_menuPointerActive.load(std::memory_order_acquire); }
    bool IsMenuPointerInBounds() const { return m_menuPointerInBounds.load(std::memory_order_acquire); }

    // Pure math utilities (exposed for deterministic gtest verification)
    static bool IsPoseFiniteAndValid(const StereixPose6DOF& pose);
    static void NormalizeQuat(float& qx, float& qy, float& qz, float& qw);
    static float ExtractYawRad(const StereixPose6DOF& pose);
    static StereixPose6DOF ApplyYawOriginOffset(
        const StereixPose6DOF& raw,
        float originX, float originY, float originZ,
        float originYawRad,
        float additionalYawRad);

private:
    static constexpr uint32_t kPoseOrientValid = 1u << 0;
    static constexpr uint32_t kPosePosValid    = 1u << 1;

    mutable std::atomic<uint64_t> m_seqlock{0};
    VrFramePosePacket m_published{};

    uint64_t m_nextFramePoseId = 1;
    std::atomic<bool> m_recenterRequested{false};
    std::atomic<float> m_additionalYawRad{0.0f};
    std::atomic<bool> m_menuPointerActive{false};
    std::atomic<bool> m_menuPointerInBounds{false};

    static constexpr size_t kPoseLedgerSize = 8;
    struct PoseLedgerEntry {
        uint64_t poseId = 0;
        int64_t  displayTimeNs = 0;
        StereixPose6DOF rawEyePose[2]{};
        StereixFovTangents eyeFovTan[2]{};
        bool valid = false;
    };

    mutable std::mutex m_ledgerMutex;
    PoseLedgerEntry m_poseLedger[kPoseLedgerSize]{};
    uint64_t m_latestLedgerPoseId = 0;

    bool  m_hasOrigin = false;
    float m_originX = 0.0f;
    float m_originY = 0.0f;
    float m_originZ = 0.0f;
    float m_originYawRad = 0.0f;
};

} // namespace vrinject
