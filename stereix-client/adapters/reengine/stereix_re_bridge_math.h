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

struct alignas(16) Mat4 {
    Vec4 row[4];
};

struct WorldHeadResolution {
    bool valid = false;
    bool usedExactEyeMidpoint = false;
    Vec3 worldPos{};
    const char* source = "none";
};

struct CameraScenePolicy {
    bool allowFirstPerson = false;
    uint32_t sceneHint = STEREIX_SCENE_HINT_GAMEPLAY;
    const char* reason = "gameplay";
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
    Quat cameraQuat{};
    float fovDeg = 75.0f;
    float rollDeg = 0.0f;
    bool applied = false;
};

struct StabilizedAnchorState {
    bool initialized = false;
    Vec3 smoothedPos{0.0f, 0.0f, 0.0f};
    bool hasRootY = false;
    float smoothedRootY = 0.0f;
    float smoothedEyeOffsetY = 1.62f;
    float uprightEyeOffsetY = 1.62f;
    float crouchHoldSec = 0.0f;
    float standHoldSec = 0.0f;
    bool crouchActive = false;
    bool standActive = false;
    bool hasLastRootXZ = false;
    float lastRootX = 0.0f;
    float lastRootZ = 0.0f;
    bool hasRootOffsetXZ = false;
    float neutralRootOffsetX = 0.0f;
    float neutralRootOffsetZ = 0.0f;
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

inline Quat NormalizeQuat(const Quat& q) {
    return NormalizeQuat(q.x, q.y, q.z, q.w);
}

inline Quat QuatMul(const Quat& a, const Quat& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

inline Quat QuatFromAxisY(float radians) {
    const float half = 0.5f * radians;
    return {0.0f, std::sin(half), 0.0f, std::cos(half)};
}

inline Vec3 RotateByQuat(const Quat& q, const Vec3& v) {
    const Vec3 qv{q.x, q.y, q.z};
    const Vec3 t = Scale(Cross(qv, v), 2.0f);
    return Add(v, Add(Scale(t, q.w), Cross(qv, t)));
}

inline FppPresetOffsets PresetOffsetsForMode(uint32_t preset, bool usingExactEyeMidpoint = false) {
    if (usingExactEyeMidpoint) {
        switch (preset) {
            case 1u: // Close (pulled slightly back/up for clear parry & close-combat visibility)
                return {true, 0.020f, 0.005f, 0.0f, 18.0f};
            case 2u: // Eyes (balanced eye position with katana guard and close enemy attacks clearly visible)
                return {true, 0.035f, 0.015f, 0.0f, 22.0f};
            case 3u: // Wide
                return {true, 0.055f, 0.025f, 0.0f, 26.0f};
            default: // 0 = OffThirdPerson
                return {};
        }
    }
    switch (preset) {
        case 1u: // Close
            return {true, 0.065f, 0.085f, 0.0f, 18.0f};
        case 2u: // Eyes (balanced fallback head offset with clear sword/combat framing)
            return {true, 0.095f, 0.105f, 0.0f, 22.0f};
        case 3u: // Wide
            return {true, 0.125f, 0.125f, 0.0f, 26.0f};
        default: // 0 = OffThirdPerson
            return {};
    }
}

inline bool ResolveSingleJointWorldPos(
    bool hasRootPos,
    const Vec3& rootPos,
    bool hasRootRot,
    const Quat& rootRot,
    bool hasWorldMatPos,
    const Vec3& worldMatPos,
    bool hasJointPos,
    const Vec3& jointPos,
    Vec3& outWorld,
    const char*& outTag) {
    auto isPlausible = [&](const Vec3& p) -> bool {
        if (!IsFiniteVec3(p)) return false;
        if (!hasRootPos || !IsFiniteVec3(rootPos)) {
            return Dot(p, p) > 1e-4f;
        }
        const float dx = p.x - rootPos.x;
        const float dz = p.z - rootPos.z;
        const float horizSq = dx * dx + dz * dz;
        return horizSq <= 2.56f && p.y >= (rootPos.y + 0.45f) && p.y <= (rootPos.y + 2.35f);
    };

    if (hasWorldMatPos && isPlausible(worldMatPos)) {
        outWorld = worldMatPos;
        outTag = "WorldMatrix";
        return true;
    }
    if (hasJointPos && isPlausible(jointPos)) {
        outWorld = jointPos;
        outTag = "JointPosition";
        return true;
    }
    if (hasRootPos && IsFiniteVec3(rootPos) && hasJointPos && IsFiniteVec3(jointPos)) {
        const float localHorizSq = jointPos.x * jointPos.x + jointPos.z * jointPos.z;
        if (localHorizSq <= 1.44f && jointPos.y >= 0.45f && jointPos.y <= 2.35f) {
            const Vec3 offset = hasRootRot ? RotateByQuat(rootRot, jointPos) : jointPos;
            outWorld = Add(rootPos, offset);
            outTag = "RootPlusLocalJoint";
            return true;
        }
    }
    return false;
}

inline WorldHeadResolution ResolveWorldHeadPosition(
    bool hasRootPos,
    const Vec3& rootPos,
    bool hasRootRot,
    const Quat& rootRot,
    bool hasLEyeWM,
    const Vec3& lEyeWM,
    bool hasLEyePos,
    const Vec3& lEyePos,
    bool hasREyeWM,
    const Vec3& rEyeWM,
    bool hasREyePos,
    const Vec3& rEyePos,
    bool hasHeadWM,
    const Vec3& headWM,
    bool hasHeadPos,
    const Vec3& headPos) {
    Vec3 lWorld{};
    Vec3 rWorld{};
    const char* lTag = nullptr;
    const char* rTag = nullptr;
    const bool lOk = ResolveSingleJointWorldPos(
        hasRootPos, rootPos, hasRootRot, rootRot, hasLEyeWM, lEyeWM, hasLEyePos, lEyePos, lWorld, lTag);
    const bool rOk = ResolveSingleJointWorldPos(
        hasRootPos, rootPos, hasRootRot, rootRot, hasREyeWM, rEyeWM, hasREyePos, rEyePos, rWorld, rTag);

    if (lOk && rOk) {
        const Vec3 eyeDiff = Sub(lWorld, rWorld);
        if (Dot(eyeDiff, eyeDiff) <= 0.0625f) {
            return {true, true, Scale(Add(lWorld, rWorld), 0.5f), "EyeMidpoint"};
        }
    }

    Vec3 headWorld{};
    const char* headTag = "Head";
    if (ResolveSingleJointWorldPos(
            hasRootPos, rootPos, hasRootRot, rootRot, hasHeadWM, headWM, hasHeadPos, headPos, headWorld, headTag)) {
        return {true, false, headWorld, headTag};
    }

    if (hasRootPos && IsFiniteVec3(rootPos)) {
        return {true, false, {rootPos.x, rootPos.y + 1.58f, rootPos.z}, "RootHeightFallback"};
    }
    return {};
}

inline bool IsCutsceneControllerTypeName(std::string_view typeName) {
    if (typeName.empty()) {
        return false;
    }
    std::string lower;
    lower.reserve(typeName.size());
    for (unsigned char ch : typeName) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }
    static constexpr std::string_view kCutsceneTokens[] = {
        "cutscene", "timeline", "movie", "rail", "photograph", "photomode", "eventcamera", "motioncamera"
    };
    for (std::string_view tok : kCutsceneTokens) {
        if (lower.find(tok) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

inline bool IsDefaultSpawnOriginPose(bool hasRootPos, const Vec3& rootPos, const Vec3& camPos) {
    if (!IsFiniteVec3(camPos)) {
        return false;
    }
    if (hasRootPos && IsFiniteVec3(rootPos)) {
        // Loading/title placeholder leaves character root parked at exact world origin (0,0,0)
        if (Dot(rootPos, rootPos) <= 0.0025f) {
            return true;
        }
        return false;
    }
    const Vec3 dx{camPos.x - (-2.60f), camPos.y - 1.00f, camPos.z - 6.00f};
    return Dot(dx, dx) <= 0.0625f;
}

inline bool BuildOpenXrAsymmetricProjectionD3DReverseZ(
    const StereixFovTangents& fov,
    float nearClip,
    float farClip,
    Mat4& outProj) {
    if (!std::isfinite(fov.tanLeft) || !std::isfinite(fov.tanRight) ||
        !std::isfinite(fov.tanDown) || !std::isfinite(fov.tanUp) ||
        fov.tanRight <= fov.tanLeft + 0.05f || fov.tanUp <= fov.tanDown + 0.05f) {
        return false;
    }
    const float n = (std::isfinite(nearClip) && nearClip >= 0.001f) ? nearClip : 0.045f;
    const float f = (std::isfinite(farClip) && farClip > n + 1.0f) ? farClip : 1000.0f;
    const float rMinusL = fov.tanRight - fov.tanLeft;
    const float uMinusD = fov.tanUp - fov.tanDown;
    const float fMinusN = f - n;

    outProj = {};
    outProj.row[0] = {2.0f / rMinusL, 0.0f, 0.0f, 0.0f};
    outProj.row[1] = {0.0f, 2.0f / uMinusD, 0.0f, 0.0f};
    outProj.row[2] = {
        (fov.tanRight + fov.tanLeft) / rMinusL,
        (fov.tanUp + fov.tanDown) / uMinusD,
        n / fMinusN,
        -1.0f
    };
    outProj.row[3] = {0.0f, 0.0f, (f * n) / fMinusN, 0.0f};
    return true;
}

inline Mat4 BuildViewMatrixFromPose(const Vec3& eyePos, const Quat& camQuat) {
    const Quat q = NormalizeQuat(camQuat.x, camQuat.y, camQuat.z, camQuat.w);
    const Vec3 right = RotateByQuat(q, {1.0f, 0.0f, 0.0f});
    const Vec3 up = RotateByQuat(q, {0.0f, 1.0f, 0.0f});
    const Vec3 back = RotateByQuat(q, {0.0f, 0.0f, 1.0f});

    Mat4 v{};
    v.row[0] = {right.x, up.x, back.x, 0.0f};
    v.row[1] = {right.y, up.y, back.y, 0.0f};
    v.row[2] = {right.z, up.z, back.z, 0.0f};
    v.row[3] = {-Dot(right, eyePos), -Dot(up, eyePos), -Dot(back, eyePos), 1.0f};
    return v;
}

inline bool ExtractPoseFromViewMatrix(const Mat4& viewMat, Vec3& outEyePos, Vec3& outForward, Vec3& outUp) {
    for (int r = 0; r < 4; ++r) {
        if (!std::isfinite(viewMat.row[r].x) || !std::isfinite(viewMat.row[r].y) ||
            !std::isfinite(viewMat.row[r].z) || !std::isfinite(viewMat.row[r].w)) {
            return false;
        }
    }
    if (std::fabs(viewMat.row[3].w - 1.0f) >= 0.25f) {
        return false;
    }

    const Vec3 right{viewMat.row[0].x, viewMat.row[1].x, viewMat.row[2].x};
    const Vec3 up{viewMat.row[0].y, viewMat.row[1].y, viewMat.row[2].y};
    const Vec3 back{viewMat.row[0].z, viewMat.row[1].z, viewMat.row[2].z};

    const float rSq = Dot(right, right);
    const float uSq = Dot(up, up);
    const float bSq = Dot(back, back);
    if (rSq < 0.5f || rSq > 1.5f || uSq < 0.5f || uSq > 1.5f || bSq < 0.5f || bSq > 1.5f) {
        return false;
    }

    outEyePos = Scale(
        Add(Scale(right, viewMat.row[3].x),
            Add(Scale(up, viewMat.row[3].y), Scale(back, viewMat.row[3].z))),
        -1.0f);
    outForward = Normalize(Scale(back, -1.0f), {0.0f, 0.0f, -1.0f});
    outUp = Normalize(up, {0.0f, 1.0f, 0.0f});
    return IsFiniteVec3(outEyePos) && IsFiniteVec3(outForward) && IsFiniteVec3(outUp);
}

inline uintptr_t FindNativeViewMatrixCallTarget(const uint8_t* code, size_t maxBytes, uintptr_t codeBaseAddr) {
    if (!code || maxBytes < 8) {
        return 0;
    }
    static constexpr uint8_t kPatterns[3][4] = {
        {0x49, 0x8B, 0xC8, 0xE8}, // mov rcx, r8;  call rel32
        {0x48, 0x8B, 0xCB, 0xE8}, // mov rcx, rbx; call rel32
        {0x48, 0x89, 0xF2, 0xE8}, // mov rdx, rsi; call rel32
    };
    for (const auto& pat : kPatterns) {
        for (size_t i = 0; i + 8 <= maxBytes; ++i) {
            if (code[i] == pat[0] && code[i + 1] == pat[1] &&
                code[i + 2] == pat[2] && code[i + 3] == pat[3]) {
                const int32_t rel32 =
                    static_cast<int32_t>(static_cast<uint32_t>(code[i + 4]) |
                                         (static_cast<uint32_t>(code[i + 5]) << 8) |
                                         (static_cast<uint32_t>(code[i + 6]) << 16) |
                                         (static_cast<uint32_t>(code[i + 7]) << 24));
                const int64_t nextIp = static_cast<int64_t>(codeBaseAddr) + static_cast<int64_t>(i + 8);
                return static_cast<uintptr_t>(nextIp + static_cast<int64_t>(rel32));
            }
        }
    }
    return 0;
}

struct JumpTargetStep {
    bool isJump = false;
    bool indirectPtr = false; // true => address is pointer slot containing target uint64_t (FF 25 disp32)
    uintptr_t address = 0;
};

inline JumpTargetStep DecodeX64JumpStub(const uint8_t* code, size_t maxBytes, uintptr_t codeAddr) {
    if (!code || maxBytes == 0) {
        return {};
    }
    // 1. E9 rel32 (jmp near)
    if (code[0] == 0xE9u && maxBytes >= 5) {
        const int32_t rel32 = static_cast<int32_t>(
            static_cast<uint32_t>(code[1]) |
            (static_cast<uint32_t>(code[2]) << 8) |
            (static_cast<uint32_t>(code[3]) << 16) |
            (static_cast<uint32_t>(code[4]) << 24));
        const int64_t target = static_cast<int64_t>(codeAddr) + 5 + static_cast<int64_t>(rel32);
        return {true, false, static_cast<uintptr_t>(target)};
    }
    // 2. EB rel8 (jmp short)
    if (code[0] == 0xEBu && maxBytes >= 2) {
        const int8_t rel8 = static_cast<int8_t>(code[1]);
        const int64_t target = static_cast<int64_t>(codeAddr) + 2 + static_cast<int64_t>(rel8);
        return {true, false, static_cast<uintptr_t>(target)};
    }
    // 3. FF 25 disp32 (jmp qword ptr [rip + disp32])
    if (code[0] == 0xFFu && maxBytes >= 6 && code[1] == 0x25u) {
        const int32_t disp32 = static_cast<int32_t>(
            static_cast<uint32_t>(code[2]) |
            (static_cast<uint32_t>(code[3]) << 8) |
            (static_cast<uint32_t>(code[4]) << 16) |
            (static_cast<uint32_t>(code[5]) << 24));
        const int64_t slot = static_cast<int64_t>(codeAddr) + 6 + static_cast<int64_t>(disp32);
        return {true, true, static_cast<uintptr_t>(slot)};
    }
    // 4. 48 B8 <imm64> FF E0 (mov rax, imm64; jmp rax)
    if (code[0] == 0x48u && maxBytes >= 12 && code[1] == 0xB8u &&
        code[10] == 0xFFu && code[11] == 0xE0u) {
        uint64_t imm64 = 0;
        for (int b = 0; b < 8; ++b) {
            imm64 |= (static_cast<uint64_t>(code[2 + b]) << (8 * b));
        }
        return {true, false, static_cast<uintptr_t>(imm64)};
    }
    return {};
}

inline CameraScenePolicy EvaluateCameraScenePolicy(
    bool hasPlayer,
    bool externalCutsceneOrMovieActive,
    bool hasActiveCamType,
    int32_t activeCamType,
    bool hasControllerModeHints,
    bool isNormalMode,
    bool isTalkingCamera,
    bool hasCamAndHeadDist,
    float camToHeadDistMeters,
    bool hasActiveCamTypeApi = false,
    float origFovDeg = 45.0f,
    bool defaultSpawnOrigin = false,
    bool inputRotationFixed = false) {
    (void)inputRotationFixed; // True during enemy lock-on as well as cutscenes; never treat lock-on as a cutscene
    if (!hasPlayer) {
        return {false, STEREIX_SCENE_HINT_MAIN_MENU, "no_player"};
    }
    if (defaultSpawnOrigin) {
        return {false, STEREIX_SCENE_HINT_MAIN_MENU, "default_spawn_origin"};
    }
    if (hasActiveCamTypeApi && (!hasActiveCamType || activeCamType < 0)) {
        return {false, STEREIX_SCENE_HINT_MAIN_MENU, "cam_type_uninitialized"};
    }
    if (externalCutsceneOrMovieActive) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "external_cutscene_or_movie"};
    }
    if (hasActiveCamType && (activeCamType == 2 || activeCamType == 3)) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "cam_type_cutscene_or_motion"};
    }
    const bool activeCombatOrGameCam =
        hasActiveCamType && (activeCamType == 0 || activeCamType == 1) &&
        !externalCutsceneOrMovieActive && (!hasControllerModeHints || isNormalMode);
    const float narrowFovThreshold = activeCombatOrGameCam ? 22.0f : 33.0f;
    if (std::isfinite(origFovDeg) && origFovDeg > 1.0f && origFovDeg < narrowFovThreshold) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "cinematic_narrow_fov"};
    }
    if (hasCamAndHeadDist && std::isfinite(camToHeadDistMeters) && camToHeadDistMeters > 9.5f) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "far_cutscene_camera"};
    }
    if (!activeCombatOrGameCam && hasCamAndHeadDist && std::isfinite(camToHeadDistMeters) && camToHeadDistMeters > 0.01f &&
        (camToHeadDistMeters < 0.65f ||
         (!inputRotationFixed && camToHeadDistMeters < 1.35f && std::isfinite(origFovDeg) && origFovDeg < 37.0f))) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "closeup_cutscene_camera"};
    }
    if (hasActiveCamType) {
        if (activeCamType == 0) {
            return {true, STEREIX_SCENE_HINT_GAMEPLAY, "cam_type_game"};
        }
        if (activeCamType == 1) {
            return {true, STEREIX_SCENE_HINT_GAMEPLAY, "cam_type_action"};
        }
        if (activeCamType == 4) {
            return {true, STEREIX_SCENE_HINT_GAMEPLAY, "cam_type_npc_dialogue"};
        }
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "cam_type_cutscene_or_motion"};
    }
    if (hasControllerModeHints && !isNormalMode && !isTalkingCamera) {
        return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "controller_non_normal"};
    }
    return {true, STEREIX_SCENE_HINT_GAMEPLAY, isTalkingCamera ? "npc_dialogue_fallback" : "gameplay_fallback"};
}

