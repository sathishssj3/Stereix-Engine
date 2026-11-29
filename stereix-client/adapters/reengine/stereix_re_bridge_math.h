#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include "stereix/engine_adapter_abi.h"

namespace stereix::re_bridge {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct alignas(16) Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

struct FppPresetOffsets {
    bool enabled = false;
    float forwardMeters = 0.0f;
    float upMeters = 0.0f;
    float rightMeters = 0.0f;
    float fovDeltaDeg = 0.0f;
};

struct GameplayBasis {
    Vec3 flatForward{0.0f, 0.0f, -1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
};

struct ComputedFppCamera {
    Vec3 eyePos{};
    Vec3 lookAtPos{};
    float fovDeg = 75.0f;
    float rollDeg = 0.0f;
    bool applied = false;
};

inline bool IsFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline Vec3 Add(const Vec3& a, const Vec3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline Vec3 Sub(const Vec3& a, const Vec3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 Scale(const Vec3& v, float s) {
    return {v.x * s, v.y * s, v.z * s};
}

inline float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline Vec3 Normalize(const Vec3& v, const Vec3& fallback = {0.0f, 0.0f, -1.0f}) {
    const float lenSq = Dot(v, v);
    if (!std::isfinite(lenSq) || lenSq <= 1e-10f) {
        return fallback;
    }
    const float invLen = 1.0f / std::sqrt(lenSq);
    return {v.x * invLen, v.y * invLen, v.z * invLen};
}

inline Quat NormalizeQuat(float qx, float qy, float qz, float qw) {
    if (!std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || !std::isfinite(qw)) {
        return {};
    }
    const float lenSq = qx * qx + qy * qy + qz * qz + qw * qw;
    if (lenSq <= 1e-10f) {
        return {};
    }
    const float invLen = 1.0f / std::sqrt(lenSq);
    return {qx * invLen, qy * invLen, qz * invLen, qw * invLen};
}

inline Vec3 RotateByQuat(const Quat& q, const Vec3& v) {
    const Vec3 qv{q.x, q.y, q.z};
    const Vec3 t = Scale(Cross(qv, v), 2.0f);
    return Add(v, Add(Scale(t, q.w), Cross(qv, t)));
}

inline FppPresetOffsets PresetOffsetsForMode(uint32_t preset) {
    switch (preset) {
        case 1u: // Close
            return {true, 0.06f, 0.055f, 0.0f, 16.0f};
        case 2u: // Eyes (default balanced eye socket + visible hands/katana)
            return {true, 0.105f, 0.075f, 0.0f, 18.0f};
        case 3u: // Wide
            return {true, 0.145f, 0.095f, 0.0f, 22.0f};
        default: // 0 = OffThirdPerson
            return {};
    }
}

inline GameplayBasis ComputeGameplayBasis(
    const Vec3& origEye,
    const Vec3& origLookAt,
    const Vec3& lastValidFlatForward = {0.0f, 0.0f, -1.0f}) {
    GameplayBasis basis{};
    const Vec3 delta = Sub(origLookAt, origEye);
    const float horizSq = delta.x * delta.x + delta.z * delta.z;
    if (std::isfinite(horizSq) && horizSq > 1e-6f) {
        const float invLen = 1.0f / std::sqrt(horizSq);
        basis.flatForward = {delta.x * invLen, 0.0f, delta.z * invLen};
    } else {
        basis.flatForward = Normalize({lastValidFlatForward.x, 0.0f, lastValidFlatForward.z}, {0.0f, 0.0f, -1.0f});
    }
    // RE Engine & OpenXR share right-handed Y-up coordinates (+Y up, camera forward = -Z -> right = fwd x up)
    basis.up = {0.0f, 1.0f, 0.0f};
    basis.right = Normalize(Cross(basis.flatForward, basis.up), {1.0f, 0.0f, 0.0f});
    return basis;
}

inline ComputedFppCamera ComputeFirstPersonCamera(
    const Vec3& origEye,
    const Vec3& origLookAt,
    float origFovDeg,
    float origRollDeg,
    bool hasHeadAnchor,
    const Vec3& headAnchorPos,
    uint32_t requestFirstPerson,
    const StereixPose6DOF& hmdPose,
    bool& hasNeutralHmdPos,
    Vec3& neutralHmdPos,
    Vec3& lastValidFlatForward,
    bool hasVerticalEnable = false,
    bool verticalEnable = true) {
    (void)origRollDeg;
    ComputedFppCamera out{};
    const FppPresetOffsets preset = PresetOffsetsForMode(requestFirstPerson);
    if (!preset.enabled || !IsFiniteVec3(origEye) || !IsFiniteVec3(origLookAt)) {
        return out;
    }

    const GameplayBasis basis = ComputeGameplayBasis(origEye, origLookAt, lastValidFlatForward);
    lastValidFlatForward = basis.flatForward;

    const bool hmdOriValid = (hmdPose.validFlags & 1u) != 0u;
    const Quat qHmd = hmdOriValid
        ? NormalizeQuat(hmdPose.qx, hmdPose.qy, hmdPose.qz, hmdPose.qw)
        : Quat{};

    // OpenXR local HMD basis: forward = -Z, up = +Y
    const Vec3 hmdLocalFwd = RotateByQuat(qHmd, {0.0f, 0.0f, -1.0f});
    const Vec3 hmdLocalUp = RotateByQuat(qHmd, {0.0f, 1.0f, 0.0f});

    // Map OpenXR local basis (right = +X, up = +Y, back = +Z = -flatForward) into RE world
    const Vec3 worldBack = Scale(basis.flatForward, -1.0f);
    auto localToWorldDir = [&](const Vec3& d) {
        return Add(
            Scale(basis.right, d.x),
            Add(Scale(basis.up, d.y), Scale(worldBack, d.z)));
    };

    const Vec3 worldLookDir = Normalize(localToWorldDir(hmdLocalFwd), basis.flatForward);
    const Vec3 worldHmdUp = Normalize(localToWorldDir(hmdLocalUp), basis.up);

    // Eye base positioned at player's animated Head bone + calibrated forward/up offsets
    const Vec3 baseAnchor = hasHeadAnchor && IsFiniteVec3(headAnchorPos) ? headAnchorPos : origEye;
    Vec3 eyePos = Add(
        baseAnchor,
        Add(Scale(basis.flatForward, preset.forwardMeters),
            Add(Scale(basis.up, preset.upMeters), Scale(basis.right, preset.rightMeters))));

    // 6DOF HMD positional tracking relative to seated/standing neutral origin (guards STAGE floor offset)
    const bool hmdPosValid = (hmdPose.validFlags & 2u) != 0u;
    const Vec3 rawHmdPos{hmdPose.px, hmdPose.py, hmdPose.pz};
    if (hmdPosValid && IsFiniteVec3(rawHmdPos)) {
        const Vec3 deltaCheck = Sub(rawHmdPos, neutralHmdPos);
        if (!hasNeutralHmdPos || Dot(deltaCheck, deltaCheck) > 1.44f) {
            neutralHmdPos = rawHmdPos;
            hasNeutralHmdPos = true;
        }
        const Vec3 rawRel = Sub(rawHmdPos, neutralHmdPos);
        const Vec3 clampedRel{
            std::clamp(rawRel.x, -0.45f, 0.45f),
            std::clamp(rawRel.y, -0.60f, 0.45f),
            std::clamp(rawRel.z, -0.45f, 0.45f)
        };
        eyePos = Add(eyePos, localToWorldDir(clampedRel));
    }

    // Horizon-relative HMD roll angle in degrees
    float rollDeg = 0.0f;
    const Vec3 camRightHorizonRaw = Cross(worldLookDir, basis.up);
    if (Dot(camRightHorizonRaw, camRightHorizonRaw) > 1e-6f) {
        const Vec3 camRightHorizon = Normalize(camRightHorizonRaw, basis.right);
        const Vec3 camUpHorizon = Normalize(Cross(camRightHorizon, worldLookDir), basis.up);
        const float rx = Dot(worldHmdUp, camRightHorizon);
        const float uy = Dot(worldHmdUp, camUpHorizon);
        constexpr float kRadToDeg = 57.29577951308232f;
        rollDeg = std::clamp(-std::atan2(rx, uy) * kRadToDeg, -65.0f, 65.0f);
    }

    // Expand narrow third-person FOV so periphery & katana/gauntlet stay naturally framed
    const float safeOrigFov = (std::isfinite(origFovDeg) && origFovDeg > 20.0f && origFovDeg < 130.0f)
        ? origFovDeg
        : 55.0f;
    const bool treatAsVerticalFov = hasVerticalEnable ? verticalEnable : (safeOrigFov < 68.0f);
    const float minFov = treatAsVerticalFov ? 66.0f : 90.0f;
    const float maxFov = treatAsVerticalFov ? 82.0f : 110.0f;
    const float targetFov = std::clamp(safeOrigFov + preset.fovDeltaDeg, minFov, maxFov);

    out.eyePos = eyePos;
    out.lookAtPos = Add(eyePos, Scale(worldLookDir, 2.0f));
    out.fovDeg = targetFov;
    out.rollDeg = rollDeg;
    out.applied = IsFiniteVec3(out.eyePos) && IsFiniteVec3(out.lookAtPos);
    return out;
}

inline bool ShouldHideAccessoryName(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    std::string lower;
    lower.reserve(name.size());
    for (unsigned char ch : name) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }

    // Never hide player arms, hands, gauntlets, or weapons
    constexpr std::string_view kKeepTokens[] = {
        "arm", "hand", "gauntlet", "wrist", "finger", "sleeve", "glove",
        "katana", "sword", "weapon", "blade", "sheath", "scabbard", "oni"
    };
    for (const auto token : kKeepTokens) {
        if (lower.find(token) != std::string_view::npos) {
            return false;
        }
    }

    // Hide head, hair, face, eyes, and high-collar cloth objects that obstruct FPP view
    constexpr std::string_view kHideTokens[] = {
        "head", "face", "hair", "eyeball", "eye_", "_eye", "teeth", "tooth",
        "jaw", "tongue", "beard", "brow", "lash", "hat", "helm", "mask",
        "hood", "scarf", "cape", "mantle", "cloak"
    };
    for (const auto token : kHideTokens) {
        if (lower.find(token) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

} // namespace stereix::re_bridge
