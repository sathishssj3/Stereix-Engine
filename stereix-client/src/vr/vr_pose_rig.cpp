#include "vr/vr_pose_rig.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

float WrapAngleRad(float angle) {
    while (angle >  kPi) angle -= 2.0f * kPi;
    while (angle < -kPi) angle += 2.0f * kPi;
    return angle;
}

void QuatMultiply(
    float ax, float ay, float az, float aw,
    float bx, float by, float bz, float bw,
    float& ox, float& oy, float& oz, float& ow) {
    ox = aw * bx + ax * bw + ay * bz - az * by;
    oy = aw * by - ax * bz + ay * bw + az * bx;
    oz = aw * bz + ax * by - ay * bx + az * bw;
    ow = aw * bw - ax * bx - ay * by - az * bz;
}

bool IsFovValid(const StereixFovTangents& f) {
    return std::isfinite(f.tanLeft) && std::isfinite(f.tanRight) &&
           std::isfinite(f.tanDown) && std::isfinite(f.tanUp) &&
           (f.tanRight - f.tanLeft) > 0.01f &&
           (f.tanUp - f.tanDown) > 0.01f;
}
} // namespace

bool VrPoseRig::IsPoseFiniteAndValid(const StereixPose6DOF& pose) {
    if (!std::isfinite(pose.qx) || !std::isfinite(pose.qy) ||
        !std::isfinite(pose.qz) || !std::isfinite(pose.qw) ||
        !std::isfinite(pose.px) || !std::isfinite(pose.py) ||
        !std::isfinite(pose.pz)) {
        return false;
    }
    const float normSq = pose.qx * pose.qx + pose.qy * pose.qy +
                         pose.qz * pose.qz + pose.qw * pose.qw;
    return normSq > 0.25f && normSq < 4.0f;
}

void VrPoseRig::NormalizeQuat(float& qx, float& qy, float& qz, float& qw) {
    const float normSq = qx * qx + qy * qy + qz * qz + qw * qw;
    if (!std::isfinite(normSq) || normSq < 1e-8f) {
        qx = 0.0f; qy = 0.0f; qz = 0.0f; qw = 1.0f;
        return;
    }
    const float inv = 1.0f / std::sqrt(normSq);
    qx *= inv; qy *= inv; qz *= inv; qw *= inv;
}

float VrPoseRig::ExtractYawRad(const StereixPose6DOF& pose) {
    float qx = pose.qx, qy = pose.qy, qz = pose.qz, qw = pose.qw;
    NormalizeQuat(qx, qy, qz, qw);
    // OpenXR forward (-Z) rotated by q:
    const float fx = -2.0f * (qx * qz + qy * qw);
    const float fz = -(1.0f - 2.0f * (qx * qx + qy * qy));
    return std::atan2(-fx, -fz);
}

StereixPose6DOF VrPoseRig::ApplyYawOriginOffset(
    const StereixPose6DOF& raw,
    float originX, float originY, float originZ,
    float originYawRad,
    float additionalYawRad) {
    StereixPose6DOF out = raw;
    NormalizeQuat(out.qx, out.qy, out.qz, out.qw);

    // Rotate relative position around gravity (+Y) by -originYawRad, then apply additional yaw
    const float relYaw = WrapAngleRad(additionalYawRad - originYawRad);
    const float c = std::cos(relYaw);
    const float s = std::sin(relYaw);

    const float dx = raw.px - originX;
    const float dy = raw.py - originY;
    const float dz = raw.pz - originZ;

    // Right-handed Y-up rotation by relYaw
    out.px =  c * dx + s * dz;
    out.py =  dy;
    out.pz = -s * dx + c * dz;

    const float halfYaw = relYaw * 0.5f;
    const float ry = std::sin(halfYaw);
    const float rw = std::cos(halfYaw);

    float oqx, oqy, oqz, oqw;
    QuatMultiply(0.0f, ry, 0.0f, rw, out.qx, out.qy, out.qz, out.qw, oqx, oqy, oqz, oqw);
    NormalizeQuat(oqx, oqy, oqz, oqw);
    out.qx = oqx;
    out.qy = oqy;
    out.qz = oqz;
    out.qw = oqw;
    return out;
}