struct CutsceneHysteresisState {
    bool inCutsceneLock = true;
    float cleanGameplaySec = 0.0f;
};

inline CameraScenePolicy ApplyCutsceneHysteresis(
    const CameraScenePolicy& rawPolicy,
    float dtSeconds,
    float origFovDeg,
    bool hasCamAndHeadDist,
    float camToHeadDistMeters,
    CutsceneHysteresisState& state,
    float exitCooldownSec = 0.6f) {
    if (!rawPolicy.allowFirstPerson) {
        state.inCutsceneLock = true;
        state.cleanGameplaySec = 0.0f;
        return rawPolicy;
    }

    const bool fovClean = !std::isfinite(origFovDeg) || origFovDeg >= 36.0f;
    const bool distClean = !hasCamAndHeadDist || !std::isfinite(camToHeadDistMeters) ||
        (camToHeadDistMeters >= 0.85f && camToHeadDistMeters <= 8.5f);

    if (state.inCutsceneLock) {
        if (fovClean && distClean) {
            const float safeDt = (std::isfinite(dtSeconds) && dtSeconds > 0.0f)
                ? std::min(dtSeconds, 0.1f)
                : 0.0f;
            state.cleanGameplaySec += safeDt;
        } else {
            state.cleanGameplaySec = 0.0f;
        }
        if (state.cleanGameplaySec < exitCooldownSec) {
            return {false, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, "cutscene_exit_cooldown"};
        }
        state.inCutsceneLock = false;
    }
    return rawPolicy;
}

struct BodyYawFollowResult {
    bool shouldTurn = false;
    float deltaYawRad = 0.0f;
    float stepYawRad = 0.0f;
    Quat newRootRot{};
};

struct LocomotionHeadFollowState {
    float yawBiasRad = 0.0f;
    bool  hasPrevOrigCamYaw = false;
    float prevOrigCamYawRad = 0.0f;
};

inline Vec3 RotateFlatDirY(const Vec3& dir, float yawRad) {
    const float c = std::cos(yawRad);
    const float s = std::sin(yawRad);
    return {
        dir.x * c + dir.z * s,
        dir.y,
        -dir.x * s + dir.z * c
    };
}

inline float UpdateLocomotionHeadFollowBias(
    const Vec3& origCamFlatFwd,
    bool hasBodyRot,
    const Quat& bodyRootRot,
    float locomotionSpeedMps,
    bool enemyLockOnActive,
    float dtSeconds,
    LocomotionHeadFollowState& state) {
    constexpr float kPi = 3.14159265358979323846f;
    auto wrapPi = [&](float a) -> float {
        if (!std::isfinite(a)) return 0.0f;
        while (a >  kPi) a -= 2.0f * kPi;
        while (a < -kPi) a += 2.0f * kPi;
        return a;
    };

    const float dt = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : (1.0f / 72.0f), 1.0f / 240.0f, 0.1f);
    if (enemyLockOnActive) {
        state.yawBiasRad *= std::exp(-5.0f * dt);
        if (std::fabs(state.yawBiasRad) < 1e-4f) {
            state.yawBiasRad = 0.0f;
        }
        return state.yawBiasRad;
    }

    if (!hasBodyRot || !std::isfinite(locomotionSpeedMps) || locomotionSpeedMps <= 0.35f) {
        // Hold accumulated bias steady while standing still (no snap-back)
        return state.yawBiasRad;
    }

    const float camLenSq = origCamFlatFwd.x * origCamFlatFwd.x + origCamFlatFwd.z * origCamFlatFwd.z;
    const Quat qRoot = NormalizeQuat(bodyRootRot);
    const Vec3 bodyFwdRaw = RotateByQuat(qRoot, {0.0f, 0.0f, 1.0f});
    const float bodyLenSq = bodyFwdRaw.x * bodyFwdRaw.x + bodyFwdRaw.z * bodyFwdRaw.z;
    if (!std::isfinite(camLenSq) || camLenSq <= 1e-6f || !std::isfinite(bodyLenSq) || bodyLenSq <= 1e-6f) {
        return state.yawBiasRad;
    }

    const float invCam = 1.0f / std::sqrt(camLenSq);
    const float invBody = 1.0f / std::sqrt(bodyLenSq);
    const Vec3 baseCamFwd{origCamFlatFwd.x * invCam, 0.0f, origCamFlatFwd.z * invCam};
    const Vec3 bodyFwd{bodyFwdRaw.x * invBody, 0.0f, bodyFwdRaw.z * invBody};
    const Vec3 effectiveFwd = Normalize(RotateFlatDirY(baseCamFwd, state.yawBiasRad), baseCamFwd);

    const float crossY = effectiveFwd.z * bodyFwd.x - effectiveFwd.x * bodyFwd.z;
    const float dotXZ = effectiveFwd.x * bodyFwd.x + effectiveFwd.z * bodyFwd.z;
    const float errRad = std::atan2(crossY, dotXZ);
    const float absErr = std::fabs(errRad);
    if (absErr > 0.04f && absErr < 2.55f) {
        const float maxStep = 6.5f * dt;
        const float step = std::clamp(errRad * (1.0f - std::exp(-6.5f * dt)), -maxStep, maxStep);
        state.yawBiasRad = wrapPi(state.yawBiasRad + step);
    }
    return state.yawBiasRad;
}