bool VrPoseRig::PublishFrame(
    int64_t predictedDisplayTimeNs,
    const StereixPose6DOF& rawLeftEye,
    const StereixFovTangents& leftFovTan,
    const StereixPose6DOF& rawRightEye,
    const StereixFovTangents& rightFovTan,
    const VrHandPoseState& rawLeftHand,
    const VrHandPoseState& rawRightHand,
    bool seatedMode) {
    const bool eyesValid = IsPoseFiniteAndValid(rawLeftEye) && IsPoseFiniteAndValid(rawRightEye);

    VrFramePosePacket next = m_published;
    next.framePoseId = m_nextFramePoseId++;
    next.seatedMode = seatedMode;

    if (eyesValid) {
        next.predictedDisplayTimeNs = predictedDisplayTimeNs;
        next.rawEyePose[0] = rawLeftEye;
        next.rawEyePose[1] = rawRightEye;
        NormalizeQuat(next.rawEyePose[0].qx, next.rawEyePose[0].qy, next.rawEyePose[0].qz, next.rawEyePose[0].qw);
        NormalizeQuat(next.rawEyePose[1].qx, next.rawEyePose[1].qy, next.rawEyePose[1].qz, next.rawEyePose[1].qw);

        if (IsFovValid(leftFovTan))  next.eyeFovTan[0] = leftFovTan;
        if (IsFovValid(rightFovTan)) next.eyeFovTan[1] = rightFovTan;

        // Midpoint head pose derived from exact L/R eye poses at the same displayTime
        next.rawHeadPose = next.rawEyePose[0];
        next.rawHeadPose.px = 0.5f * (next.rawEyePose[0].px + next.rawEyePose[1].px);
        next.rawHeadPose.py = 0.5f * (next.rawEyePose[0].py + next.rawEyePose[1].py);
        next.rawHeadPose.pz = 0.5f * (next.rawEyePose[0].pz + next.rawEyePose[1].pz);
        next.rawHeadPose.validFlags = kPoseOrientValid | kPosePosValid;

        const float ipdDx = next.rawEyePose[1].px - next.rawEyePose[0].px;
        const float ipdDy = next.rawEyePose[1].py - next.rawEyePose[0].py;
        const float ipdDz = next.rawEyePose[1].pz - next.rawEyePose[0].pz;
        const float ipd = std::sqrt(ipdDx * ipdDx + ipdDy * ipdDy + ipdDz * ipdDz);
        if (std::isfinite(ipd) && ipd >= 0.045f && ipd <= 0.085f) {
            next.measuredIpdMeters = ipd;
        }

        if (!m_hasOrigin || m_recenterRequested.exchange(false, std::memory_order_acq_rel)) {
            m_originX = next.rawHeadPose.px;
            m_originY = seatedMode ? next.rawHeadPose.py : 0.0f;
            m_originZ = next.rawHeadPose.pz;
            m_originYawRad = ExtractYawRad(next.rawHeadPose);
            m_hasOrigin = true;
        }

        const float addYaw = m_additionalYawRad.load(std::memory_order_acquire);
        next.smoothTurnYawRad = addYaw;
        next.calibratedHeadPose = ApplyYawOriginOffset(
            next.rawHeadPose, m_originX, m_originY, m_originZ, m_originYawRad, addYaw);
        next.trackingValid = true;
    } else {
        // Tracking loss: preserve last valid calibrated pose, mark trackingValid = false
        next.trackingValid = false;
    }

    const float addYaw = m_additionalYawRad.load(std::memory_order_acquire);
    const VrHandPoseState rawHands[2] = { rawLeftHand, rawRightHand };
    auto clamp01 = [](float v) {
        return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
    };
    for (int h = 0; h < 2; ++h) {
        next.hands[h].isTracked = false;
        if (rawHands[h].isTracked && IsPoseFiniteAndValid(rawHands[h].gripPose)) {
            next.hands[h].gripPose = m_hasOrigin
                ? ApplyYawOriginOffset(rawHands[h].gripPose, m_originX, m_originY, m_originZ, m_originYawRad, addYaw)
                : rawHands[h].gripPose;
            next.hands[h].isTracked = true;
        }
        if (rawHands[h].isTracked && IsPoseFiniteAndValid(rawHands[h].aimPose)) {
            next.hands[h].aimPose = m_hasOrigin
                ? ApplyYawOriginOffset(rawHands[h].aimPose, m_originX, m_originY, m_originZ, m_originYawRad, addYaw)
                : rawHands[h].aimPose;
        } else if (next.hands[h].isTracked) {
            next.hands[h].aimPose = next.hands[h].gripPose;
        }
        next.hands[h].trigger = next.hands[h].isTracked ? clamp01(rawHands[h].trigger) : 0.0f;
        next.hands[h].grip    = next.hands[h].isTracked ? clamp01(rawHands[h].grip)    : 0.0f;
        next.hands[h].thumb   = next.hands[h].isTracked ? clamp01(rawHands[h].thumb)   : 0.0f;
    }

    // Seqlock write protocol (odd = writer active, even = stable)
    const uint64_t seq = m_seqlock.load(std::memory_order_relaxed);
    m_seqlock.store(seq + 1, std::memory_order_release);
    m_published = next;
    m_seqlock.store(seq + 2, std::memory_order_release);

    if (eyesValid) {
        std::lock_guard<std::mutex> ledgerLock(m_ledgerMutex);
        PoseLedgerEntry& slot = m_poseLedger[next.framePoseId % kPoseLedgerSize];
        slot.poseId = next.framePoseId;
        slot.displayTimeNs = next.predictedDisplayTimeNs;
        slot.rawEyePose[0] = next.rawEyePose[0];
        slot.rawEyePose[1] = next.rawEyePose[1];
        slot.eyeFovTan[0] = next.eyeFovTan[0];
        slot.eyeFovTan[1] = next.eyeFovTan[1];
        slot.valid = true;
        m_latestLedgerPoseId = next.framePoseId;
    }
    return eyesValid;
}