inline BodyYawFollowResult ComputeBodyYawFollowStep(
    const Quat& currentRootRot,
    const Vec3& targetFlatForward,
    float dtSeconds,
    float deadzoneDeg = 12.0f,
    float followRateHz = 9.0f,
    float maxTurnRadPerSec = 7.5f,
    bool* inOutTurningActive = nullptr,
    float settleDeg = 3.0f) {
    BodyYawFollowResult out{};
    const Quat qRoot = NormalizeQuat(currentRootRot);
    out.newRootRot = qRoot;

    // Character root local forward is +Z in RE Engine gameplay (verified from EyeMidpoint vs Head at identity root)
    const Vec3 bodyFwdRaw = RotateByQuat(qRoot, {0.0f, 0.0f, 1.0f});
    const float bodyLenSq = bodyFwdRaw.x * bodyFwdRaw.x + bodyFwdRaw.z * bodyFwdRaw.z;
    const float camLenSq = targetFlatForward.x * targetFlatForward.x + targetFlatForward.z * targetFlatForward.z;
    if (!std::isfinite(bodyLenSq) || bodyLenSq <= 1e-6f || !std::isfinite(camLenSq) || camLenSq <= 1e-6f) {
        if (inOutTurningActive) *inOutTurningActive = false;
        return out;
    }

    const float invBody = 1.0f / std::sqrt(bodyLenSq);
    const float invCam = 1.0f / std::sqrt(camLenSq);
    const Vec3 bodyFwd{bodyFwdRaw.x * invBody, 0.0f, bodyFwdRaw.z * invBody};
    const Vec3 camFwd{targetFlatForward.x * invCam, 0.0f, targetFlatForward.z * invCam};

    const float crossY = bodyFwd.z * camFwd.x - bodyFwd.x * camFwd.z;
    const float dotXZ = bodyFwd.x * camFwd.x + bodyFwd.z * camFwd.z;
    out.deltaYawRad = std::atan2(crossY, dotXZ);

    const float clampedDeadzoneDeg = std::clamp(deadzoneDeg, 0.0f, 60.0f);
    const float triggerRad = clampedDeadzoneDeg * 0.01745329252f;
    const float settleRad = std::clamp(settleDeg, 0.5f, std::max(0.5f, clampedDeadzoneDeg)) * 0.01745329252f;
    const float absDelta = std::fabs(out.deltaYawRad);

    if (inOutTurningActive) {
        if (!*inOutTurningActive) {
            if (absDelta <= triggerRad) {
                return out;
            }
            *inOutTurningActive = true;
        } else if (absDelta <= settleRad) {
            *inOutTurningActive = false;
            return out;
        }
    } else if (absDelta <= triggerRad) {
        return out;
    }

    // Turn smoothly all the way toward 0 deg center (never stop offset by deadzoneDeg)
    const float dt = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : (1.0f / 72.0f), 1.0f / 240.0f, 0.1f);
    const float alpha = 1.0f - std::exp(-followRateHz * dt);
    const float maxStep = maxTurnRadPerSec * dt;
    out.stepYawRad = std::clamp(out.deltaYawRad * alpha, -maxStep, maxStep);
    if (std::fabs(out.stepYawRad) < 1e-4f) {
        out.stepYawRad = 0.0f;
        if (inOutTurningActive && absDelta <= settleRad) {
            *inOutTurningActive = false;
        }
        return out;
    }

    out.shouldTurn = true;
    out.newRootRot = NormalizeQuat(QuatMul(QuatFromAxisY(out.stepYawRad), qRoot));
    return out;
}

inline float ComputeResidualSpineTwistRad(
    float residualDeltaYawRad,
    float deadzoneDeg,
    float maxTwistDeg,
    float dtSeconds,
    float& smoothedTwistRad) {
    if (!std::isfinite(smoothedTwistRad)) {
        smoothedTwistRad = 0.0f;
    }
    const float deadzoneRad = std::clamp(deadzoneDeg, 0.0f, 60.0f) * 0.01745329252f;
    const float maxTwistRad = std::clamp(maxTwistDeg, 0.0f, 80.0f) * 0.01745329252f;
    float targetTwist = 0.0f;
    if (std::isfinite(residualDeltaYawRad) && std::fabs(residualDeltaYawRad) > deadzoneRad) {
        targetTwist = std::clamp(residualDeltaYawRad, -maxTwistRad, maxTwistRad);
    }
    const float dt = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : (1.0f / 72.0f), 1.0f / 240.0f, 0.1f);
    const float alpha = 1.0f - std::exp(-14.0f * dt);
    smoothedTwistRad += (targetTwist - smoothedTwistRad) * alpha;
    return smoothedTwistRad;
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

inline Vec3 UpdateStabilizedEyeAnchor(
    const Vec3& rawAnchorPos,
    bool hasRootPos,
    const Vec3& rootPos,
    float dtSeconds,
    StabilizedAnchorState& state,
    float headBobScale = 0.0f) {
    if (!IsFiniteVec3(rawAnchorPos)) {
        return state.initialized ? state.smoothedPos : Vec3{};
    }

    const Vec3 delta = Sub(rawAnchorPos, state.smoothedPos);
    const bool teleported = !state.initialized || !IsFiniteVec3(state.smoothedPos) || Dot(delta, delta) > 1.0f;
    if (teleported) {
        state.smoothedPos = rawAnchorPos;
        state.initialized = true;
        if (hasRootPos && IsFiniteVec3(rootPos)) {
            state.hasRootY = true;
            state.smoothedRootY = rootPos.y;
            state.smoothedEyeOffsetY = std::clamp(rawAnchorPos.y - rootPos.y, 0.85f, 2.05f);
            state.uprightEyeOffsetY = state.smoothedEyeOffsetY;
            state.crouchHoldSec = 0.0f;
            state.standHoldSec = 0.0f;
            state.crouchActive = false;
            state.standActive = false;
            state.lastRootX = rootPos.x;
            state.lastRootZ = rootPos.z;
            state.hasLastRootXZ = true;
            state.hasRootOffsetXZ = true;
            state.neutralRootOffsetX = std::clamp(rawAnchorPos.x - rootPos.x, -0.12f, 0.12f);
            state.neutralRootOffsetZ = std::clamp(rawAnchorPos.z - rootPos.z, -0.12f, 0.12f);
        } else {
            state.hasRootY = false;
            state.crouchHoldSec = 0.0f;
            state.standHoldSec = 0.0f;
            state.crouchActive = false;
            state.standActive = false;
            state.hasLastRootXZ = false;
            state.hasRootOffsetXZ = false;
            state.neutralRootOffsetX = 0.0f;
            state.neutralRootOffsetZ = 0.0f;
        }
        return state.smoothedPos;
    }

    const float dt = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : (1.0f / 72.0f), 1.0f / 240.0f, 0.1f);
    const float bob = std::clamp(std::isfinite(headBobScale) ? headBobScale : 0.0f, 0.0f, 1.0f);
    auto alphaForHz = [&](float hz) -> float {
        return 1.0f - std::exp(-6.28318530718f * hz * dt);
    };

    // Track horizontal root locomotion 1:1 immediately so fast movement/dodges never detach camera behind body
    if (hasRootPos && IsFiniteVec3(rootPos)) {
        if (state.hasLastRootXZ) {
            state.smoothedPos.x += (rootPos.x - state.lastRootX);
            state.smoothedPos.z += (rootPos.z - state.lastRootZ);
        }
        state.lastRootX = rootPos.x;
        state.lastRootZ = rootPos.z;
        state.hasLastRootXZ = true;
        if (!state.hasRootOffsetXZ) {
            state.neutralRootOffsetX = std::clamp(rawAnchorPos.x - rootPos.x, -0.12f, 0.12f);
            state.neutralRootOffsetZ = std::clamp(rawAnchorPos.z - rootPos.z, -0.12f, 0.12f);
            state.hasRootOffsetXZ = true;
        }
    } else {
        state.hasLastRootXZ = false;
        state.hasRootOffsetXZ = false;
    }

    // Root-anchored horizontal target eliminates combat/walk animated head-bone sway when bob==0
    float targetX = rawAnchorPos.x;
    float targetZ = rawAnchorPos.z;
    if (hasRootPos && IsFiniteVec3(rootPos)) {
        const float stableX = rootPos.x + (state.hasRootOffsetXZ ? state.neutralRootOffsetX : 0.0f);
        const float stableZ = rootPos.z + (state.hasRootOffsetXZ ? state.neutralRootOffsetZ : 0.0f);
        targetX = stableX + (rawAnchorPos.x - stableX) * bob;
        targetZ = stableZ + (rawAnchorPos.z - stableZ) * bob;
    }
    const float dx = targetX - state.smoothedPos.x;
    const float dz = targetZ - state.smoothedPos.z;
    const float horizDist = std::sqrt(dx * dx + dz * dz);
    const float alphaHoriz = alphaForHz((bob <= 0.01f) ? 24.0f : ((horizDist < 0.20f) ? 9.0f : 22.0f));
    state.smoothedPos.x += dx * alphaHoriz;
    state.smoothedPos.z += dz * alphaHoriz;

    // Separate root elevation (stairs/slopes) from combat-hunch / walking vertical head-bob
    if (hasRootPos && IsFiniteVec3(rootPos)) {
        const float rawEyeOffset = std::clamp(rawAnchorPos.y - rootPos.y, 0.85f, 2.05f);
        if (!state.hasRootY || std::fabs(rootPos.y - state.smoothedRootY) > 0.65f) {
            state.smoothedRootY = rootPos.y;
            state.smoothedEyeOffsetY = rawEyeOffset;
            state.uprightEyeOffsetY = rawEyeOffset;
            state.crouchHoldSec = 0.0f;
            state.standHoldSec = 0.0f;
            state.crouchActive = false;
            state.standActive = false;
            state.hasRootY = true;
        } else {
            state.smoothedRootY += (rootPos.y - state.smoothedRootY) * alphaForHz(18.0f);
            float effectiveEyeOffset = state.uprightEyeOffsetY;
            if (state.crouchActive) {
                if (rawEyeOffset > state.uprightEyeOffsetY + 0.06f) {
                    state.standHoldSec += dt;
                    if (state.standHoldSec >= 0.15f) {
                        state.crouchActive = false;
                        state.standActive = true;
                        state.crouchHoldSec = 0.0f;
                    }
                } else {
                    state.standHoldSec = 0.0f;
                }
            } else if (state.standActive) {
                if (rawEyeOffset < state.uprightEyeOffsetY - 0.04f ||
                    std::fabs(rawEyeOffset - state.uprightEyeOffsetY) < 0.005f) {
                    state.standActive = false;
                    state.standHoldSec = 0.0f;
                }
            } else {
                if (rawEyeOffset < state.uprightEyeOffsetY - 0.14f) {
                    state.crouchHoldSec += dt;
                    state.standHoldSec = 0.0f;
                    if (state.crouchHoldSec >= 0.45f) {
                        state.crouchActive = true;
                    }
                } else if (rawEyeOffset > state.uprightEyeOffsetY + 0.04f) {
                    state.crouchHoldSec = 0.0f;
                    state.standHoldSec += dt;
                    if (bob > 0.01f || state.standHoldSec >= 0.15f) {
                        state.standActive = true;
                    }
                } else {
                    state.crouchHoldSec = 0.0f;
                    state.standHoldSec = 0.0f;
                }
            }

            if (state.crouchActive) {
                state.uprightEyeOffsetY += (rawEyeOffset - state.uprightEyeOffsetY) * alphaForHz(1.5f);
                effectiveEyeOffset = state.uprightEyeOffsetY + (rawEyeOffset - state.uprightEyeOffsetY) * bob;
            } else if (state.standActive) {
                state.uprightEyeOffsetY += (rawEyeOffset - state.uprightEyeOffsetY) * alphaForHz(bob > 0.01f ? 3.0f : 2.0f);
                effectiveEyeOffset = state.uprightEyeOffsetY + (rawEyeOffset - state.uprightEyeOffsetY) * bob;
            } else if (rawEyeOffset < state.uprightEyeOffsetY - 0.14f) {
                if (bob > 0.01f) {
                    effectiveEyeOffset = std::max(rawEyeOffset, state.uprightEyeOffsetY - 0.10f * bob);
                }
            } else {
                effectiveEyeOffset = state.uprightEyeOffsetY + (rawEyeOffset - state.uprightEyeOffsetY) * bob;
            }
            state.smoothedEyeOffsetY += (effectiveEyeOffset - state.smoothedEyeOffsetY) * alphaForHz(bob > 0.01f ? 3.5f : 10.0f);
        }
        state.smoothedPos.y = state.smoothedRootY + state.smoothedEyeOffsetY;
    } else {
        const float dy = rawAnchorPos.y - state.smoothedPos.y;
        if (std::fabs(dy) > 0.65f) {
            state.smoothedPos.y = rawAnchorPos.y;
        } else {
            state.smoothedPos.y += dy * alphaForHz(6.0f);
        }
    }

    return state.smoothedPos;
}