bool VrPoseRig::LookupLedgerPose(
    uint64_t poseId,
    uint64_t maxAgeFrames,
    StereixPose6DOF outEyePose[2],
    uint64_t* outAgeFrames) const {
    if (poseId == 0 || !outEyePose) return false;
    std::lock_guard<std::mutex> ledgerLock(m_ledgerMutex);
    if (m_latestLedgerPoseId < poseId) return false;
    const uint64_t age = m_latestLedgerPoseId - poseId;
    if (age > maxAgeFrames) return false;
    const PoseLedgerEntry& slot = m_poseLedger[poseId % kPoseLedgerSize];
    if (!slot.valid || slot.poseId != poseId) return false;
    outEyePose[0] = slot.rawEyePose[0];
    outEyePose[1] = slot.rawEyePose[1];
    if (outAgeFrames) {
        *outAgeFrames = age;
    }
    return true;
}

VrFramePosePacket VrPoseRig::ReadLatest() const {
    VrFramePosePacket copy{};
    for (int attempt = 0; attempt < 16; ++attempt) {
        const uint64_t seq1 = m_seqlock.load(std::memory_order_acquire);
        if (seq1 & 1u) continue;
        copy = m_published;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t seq2 = m_seqlock.load(std::memory_order_relaxed);
        if (seq1 == seq2) {
            return copy;
        }
    }
    return copy;
}

void VrPoseRig::RequestRecenter() {
    m_recenterRequested.store(true, std::memory_order_release);
}

void VrPoseRig::ApplySnapOrSmoothTurnDeg(float deltaYawDeg) {
    if (!std::isfinite(deltaYawDeg)) return;
    float cur = m_additionalYawRad.load(std::memory_order_acquire);
    m_additionalYawRad.store(WrapAngleRad(cur + deltaYawDeg * kDegToRad), std::memory_order_release);
}

void VrPoseRig::ResetCalibration() {
    m_hasOrigin = false;
    m_originX = m_originY = m_originZ = m_originYawRad = 0.0f;
    m_additionalYawRad.store(0.0f, std::memory_order_release);
    m_recenterRequested.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> ledgerLock(m_ledgerMutex);
    for (auto& slot : m_poseLedger) {
        slot = PoseLedgerEntry{};
    }
    m_latestLedgerPoseId = 0;
}

} // namespace vrinject