inline Quat ComputeLookRotationQuat(const Vec3& worldLookDir, const Vec3& worldUp = {0.0f, 1.0f, 0.0f}) {
    const Vec3 fwd = Normalize(worldLookDir, {0.0f, 0.0f, -1.0f});
    const Vec3 back = Scale(fwd, -1.0f); // Local +Z in RH Y-up (forward = -Z)
    const Vec3 upRef = Normalize(worldUp, {0.0f, 1.0f, 0.0f});

    Vec3 rightRaw = Cross(fwd, upRef);
    if (Dot(rightRaw, rightRaw) <= 1e-6f) {
        const Vec3 altUp = (std::fabs(fwd.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, -1.0f};
        rightRaw = Cross(fwd, altUp);
    }
    const Vec3 right = Normalize(rightRaw, {1.0f, 0.0f, 0.0f});
    const Vec3 up = Normalize(Cross(back, right), {0.0f, 1.0f, 0.0f});

    // Rotation matrix R = [right | up | back]
    const float m00 = right.x, m01 = up.x, m02 = back.x;
    const float m10 = right.y, m11 = up.y, m12 = back.y;
    const float m20 = right.z, m21 = up.z, m22 = back.z;

    const float trace = m00 + m11 + m22;
    float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
    if (trace > 0.0f) {
        const float s = std::sqrt(std::max(1e-6f, trace + 1.0f)) * 2.0f;
        qw = 0.25f * s;
        qx = (m21 - m12) / s;
        qy = (m02 - m20) / s;
        qz = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(std::max(1e-6f, 1.0f + m00 - m11 - m22)) * 2.0f;
        qw = (m21 - m12) / s;
        qx = 0.25f * s;
        qy = (m01 + m10) / s;
        qz = (m02 + m20) / s;
    } else if (m11 > m22) {
        const float s = std::sqrt(std::max(1e-6f, 1.0f + m11 - m00 - m22)) * 2.0f;
        qw = (m02 - m20) / s;
        qx = (m01 + m10) / s;
        qy = 0.25f * s;
        qz = (m12 + m21) / s;
    } else {
        const float s = std::sqrt(std::max(1e-6f, 1.0f + m22 - m00 - m11)) * 2.0f;
        qw = (m10 - m01) / s;
        qx = (m02 + m20) / s;
        qy = (m12 + m21) / s;
        qz = 0.25f * s;
    }
    return NormalizeQuat(qx, qy, qz, qw);
}

inline float ComputeOpenXrMatchedFovDeg(
    const StereixFovTangents* leftEyeFov,
    const StereixFovTangents* rightEyeFov,
    bool treatAsVerticalFov,
    float fallbackFovDeg,
    float viewportAspect = 16.0f / 9.0f) {
    constexpr float kRadToDeg = 57.29577951308232f;
    constexpr float kDegToRad = 0.017453292519943295f;
    auto isValidFov = [](const StereixFovTangents* f) -> bool {
        return f &&
               std::isfinite(f->tanLeft) && std::isfinite(f->tanRight) &&
               std::isfinite(f->tanDown) && std::isfinite(f->tanUp) &&
               (f->tanRight > f->tanLeft + 0.05f) &&
               (f->tanUp > f->tanDown + 0.05f);
    };

    float maxVertSpanDeg = 0.0f;
    bool hasValidEye = false;
    const StereixFovTangents* eyes[2] = {leftEyeFov, rightEyeFov};
    for (const StereixFovTangents* eye : eyes) {
        if (!isValidFov(eye)) {
            continue;
        }
        const float spanDeg = (std::atan(eye->tanUp) - std::atan(eye->tanDown)) * kRadToDeg;
        if (std::isfinite(spanDeg) && spanDeg > 20.0f && spanDeg < 150.0f) {
            maxVertSpanDeg = hasValidEye ? std::max(maxVertSpanDeg, spanDeg) : spanDeg;
            hasValidEye = true;
        }
    }

    if (hasValidEye) {
        const float targetVertDeg = std::clamp(maxVertSpanDeg - 4.0f, 84.0f, 94.0f);
        if (treatAsVerticalFov) {
            return targetVertDeg;
        }
        const float safeAspect = std::clamp(viewportAspect, 0.75f, 3.0f);
        const float horizDeg =
            2.0f * std::atan(std::tan(targetVertDeg * 0.5f * kDegToRad) * safeAspect) * kRadToDeg;
        return std::clamp(horizDeg, 104.0f, 124.0f);
    }

    const float minFov = treatAsVerticalFov ? 84.0f : 104.0f;
    const float maxFov = treatAsVerticalFov ? 94.0f : 124.0f;
    return std::clamp(fallbackFovDeg, minFov, maxFov);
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
    bool verticalEnable = true,
    bool preserveGamePitch = false,
    bool usingExactEyeMidpoint = false,
    const StereixFovTangents* openXrLeftFov = nullptr,
    const StereixFovTangents* openXrRightFov = nullptr) {
    (void)origRollDeg;
    ComputedFppCamera out{};
    const FppPresetOffsets preset = PresetOffsetsForMode(requestFirstPerson, usingExactEyeMidpoint);
    if (!preset.enabled || !IsFiniteVec3(origEye) || !IsFiniteVec3(origLookAt)) {
        return out;
    }

    const GameplayBasis basis = ComputeGameplayBasis(origEye, origLookAt, lastValidFlatForward);
    lastValidFlatForward = basis.flatForward;

    // Optional pitch basis when HMD is stationary/null (temporary mouse up/down head tracking)
    Vec3 camFwdRef = basis.flatForward;
    Vec3 camUpRef = basis.up;
    if (preserveGamePitch) {
        const Vec3 origDir = Normalize(Sub(origLookAt, origEye), basis.flatForward);
        const float rawPitch = std::asin(std::clamp(origDir.y, -0.985f, 0.985f));
        const float compensatedPitch = std::clamp(rawPitch + 0.12f, -1.30f, 1.30f);
        const float cp = std::cos(compensatedPitch);
        const float sp = std::sin(compensatedPitch);
        camFwdRef = Normalize(Add(Scale(basis.flatForward, cp), Scale(basis.up, sp)), basis.flatForward);
        camUpRef = Normalize(Sub(Scale(basis.up, cp), Scale(basis.flatForward, sp)), basis.up);
    }

    const bool hmdOriValid = (hmdPose.validFlags & 1u) != 0u;
    const Quat qHmd = hmdOriValid
        ? NormalizeQuat(hmdPose.qx, hmdPose.qy, hmdPose.qz, hmdPose.qw)
        : Quat{};

    // OpenXR local HMD basis: forward = -Z, up = +Y
    const Vec3 hmdLocalFwd = RotateByQuat(qHmd, {0.0f, 0.0f, -1.0f});
    const Vec3 hmdLocalUp = RotateByQuat(qHmd, {0.0f, 1.0f, 0.0f});

    // Map OpenXR local orientation into RE world (pitched when preserveGamePitch=true, horizon-locked for live VR HMD)
    const Vec3 camBackRef = Scale(camFwdRef, -1.0f);
    auto localToCamWorldDir = [&](const Vec3& d) {
        return Add(
            Scale(basis.right, d.x),
            Add(Scale(camUpRef, d.y), Scale(camBackRef, d.z)));
    };
    const Vec3 flatWorldBack = Scale(basis.flatForward, -1.0f);
    auto localToFlatWorldDir = [&](const Vec3& d) {
        return Add(
            Scale(basis.right, d.x),
            Add(Scale(basis.up, d.y), Scale(flatWorldBack, d.z)));
    };

    const Vec3 worldLookDir = Normalize(localToCamWorldDir(hmdLocalFwd), camFwdRef);
    const Vec3 worldHmdUp = Normalize(localToCamWorldDir(hmdLocalUp), camUpRef);

    // Eye base positioned at player's animated Head/Eye anchor + calibrated forward/up offsets
    const Vec3 baseAnchor = hasHeadAnchor && IsFiniteVec3(headAnchorPos) ? headAnchorPos : origEye;
    Vec3 eyePos = Add(
        baseAnchor,
        Add(Scale(basis.flatForward, preset.forwardMeters),
            Add(Scale(basis.up, preset.upMeters), Scale(basis.right, preset.rightMeters))));

    // 6DOF HMD positional tracking relative to seated/standing neutral origin (tight neck-pivot bounds keep camera inside head)
    const bool hmdPosValid = (hmdPose.validFlags & 2u) != 0u;
    const Vec3 rawHmdPos{hmdPose.px, hmdPose.py, hmdPose.pz};
    if (hmdPosValid && IsFiniteVec3(rawHmdPos)) {
        const Vec3 deltaCheck = Sub(rawHmdPos, neutralHmdPos);
        if (!hasNeutralHmdPos || Dot(deltaCheck, deltaCheck) > 0.64f || std::fabs(deltaCheck.y) > 0.36f) {
            neutralHmdPos = rawHmdPos;
            hasNeutralHmdPos = true;
        }
        const Vec3 rawRel = Sub(rawHmdPos, neutralHmdPos);
        const Vec3 clampedRel{
            std::clamp(rawRel.x, -0.22f, 0.22f),
            std::clamp(rawRel.y, -0.35f, 0.12f),
            std::clamp(rawRel.z, -0.22f, 0.22f)
        };
        eyePos = Add(eyePos, localToFlatWorldDir(clampedRel));
    }

    // Pitch-coupled look-down collar clearance: prevents clipping into hollow collar/torso when glancing down
    const float lookDownFactor = std::clamp(-worldLookDir.y, 0.0f, 1.0f);
    if (lookDownFactor > 0.01f) {
        eyePos = Add(
            eyePos,
            Add(Scale(basis.flatForward, 0.065f * lookDownFactor),
                Scale(basis.up, 0.020f * lookDownFactor)));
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

    // Expand narrow third-person FOV to match OpenXR headset eye frustum + ATW overscan margin
    const float safeOrigFov = (std::isfinite(origFovDeg) && origFovDeg > 20.0f && origFovDeg < 130.0f)
        ? origFovDeg
        : 55.0f;
    const bool treatAsVerticalFov = hasVerticalEnable ? verticalEnable : (safeOrigFov < 68.0f);
    const float fallbackFov = safeOrigFov + preset.fovDeltaDeg;
    const float targetFov = ComputeOpenXrMatchedFovDeg(
        openXrLeftFov, openXrRightFov, treatAsVerticalFov, fallbackFov);

    out.eyePos = eyePos;
    out.lookAtPos = Add(eyePos, Scale(worldLookDir, 2.0f));
    out.cameraQuat = ComputeLookRotationQuat(worldLookDir, worldHmdUp);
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

    // Never hide player arms, hands, gauntlets, weapons, or cloth-simulated outerwear (cloak/cape)
    // because disabling cloth-simulated GameObjects freezes vertices at old world coords in 3rd-person.
    constexpr std::string_view kKeepTokens[] = {
        "arm", "hand", "gauntlet", "wrist", "finger", "sleeve", "glove",
        "katana", "sword", "weapon", "blade", "sheath", "scabbard", "oni",
        "cloak", "cape", "mantle", "cloth", "robe", "coat"
    };
    for (const auto token : kKeepTokens) {
        if (lower.find(token) != std::string_view::npos) {
            return false;
        }
    }

    // Hide head, hair, strands, face, neck, and eyes that obstruct FPP view
    constexpr std::string_view kHideTokens[] = {
        "head", "face", "hair", "strand", "ponytail", "chignon", "topknot", "mustache",
        "neck", "collar", "eyeball", "eye_", "_eye", "eyelash", "eyebrow", "teeth", "tooth",
        "jaw", "tongue", "beard", "brow", "lash", "hat", "helm", "mask", "earring"
    };
    for (const auto token : kHideTokens) {
        if (lower.find(token) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

inline bool ShouldHideJointName(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    std::string lower;
    lower.reserve(name.size());
    for (unsigned char ch : name) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }
    // Never scale Neck_0 / Neck_1 joints so child Head / L_Eye / R_Eye world transforms stay valid
    if (lower.find("neck") != std::string_view::npos) {
        return false;
    }
    return ShouldHideAccessoryName(name);
}

inline bool ShouldScaleJointWhenEyeTrackingActive(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    std::string lower;
    lower.reserve(name.size());
    for (unsigned char ch : name) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }
    // Preserve Neck -> Head -> L_Eye/R_Eye hierarchy unscaled; child Head/Hair/Cloak meshes hide via DrawDefault
    static constexpr std::string_view kProtectedJointTokens[] = {
        "neck", "head", "eye", "jaw", "face", "skull"
    };
    for (std::string_view tok : kProtectedJointTokens) {
        if (lower.find(tok) != std::string_view::npos) {
            return false;
        }
    }
    return ShouldHideJointName(name);
}

/// Debounces transient 1-3 frame reqFpp==0 drops from the host bridge so brief spikes
/// do not snap FOV or eject an active first-person session into a split-second zoom glitch.
inline bool ComputeReqFppGraceActive(
    uint32_t requestedFpp,
    bool allowFirstPerson,
    bool fppWasActive,
    uint32_t& ioDropStreak,
    uint32_t graceFrames = 4u) {
    if (!allowFirstPerson) {
        ioDropStreak = 0u;
        return false;
    }
    if (requestedFpp != 0u) {
        ioDropStreak = 0u;
        return false;
    }
    if (!fppWasActive) {
        return false;
    }
    ++ioDropStreak;
    return ioDropStreak < graceFrames;
}

} // namespace stereix::re_bridge
