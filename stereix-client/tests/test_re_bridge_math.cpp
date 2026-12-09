#include <gtest/gtest.h>

#include <cmath>

#include "adapters/reengine/stereix_re_bridge_math.h"

namespace {

using namespace stereix::re_bridge;

StereixPose6DOF IdentityHmdPose(float px = 0.0f, float py = 0.0f, float pz = 0.0f) {
    StereixPose6DOF pose{};
    pose.qw = 1.0f;
    pose.px = px;
    pose.py = py;
    pose.pz = pz;
    pose.validFlags = 3u;
    return pose;
}

TEST(ReBridgeMathTest, NeutralIdentityKeepsForwardAtHeadOffsetAndClearsPitch) {
    bool hasNeutral = false;
    Vec3 neutral{};
    Vec3 lastFwd{0.0f, 0.0f, -1.0f};
    const StereixPose6DOF hmd = IdentityHmdPose(0.0f, 1.65f, 0.0f);

    // Orig third-person camera behind and slightly elevated looking tilted downward toward player
    const Vec3 origEye{0.0f, 2.2f, 3.0f};
    const Vec3 origLookAt{0.0f, 1.5f, 0.0f};
    const Vec3 headBone{0.0f, 1.62f, 0.10f};

    const ComputedFppCamera out = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, headBone, 2u /*Eyes*/, hmd, hasNeutral, neutral, lastFwd, true, true);

    ASSERT_TRUE(out.applied);
    EXPECT_TRUE(hasNeutral);
    // Stage height (1.65m) was zeroed as neutral, so no vertical sky-high jump
    EXPECT_NEAR(out.eyePos.x, 0.0f, 1e-4f);
    EXPECT_NEAR(out.eyePos.y, 1.62f + PresetOffsetsForMode(2u).upMeters, 1e-4f);
    EXPECT_NEAR(out.eyePos.z, 0.10f - PresetOffsetsForMode(2u).forwardMeters, 1e-4f);

    // Look vector points along -Z (identity HMD aligned with gameplay flat XZ forward)
    const Vec3 lookDir = Normalize(Sub(out.lookAtPos, out.eyePos));
    EXPECT_NEAR(lookDir.x, 0.0f, 1e-4f);
    EXPECT_NEAR(lookDir.y, 0.0f, 1e-4f);
    EXPECT_NEAR(lookDir.z, -1.0f, 1e-4f);
    EXPECT_NEAR(out.rollDeg, 0.0f, 1e-4f);
    EXPECT_GE(out.fovDeg, 66.0f);
}

TEST(ReBridgeMathTest, LeftYawHeadRotationTurnsLookVectorLeftRelativeToGameplayForward) {
    bool hasNeutral = false;
    Vec3 neutral{};
    Vec3 lastFwd{0.0f, 0.0f, -1.0f};

    // +90 deg yaw around OpenXR +Y turns head left (-Z -> -X)
    constexpr float kHalfAngle = 0.78539816339f; // 45 deg
    StereixPose6DOF hmd{};
    hmd.qy = std::sin(kHalfAngle);
    hmd.qw = std::cos(kHalfAngle);
    hmd.validFlags = 3u;

    // Suppose character gameplay forward points along +X (player facing east)
    const Vec3 origEye{0.0f, 2.0f, 0.0f};
    const Vec3 origLookAt{3.0f, 1.8f, 0.0f};
    const Vec3 headBone{2.0f, 1.60f, 0.0f};

    const ComputedFppCamera out = ComputeFirstPersonCamera(
        origEye, origLookAt, 52.0f, 0.0f,
        true, headBone, 2u, hmd, hasNeutral, neutral, lastFwd);

    ASSERT_TRUE(out.applied);
    // Facing +X in RH Y-up: turning left faces -Z!
    const Vec3 lookDir = Normalize(Sub(out.lookAtPos, out.eyePos));
    EXPECT_NEAR(lookDir.x, 0.0f, 1e-4f);
    EXPECT_NEAR(lookDir.y, 0.0f, 1e-4f);
    EXPECT_NEAR(lookDir.z, -1.0f, 1e-4f);
}

TEST(ReBridgeMathTest, PositionalLeanMovesRelativeToAnchorAndClampsStageJump) {
    bool hasNeutral = false;
    Vec3 neutral{};
    Vec3 lastFwd{0.0f, 0.0f, -1.0f};
    const Vec3 origEye{0.0f, 2.0f, 2.0f};
    const Vec3 origLookAt{0.0f, 1.5f, 0.0f};
    const Vec3 headBone{0.0f, 1.60f, 0.0f};

    const StereixPose6DOF baseHmd = IdentityHmdPose(0.0f, 1.60f, 0.0f);
    const ComputedFppCamera frame1 = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, headBone, 1u /*Close*/, baseHmd, hasNeutral, neutral, lastFwd);

    // Lean right (+0.20m X), duck (-0.25m Y), lean forward (-0.15m Z in OpenXR)
    const StereixPose6DOF leanHmd = IdentityHmdPose(0.20f, 1.35f, -0.15f);
    const ComputedFppCamera frame2 = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, headBone, 1u, leanHmd, hasNeutral, neutral, lastFwd);

    ASSERT_TRUE(frame2.applied);
    EXPECT_NEAR(frame2.eyePos.x - frame1.eyePos.x, 0.20f, 1e-4f);
    EXPECT_NEAR(frame2.eyePos.y - frame1.eyePos.y, -0.25f, 1e-4f);
    EXPECT_NEAR(frame2.eyePos.z - frame1.eyePos.z, -0.15f, 1e-4f);
}

TEST(ReBridgeMathTest, AccessoryFilterHidesHeadHairAndPreservesArmsWeaponsAndCloakCloth) {
    EXPECT_TRUE(ShouldHideAccessoryName("ch0000_Head"));
    EXPECT_TRUE(ShouldHideAccessoryName("pl_Hair_Long"));
    EXPECT_TRUE(ShouldHideAccessoryName("Eyeball_L"));
    EXPECT_TRUE(ShouldHideAccessoryName("Neck_01"));

    // Cloth-simulated outerwear must stay unhidden so vertices never freeze in 3rd-person
    EXPECT_FALSE(ShouldHideAccessoryName("Cloak"));
    EXPECT_FALSE(ShouldHideAccessoryName("Cloak_Open"));
    EXPECT_FALSE(ShouldHideAccessoryName("Cloak_Close"));
    EXPECT_FALSE(ShouldHideAccessoryName("MantleCape"));
    EXPECT_FALSE(ShouldHideAccessoryName("High_Collar_Cloth"));
    EXPECT_FALSE(ShouldHideAccessoryName("ch0000_Body"));
    EXPECT_FALSE(ShouldHideAccessoryName("L_Arm_Gauntlet"));
    EXPECT_FALSE(ShouldHideAccessoryName("OniGauntletMesh"));
    EXPECT_FALSE(ShouldHideAccessoryName("wp_Katana_01"));
    EXPECT_FALSE(ShouldHideAccessoryName("R_Hand_Glove"));
    EXPECT_FALSE(ShouldHideAccessoryName("Left_Sleeve_Arm"));
}

TEST(ReBridgeMathTest, StabilizedEyeAnchorDampsCombatJitterAndSnapsOnTeleport) {
    StabilizedAnchorState state{};
    const Vec3 rootSteady{0.0f, 0.0f, 0.0f};
    const Vec3 initHead{0.0f, 1.62f, 0.0f};

    const Vec3 p0 = UpdateStabilizedEyeAnchor(initHead, true, rootSteady, 1.0f / 72.0f, state);
    EXPECT_TRUE(state.initialized);
    EXPECT_NEAR(p0.x, 0.0f, 1e-4f);
    EXPECT_NEAR(p0.y, 1.62f, 1e-4f);
    EXPECT_NEAR(p0.z, 0.0f, 1e-4f);

    // Alternating +/- 0.08m rapid sword-swing jitter at 72 Hz should stay well below peak excursion
    Vec3 smoothed{};
    float maxHoriz = 0.0f;
    float maxVertDelta = 0.0f;
    for (int i = 0; i < 12; ++i) {
        const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
        const Vec3 jitteredHead{0.08f * sign, 1.62f + 0.06f * sign, -0.05f * sign};
        smoothed = UpdateStabilizedEyeAnchor(jitteredHead, true, rootSteady, 1.0f / 72.0f, state);
        maxHoriz = std::max(maxHoriz, std::fabs(smoothed.x));
        maxVertDelta = std::max(maxVertDelta, std::fabs(smoothed.y - 1.62f));
    }
    EXPECT_LT(maxHoriz, 0.08f * 0.65f);
    EXPECT_LT(maxVertDelta, 0.06f * 0.35f);

    // Climbing stairs (+0.25m root Y) should track cleanly without losing eye height
    const Vec3 stairRoot{0.0f, 0.25f, -0.40f};
    const Vec3 stairHead{0.0f, 1.87f, -0.40f};
    for (int i = 0; i < 20; ++i) {
        smoothed = UpdateStabilizedEyeAnchor(stairHead, true, stairRoot, 1.0f / 72.0f, state);
    }
    EXPECT_NEAR(smoothed.y, 1.87f, 0.03f);

    // Sudden teleport > 1.5m snaps immediately
    const Vec3 teleportHead{12.0f, 4.0f, -8.0f};
    const Vec3 teleportRoot{12.0f, 2.38f, -8.0f};
    const Vec3 snapped = UpdateStabilizedEyeAnchor(teleportHead, true, teleportRoot, 1.0f / 72.0f, state);
    EXPECT_NEAR(snapped.x, 12.0f, 1e-4f);
    EXPECT_NEAR(snapped.y, 4.0f, 1e-4f);
    EXPECT_NEAR(snapped.z, -8.0f, 1e-4f);
}

TEST(ReBridgeMathTest, ComputeLookRotationQuatMatchesForwardAndUpAxes) {
    // 1. Identity -Z forward, +Y up
    const Quat qId = ComputeLookRotationQuat({0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f});
    const Vec3 idFwd = RotateByQuat(qId, {0.0f, 0.0f, -1.0f});
    const Vec3 idUp = RotateByQuat(qId, {0.0f, 1.0f, 0.0f});
    EXPECT_NEAR(idFwd.x, 0.0f, 1e-4f);
    EXPECT_NEAR(idFwd.y, 0.0f, 1e-4f);
    EXPECT_NEAR(idFwd.z, -1.0f, 1e-4f);
    EXPECT_NEAR(idUp.y, 1.0f, 1e-4f);

    // 2. Left yaw (-X forward) + 20 degree head tilt roll
    const float rollRad = 20.0f * 0.0174532925f;
    const Vec3 tiltedUp{0.0f, std::cos(rollRad), std::sin(rollRad)};
    const Quat qLeft = ComputeLookRotationQuat({-1.0f, 0.0f, 0.0f}, tiltedUp);
    const Vec3 leftFwd = RotateByQuat(qLeft, {0.0f, 0.0f, -1.0f});
    const Vec3 leftUp = RotateByQuat(qLeft, {0.0f, 1.0f, 0.0f});
    EXPECT_NEAR(leftFwd.x, -1.0f, 1e-4f);
    EXPECT_NEAR(leftFwd.y, 0.0f, 1e-4f);
    EXPECT_NEAR(leftFwd.z, 0.0f, 1e-4f);
    EXPECT_NEAR(leftUp.y, tiltedUp.y, 1e-4f);
    EXPECT_NEAR(leftUp.z, tiltedUp.z, 1e-4f);

    // 3. Pitched +30 deg upward + diagonal XZ direction
    const float pitchRad = 30.0f * 0.0174532925f;
    const Vec3 targetFwd = Normalize({0.5f, std::sin(pitchRad), -std::cos(pitchRad)});
    const Quat qDiag = ComputeLookRotationQuat(targetFwd, {0.0f, 1.0f, 0.0f});
    const Vec3 diagFwd = RotateByQuat(qDiag, {0.0f, 0.0f, -1.0f});
    EXPECT_NEAR(diagFwd.x, targetFwd.x, 1e-4f);
    EXPECT_NEAR(diagFwd.y, targetFwd.y, 1e-4f);
    EXPECT_NEAR(diagFwd.z, targetFwd.z, 1e-4f);

    // 4. Degenerate straight-up look vector stays finite and unit-length
    const Quat qUp = ComputeLookRotationQuat({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    const Vec3 upFwd = RotateByQuat(qUp, {0.0f, 0.0f, -1.0f});
    EXPECT_NEAR(upFwd.x, 0.0f, 1e-4f);
    EXPECT_NEAR(upFwd.y, 1.0f, 1e-4f);
    EXPECT_NEAR(upFwd.z, 0.0f, 1e-4f);

    // 5. ComputeFirstPersonCamera populates cameraQuat consistently with lookAtPos - eyePos
    bool hasNeutral = false;
    Vec3 neutral{};
    Vec3 lastFwd{0.0f, 0.0f, -1.0f};
    const StereixPose6DOF hmd = IdentityHmdPose(0.0f, 1.65f, 0.0f);
    const ComputedFppCamera cam = ComputeFirstPersonCamera(
        {0.0f, 2.0f, 3.0f}, {3.0f, 1.7f, 0.0f}, 55.0f, 0.0f,
        true, {1.0f, 1.62f, 1.0f}, 2u, hmd, hasNeutral, neutral, lastFwd, true, true);
    ASSERT_TRUE(cam.applied);
    const Vec3 camFwdFromQuat = RotateByQuat(cam.cameraQuat, {0.0f, 0.0f, -1.0f});
    const Vec3 camFwdFromLookAt = Normalize(Sub(cam.lookAtPos, cam.eyePos));
    EXPECT_NEAR(camFwdFromQuat.x, camFwdFromLookAt.x, 1e-4f);
    EXPECT_NEAR(camFwdFromQuat.y, camFwdFromLookAt.y, 1e-4f);
    EXPECT_NEAR(camFwdFromQuat.z, camFwdFromLookAt.z, 1e-4f);
}

TEST(ReBridgeMathTest, ResolveWorldHeadPositionPrefersEyeMidpointAndRejectsOriginLocalHead) {
    // 1. Live WorldMatrix for L_Eye and R_Eye far from origin beats origin-local joint position
    const Vec3 rootPos{3.03f, 8.00f, -15.00f};
    const Quat rootRot{0.0f, 0.0f, 0.0f, 1.0f};
    const Vec3 lEyeWM{3.00f, 9.61f, -15.02f};
    const Vec3 rEyeWM{3.06f, 9.61f, -15.02f};
    const Vec3 localHead{0.0f, 1.57f, -0.01f};

    const WorldHeadResolution eyeRes = ResolveWorldHeadPosition(
        true, rootPos, true, rootRot,
        true, lEyeWM, true, localHead,
        true, rEyeWM, true, localHead,
        true, {3.03f, 9.60f, -15.00f}, true, localHead);
    ASSERT_TRUE(eyeRes.valid);
    EXPECT_TRUE(eyeRes.usedExactEyeMidpoint);
    EXPECT_STREQ(eyeRes.source, "EyeMidpoint");
    EXPECT_NEAR(eyeRes.worldPos.x, 3.03f, 1e-4f);
    EXPECT_NEAR(eyeRes.worldPos.y, 9.61f, 1e-4f);
    EXPECT_NEAR(eyeRes.worldPos.z, -15.02f, 1e-4f);

    // 2. When WorldMatrix is unavailable and JointPosition is character-local near (0, 1.57, 0.20),
    // reject origin-local head as world-space and rotate local offset onto rootWorld
    const Quat yaw90{0.0f, 0.70710678f, 0.0f, 0.70710678f};
    const WorldHeadResolution localFallback = ResolveWorldHeadPosition(
        true, {3.0f, 8.0f, -15.0f}, true, yaw90,
        false, {}, false, {},
        false, {}, false, {},
        false, {}, true, {0.0f, 1.57f, 0.20f});
    ASSERT_TRUE(localFallback.valid);
    EXPECT_FALSE(localFallback.usedExactEyeMidpoint);
    EXPECT_STREQ(localFallback.source, "RootPlusLocalJoint");
    EXPECT_NEAR(localFallback.worldPos.x, 3.20f, 1e-4f);
    EXPECT_NEAR(localFallback.worldPos.y, 9.57f, 1e-4f);
    EXPECT_NEAR(localFallback.worldPos.z, -15.00f, 1e-4f);

    // 3. When all joints fail, fall back cleanly to player rootPos + 1.58m height
    const WorldHeadResolution rootHeight = ResolveWorldHeadPosition(
        true, {3.0f, 8.0f, -15.0f}, true, rootRot,
        false, {}, false, {},
        false, {}, false, {},
        false, {}, false, {});
    ASSERT_TRUE(rootHeight.valid);
    EXPECT_FALSE(rootHeight.usedExactEyeMidpoint);
    EXPECT_STREQ(rootHeight.source, "RootHeightFallback");
    EXPECT_NEAR(rootHeight.worldPos.y, 9.58f, 1e-4f);
}

TEST(ReBridgeMathTest, CameraScenePolicyAllowsGameplayAndNpcDialogueButBlocksCutscenes) {
    const CameraScenePolicy noPlayer = EvaluateCameraScenePolicy(
        false, false, false, 0, false, false, false, false, 0.0f);
    EXPECT_FALSE(noPlayer.allowFirstPerson);
    EXPECT_EQ(noPlayer.sceneHint, STEREIX_SCENE_HINT_MAIN_MENU);

    // Explicit cutscene/movie/controller signal disables FPP regardless of active camera type
    const CameraScenePolicy externalCut = EvaluateCameraScenePolicy(
        true, true, true, 0, true, true, false, true, 4.0f);
    EXPECT_FALSE(externalCut.allowFirstPerson);
    EXPECT_EQ(externalCut.sceneHint, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE);
    EXPECT_STREQ(externalCut.reason, "external_cutscene_or_movie");

    // Gameplay (0), Action (1), and NPC Dialogue (4) without external cutscene allow FPP at 4.29m
    for (int32_t camType : {0, 1, 4}) {
        const CameraScenePolicy allowed = EvaluateCameraScenePolicy(
            true, false, true, camType, false, false, camType == 4, true, 4.29f);
        EXPECT_TRUE(allowed.allowFirstPerson);
        EXPECT_EQ(allowed.sceneHint, STEREIX_SCENE_HINT_GAMEPLAY);
    }

    // Flyover cutscene camera >16m away (even if activeCamType remains 0) leaves camera untouched
    const CameraScenePolicy farCutscene = EvaluateCameraScenePolicy(
        true, false, true, 0, false, true, false, true, 140.46f);
    EXPECT_FALSE(farCutscene.allowFirstPerson);
    EXPECT_EQ(farCutscene.sceneHint, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE);
    EXPECT_STREQ(farCutscene.reason, "far_cutscene_camera");

    // MOTION (2) and RAIL (3) cutscenes leave original camera untouched
    for (int32_t cutsceneType : {2, 3}) {
        const CameraScenePolicy blocked = EvaluateCameraScenePolicy(
            true, false, true, cutsceneType, false, false, false, true, 3.0f);
        EXPECT_FALSE(blocked.allowFirstPerson);
        EXPECT_EQ(blocked.sceneHint, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE);
        EXPECT_STREQ(blocked.reason, "cam_type_cutscene_or_motion");
    }

    // Cutscene / rail / timeline / photo controller type classification
    EXPECT_TRUE(IsCutsceneControllerTypeName("app.CutsceneCameraController"));
    EXPECT_TRUE(IsCutsceneControllerTypeName("app.RailCameraController"));
    EXPECT_TRUE(IsCutsceneControllerTypeName("app.PhotographCameraController"));
    EXPECT_TRUE(IsCutsceneControllerTypeName("via.timeline.TimelineCamera"));
    EXPECT_FALSE(IsCutsceneControllerTypeName("app.GameCameraController"));
    EXPECT_FALSE(IsCutsceneControllerTypeName("app.ActionCameraController"));
    EXPECT_FALSE(IsCutsceneControllerTypeName("app.DialogueCameraController"));
    EXPECT_FALSE(IsCutsceneControllerTypeName("via.Camera"));

    // Title/loading uninitialized camType (-1) & default spawn origin must NOT trigger FPP
    const CameraScenePolicy uninitCamType = EvaluateCameraScenePolicy(
        true, false, false, -1, false, true, false, true, 6.50f, true, 40.7f, false);
    EXPECT_FALSE(uninitCamType.allowFirstPerson);
    EXPECT_EQ(uninitCamType.sceneHint, STEREIX_SCENE_HINT_MAIN_MENU);
    EXPECT_STREQ(uninitCamType.reason, "cam_type_uninitialized");

    EXPECT_TRUE(IsDefaultSpawnOriginPose(true, {0.0f, 0.0f, 0.0f}, {-2.60f, 1.00f, 6.00f}));
    EXPECT_FALSE(IsDefaultSpawnOriginPose(true, {0.32f, -8.85f, 24.19f}, {0.66f, -8.43f, 28.45f}));
    const CameraScenePolicy spawnOrigin = EvaluateCameraScenePolicy(
        true, false, true, 0, false, true, false, true, 6.50f, true, 40.7f, true);
    EXPECT_FALSE(spawnOrigin.allowFirstPerson);
    EXPECT_EQ(spawnOrigin.sceneHint, STEREIX_SCENE_HINT_MAIN_MENU);
    EXPECT_STREQ(spawnOrigin.reason, "default_spawn_origin");

    // Extreme telephoto FOV (< 22 deg during active gameplay cam, or < 33 deg otherwise) stays untouched as cutscene
    for (float extremeFov : {19.2f, 13.7f}) {
        const CameraScenePolicy telephotoCutscene = EvaluateCameraScenePolicy(
            true, false, true, 0, false, true, false, true, 6.50f, true, extremeFov, false);
        EXPECT_FALSE(telephotoCutscene.allowFirstPerson);
        EXPECT_EQ(telephotoCutscene.sceneHint, STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE);
        EXPECT_STREQ(telephotoCutscene.reason, "cinematic_narrow_fov");
    }
    const CameraScenePolicy dialogueTelephoto = EvaluateCameraScenePolicy(
        true, false, true, 4, false, false, true, true, 6.50f, true, 31.0f, false);
    EXPECT_FALSE(dialogueTelephoto.allowFirstPerson);
    EXPECT_STREQ(dialogueTelephoto.reason, "cinematic_narrow_fov");

    // Non-gameplay close-up cutscene shot (< 0.65m) or narrow-FOV close-up (< 1.35m & < 37 deg) blocks FPP
    const CameraScenePolicy closeupCutscene = EvaluateCameraScenePolicy(
        true, false, true, 4, false, false, true, true, 0.50f, true, 44.0f, false);
    EXPECT_FALSE(closeupCutscene.allowFirstPerson);
    EXPECT_STREQ(closeupCutscene.reason, "closeup_cutscene_camera");

    const CameraScenePolicy narrowCloseup = EvaluateCameraScenePolicy(
        true, false, true, 4, false, false, true, true, 1.08f, true, 36.0f, false);
    EXPECT_FALSE(narrowCloseup.allowFirstPerson);
    EXPECT_STREQ(narrowCloseup.reason, "closeup_cutscene_camera");

    const CameraScenePolicy midFarCutscene = EvaluateCameraScenePolicy(
        true, false, true, 0, false, true, false, true, 13.58f, true, 41.2f, false);
    EXPECT_FALSE(midFarCutscene.allowFirstPerson);
    EXPECT_STREQ(midFarCutscene.reason, "far_cutscene_camera");

    // Enemy lock-on (inputRotationFixed == true) MUST stay in First-Person even in close quarters (dist 1.02m, fov 37.5)
    const CameraScenePolicy enemyLockOn = EvaluateCameraScenePolicy(
        true, false, true, 0, true, true, false, true, 1.02f, true, 37.5f, false, true);
    EXPECT_TRUE(enemyLockOn.allowFirstPerson);
    EXPECT_EQ(enemyLockOn.sceneHint, STEREIX_SCENE_HINT_GAMEPLAY);

    // Normal gameplay FOV (44.1 deg) with camType 0/1/4 succeeds
    for (int32_t camType : {0, 1, 4}) {
        const CameraScenePolicy gameplayNormalFov = EvaluateCameraScenePolicy(
            true, false, true, camType, false, true, camType == 4, true, 4.29f, true, 44.1f, false);
        EXPECT_TRUE(gameplayNormalFov.allowFirstPerson);
        EXPECT_EQ(gameplayNormalFov.sceneHint, STEREIX_SCENE_HINT_GAMEPLAY);
    }
}

TEST(ReBridgeMathTest, PreserveGamePitchFollowsMouseUpDownOnNullHmdAndNeckJointIsNotScaled) {
    // 1. On stationary null HMD, preserveGamePitch lets mouse aim vertically up and down while anchoring at EyeMidpoint
    bool hasNeutralUp = false;
    Vec3 neutralUp{};
    Vec3 lastFwdUp{0.0f, 0.0f, -1.0f};
    const StereixPose6DOF nullHmd = IdentityHmdPose(0.0f, 0.0f, 0.0f);
    const Vec3 eyeMid{10.0f, 9.61f, -15.0f};

    const ComputedFppCamera lookUp = ComputeFirstPersonCamera(
        {10.0f, 9.2f, -12.0f}, {10.0f, 10.2f, -15.0f}, 55.0f, 0.0f,
        true, eyeMid, 2u, nullHmd, hasNeutralUp, neutralUp, lastFwdUp, true, true, true, true);
    ASSERT_TRUE(lookUp.applied);
    const Vec3 fwdUp = Normalize(Sub(lookUp.lookAtPos, lookUp.eyePos));
    EXPECT_GT(fwdUp.y, 0.25f);
    // Preset 2 with usingExactEyeMidpoint=true applies calibrated forward + up offsets to clear hollow collar
    EXPECT_NEAR(lookUp.eyePos.y, eyeMid.y + PresetOffsetsForMode(2u, true).upMeters, 1e-4f);
    EXPECT_NEAR(lookUp.eyePos.z, eyeMid.z - PresetOffsetsForMode(2u, true).forwardMeters, 1e-4f);

    bool hasNeutralDown = false;
    Vec3 neutralDown{};
    Vec3 lastFwdDown{0.0f, 0.0f, -1.0f};
    const ComputedFppCamera lookDown = ComputeFirstPersonCamera(
        {10.0f, 10.6f, -12.0f}, {10.0f, 8.8f, -15.0f}, 55.0f, 0.0f,
        true, eyeMid, 2u, nullHmd, hasNeutralDown, neutralDown, lastFwdDown, true, true, true, true);
    ASSERT_TRUE(lookDown.applied);
    const Vec3 fwdDown = Normalize(Sub(lookDown.lookAtPos, lookDown.eyePos));
    EXPECT_LT(fwdDown.y, -0.15f);

    // 2. Neck_0 / Neck_1 joints must NOT be scaled so child Head/Eye world transforms remain intact
    EXPECT_FALSE(ShouldHideJointName("Neck_0"));
    EXPECT_FALSE(ShouldHideJointName("Neck_1"));
    EXPECT_FALSE(ShouldHideJointName("ch0000_Neck"));
    EXPECT_TRUE(ShouldHideJointName("Head"));
    EXPECT_TRUE(ShouldHideJointName("ch0000_Head"));
    EXPECT_TRUE(ShouldHideJointName("Hair_01"));

    // 3. When live eye-midpoint tracking is active, keep Neck -> Head -> L_Eye/R_Eye unscaled
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("Neck_0"));
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("Neck_1"));
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("Head"));
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("L_Eye"));
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("R_Eye"));
    EXPECT_TRUE(ShouldScaleJointWhenEyeTrackingActive("Hair_01"));
    EXPECT_FALSE(ShouldScaleJointWhenEyeTrackingActive("Cloak_01"));
    EXPECT_TRUE(ShouldScaleJointWhenEyeTrackingActive("Helmet"));
}

TEST(ReBridgeMathTest, ViewMatrixRoundTripAndNativeCallScannerAndOriginGuard) {
    // 1. Round-trip BuildViewMatrixFromPose -> ExtractPoseFromViewMatrix across yaw/pitch/roll
    const Vec3 eye{1.25f, -8.84f, 23.32f};
    const Quat q = ComputeLookRotationQuat(
        Normalize({0.4f, 0.2f, -0.8f}),
        Normalize({0.1f, 0.95f, 0.15f}));
    const Mat4 viewMat = BuildViewMatrixFromPose(eye, q);

    Vec3 outEye{};
    Vec3 outFwd{};
    Vec3 outUp{};
    ASSERT_TRUE(ExtractPoseFromViewMatrix(viewMat, outEye, outFwd, outUp));
    EXPECT_NEAR(outEye.x, eye.x, 1e-4f);
    EXPECT_NEAR(outEye.y, eye.y, 1e-4f);
    EXPECT_NEAR(outEye.z, eye.z, 1e-4f);

    const Vec3 expectedFwd = RotateByQuat(q, {0.0f, 0.0f, -1.0f});
    const Vec3 expectedUp = RotateByQuat(q, {0.0f, 1.0f, 0.0f});
    EXPECT_NEAR(outFwd.x, expectedFwd.x, 1e-4f);
    EXPECT_NEAR(outFwd.y, expectedFwd.y, 1e-4f);
    EXPECT_NEAR(outFwd.z, expectedFwd.z, 1e-4f);
    EXPECT_NEAR(outUp.x, expectedUp.x, 1e-4f);
    EXPECT_NEAR(outUp.y, expectedUp.y, 1e-4f);
    EXPECT_NEAR(outUp.z, expectedUp.z, 1e-4f);

    // 2. Verify point transformation into camera space: P = eye + 2*right + 1*up + 5*fwd -> (2, 1, -5)
    const Vec3 right = RotateByQuat(q, {1.0f, 0.0f, 0.0f});
    const Vec3 worldPt = Add(eye, Add(Scale(right, 2.0f), Add(Scale(expectedUp, 1.0f), Scale(expectedFwd, 5.0f))));
    const float camX = worldPt.x * viewMat.row[0].x + worldPt.y * viewMat.row[1].x + worldPt.z * viewMat.row[2].x + viewMat.row[3].x;
    const float camY = worldPt.x * viewMat.row[0].y + worldPt.y * viewMat.row[1].y + worldPt.z * viewMat.row[2].y + viewMat.row[3].y;
    const float camZ = worldPt.x * viewMat.row[0].z + worldPt.y * viewMat.row[1].z + worldPt.z * viewMat.row[2].z + viewMat.row[3].z;
    EXPECT_NEAR(camX, 2.0f, 1e-4f);
    EXPECT_NEAR(camY, 1.0f, 1e-4f);
    EXPECT_NEAR(camZ, -5.0f, 1e-4f);

    // 3. Verify x64 wrapper machine-code scanner resolves all 3 RE Engine patterns & rejects noise
    const uintptr_t baseAddr = 0x140001000ull;
    const uint8_t pat1[] = {0x90, 0x49, 0x8B, 0xC8, 0xE8, 0x10, 0x00, 0x00, 0x00, 0xC3};
    EXPECT_EQ(FindNativeViewMatrixCallTarget(pat1, sizeof(pat1), baseAddr), baseAddr + 1 + 8 + 0x10);

    const uint8_t pat2[] = {0x48, 0x8B, 0xCB, 0xE8, 0xF0, 0xFF, 0xFF, 0xFF}; // rel32 = -16
    EXPECT_EQ(FindNativeViewMatrixCallTarget(pat2, sizeof(pat2), baseAddr), baseAddr + 8 - 16);

    const uint8_t pat3[] = {0x48, 0x89, 0xF2, 0xE8, 0x00, 0x02, 0x00, 0x00};
    EXPECT_EQ(FindNativeViewMatrixCallTarget(pat3, sizeof(pat3), baseAddr), baseAddr + 8 + 0x200);

    const uint8_t noMatch[] = {0x90, 0x90, 0xC3, 0x49, 0x8B, 0xC8, 0x00, 0x00};
    EXPECT_EQ(FindNativeViewMatrixCallTarget(noMatch, sizeof(noMatch), baseAddr), 0u);

    // 4. Block loading origin whenever player root is at (0,0,0), even if loading camera moved off (-2.60, 1.00, 6.00)
    EXPECT_TRUE(IsDefaultSpawnOriginPose(true, {0.0f, 0.0f, 0.0f}, {-0.53f, 1.30f, -2.60f}));
    EXPECT_FALSE(IsDefaultSpawnOriginPose(true, {0.32f, -8.85f, 24.19f}, {-0.53f, 1.30f, -2.60f}));
}

TEST(ReBridgeMathTest, DecodeX64JumpStubResolvesTrampolines) {
    const uintptr_t addr = 0x1448324E0ull;

    // 1. E9 rel32 (positive & negative)
    const uint8_t jmpNearPos[] = {0xE9, 0x20, 0x01, 0x00, 0x00};
    const JumpTargetStep sPos = DecodeX64JumpStub(jmpNearPos, sizeof(jmpNearPos), addr);
    EXPECT_TRUE(sPos.isJump);
    EXPECT_FALSE(sPos.indirectPtr);
    EXPECT_EQ(sPos.address, addr + 5 + 0x120);

    const uint8_t jmpNearNeg[] = {0xE9, 0xFC, 0xFF, 0xFF, 0xFF}; // rel32 = -4
    const JumpTargetStep sNeg = DecodeX64JumpStub(jmpNearNeg, sizeof(jmpNearNeg), addr);
    EXPECT_TRUE(sNeg.isJump);
    EXPECT_FALSE(sNeg.indirectPtr);
    EXPECT_EQ(sNeg.address, addr + 5 - 4);

    // 2. EB rel8
    const uint8_t jmpShort[] = {0xEB, 0x10};
    const JumpTargetStep sShort = DecodeX64JumpStub(jmpShort, sizeof(jmpShort), addr);
    EXPECT_TRUE(sShort.isJump);
    EXPECT_FALSE(sShort.indirectPtr);
    EXPECT_EQ(sShort.address, addr + 2 + 0x10);

    // 3. FF 25 00 00 00 00 (RIP-relative indirect jump pointer slot at addr + 6)
    const uint8_t jmpInd[] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    const JumpTargetStep sInd = DecodeX64JumpStub(jmpInd, sizeof(jmpInd), addr);
    EXPECT_TRUE(sInd.isJump);
    EXPECT_TRUE(sInd.indirectPtr);
    EXPECT_EQ(sInd.address, addr + 6);

    // 4. 48 B8 <imm64> FF E0 (mov rax, imm64; jmp rax)
    const uint8_t jmpRax[] = {0x48, 0xB8, 0x80, 0x48, 0xFE, 0x14, 0xFF, 0x7F, 0x00, 0x00, 0xFF, 0xE0};
    const JumpTargetStep sRax = DecodeX64JumpStub(jmpRax, sizeof(jmpRax), addr);
    EXPECT_TRUE(sRax.isJump);
    EXPECT_FALSE(sRax.indirectPtr);
    EXPECT_EQ(sRax.address, 0x00007FFF14FE4880ull);

    // 5. Normal function prologue is not treated as a jump trampoline
    const uint8_t prologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83};
    const JumpTargetStep sPrologue = DecodeX64JumpStub(prologue, sizeof(prologue), addr);
    EXPECT_FALSE(sPrologue.isJump);
}

TEST(ReBridgeMathTest, BodyYawFollowRespectsDeadzoneAndTurnsSmoothly) {
    const Quat idRoot{0.0f, 0.0f, 0.0f, 1.0f}; // +Z forward

    // Within +/-12 deg deadzone -> no body turn requested and turningActive stays false
    bool turning = false;
    const float withinRad = 8.0f * 0.01745329252f;
    const BodyYawFollowResult smallLook = ComputeBodyYawFollowStep(
        idRoot, {std::sin(withinRad), 0.0f, std::cos(withinRad)}, 1.0f / 72.0f,
        12.0f, 9.0f, 7.5f, &turning, 3.0f);
    EXPECT_FALSE(smallLook.shouldTurn);
    EXPECT_FALSE(turning);
    EXPECT_NEAR(smallLook.stepYawRad, 0.0f, 1e-6f);

    // Turning +90 deg toward +X rotates +Z body forward smoothly toward +X
    const BodyYawFollowResult turnRight = ComputeBodyYawFollowStep(
        idRoot, {1.0f, 0.0f, 0.0f}, 1.0f / 60.0f, 12.0f, 9.0f, 7.5f, &turning, 3.0f);
    EXPECT_TRUE(turnRight.shouldTurn);
    EXPECT_TRUE(turning);
    EXPECT_GT(turnRight.stepYawRad, 0.0f);
    const Vec3 steppedRightFwd = RotateByQuat(turnRight.newRootRot, {0.0f, 0.0f, 1.0f});
    EXPECT_GT(steppedRightFwd.x, 0.0f);

    // Turning -90 deg toward -X rotates +Z body forward smoothly toward -X
    const BodyYawFollowResult turnLeft = ComputeBodyYawFollowStep(
        idRoot, {-1.0f, 0.0f, 0.0f}, 1.0f / 60.0f, 12.0f, 9.0f, 7.5f);
    EXPECT_TRUE(turnLeft.shouldTurn);
    EXPECT_LT(turnLeft.stepYawRad, 0.0f);
    const Vec3 steppedLeftFwd = RotateByQuat(turnLeft.newRootRot, {0.0f, 0.0f, 1.0f});
    EXPECT_LT(steppedLeftFwd.x, 0.0f);

    // Multi-step hysteresis convergence brings body all the way inside <= 3 deg settle window (not stuck 18 deg crooked!)
    Quat curRot = idRoot;
    turning = false;
    for (int i = 0; i < 90; ++i) {
        const BodyYawFollowResult step = ComputeBodyYawFollowStep(
            curRot, {1.0f, 0.0f, 0.0f}, 1.0f / 60.0f, 12.0f, 9.0f, 7.5f, &turning, 3.0f);
        curRot = step.newRootRot;
    }
    const BodyYawFollowResult settled = ComputeBodyYawFollowStep(
        curRot, {1.0f, 0.0f, 0.0f}, 1.0f / 60.0f, 12.0f, 9.0f, 7.5f, &turning, 3.0f);
    EXPECT_FALSE(settled.shouldTurn);
    EXPECT_FALSE(turning);
    EXPECT_LT(std::fabs(settled.deltaYawRad) * 57.2957795f, 3.5f);
}

TEST(ReBridgeMathTest, ResidualSpineTwistClampsAndDecays) {
    float smoothed = 0.0f;
    // Large 120 deg pinned yaw -> clamps strictly to +55 deg (~0.9599 rad)
    for (int i = 0; i < 90; ++i) {
        ComputeResidualSpineTwistRad(120.0f * 0.01745329252f, 18.0f, 55.0f, 1.0f / 60.0f, smoothed);
    }
    constexpr float kMaxTwistRad = 55.0f * 0.01745329252f;
    EXPECT_NEAR(smoothed, kMaxTwistRad, 0.01f);

    // Returning inside the deadzone decays spine twist cleanly back toward 0
    for (int i = 0; i < 90; ++i) {
        ComputeResidualSpineTwistRad(5.0f * 0.01745329252f, 18.0f, 55.0f, 1.0f / 60.0f, smoothed);
    }
    EXPECT_NEAR(smoothed, 0.0f, 0.01f);
}

TEST(ReBridgeMathTest, CutsceneHysteresisEliminatesMidCutsceneFlicker) {
    CutsceneHysteresisState state{};
    const float dt = 0.1f; // 100 ms per step for compact trace replay

    struct ShotSample {
        int32_t camType;
        float dist;
        float fov;
        int steps;
    };
    // Mirrors exact cutscene sequence observed in re_bridge.log
    const ShotSample cutsceneShots[] = {
        {0, 103.01f, 41.1f, 3}, // wide flyover
        {0, 13.58f,  41.2f, 5}, // medium shot (<1s)
        {0, 140.46f, 39.8f, 3}, // wide cutaway
        {0, 28.17f,  19.2f, 4}, // telephoto
        {0, 1.08f,   36.0f, 4}, // narrow-FOV closeup
        {0, 4.26f,   44.0f, 8}, // brief normal-looking 0.8s shot mid-cutscene -> MUST stay 3rd-person!
        {3, 1.88f,   35.1f, 5}, // camType=3 rail shot -> resets cooldown
    };
    for (const auto& shot : cutsceneShots) {
        for (int i = 0; i < shot.steps; ++i) {
            const CameraScenePolicy raw = EvaluateCameraScenePolicy(
                true, false, true, shot.camType, true, true, false, true, shot.dist, true, shot.fov, false);
            const CameraScenePolicy res = ApplyCutsceneHysteresis(
                raw, dt, shot.fov, true, shot.dist, state, 2.5f);
            EXPECT_FALSE(res.allowFirstPerson) << "Unexpected FPP flicker during cutscene camType="
                                               << shot.camType << " dist=" << shot.dist << " fov=" << shot.fov;
        }
    }

    // Real gameplay (camType=0, dist=4.29m, fov=44.0): stays 3rd-person until >= 2.5s uninterrupted
    for (int i = 0; i < 24; ++i) { // 2.4s
        const CameraScenePolicy raw = EvaluateCameraScenePolicy(
            true, false, true, 0, true, true, false, true, 4.29f, true, 44.0f, false);
        const CameraScenePolicy res = ApplyCutsceneHysteresis(raw, dt, 44.0f, true, 4.29f, state, 2.5f);
        EXPECT_FALSE(res.allowFirstPerson);
    }
    for (int i = 0; i < 2; ++i) { // cross 2.5s threshold -> unlocks clean FPP
        const CameraScenePolicy raw = EvaluateCameraScenePolicy(
            true, false, true, 0, true, true, false, true, 4.29f, true, 44.0f, false);
        const CameraScenePolicy res = ApplyCutsceneHysteresis(raw, dt, 44.0f, true, 4.29f, state, 2.5f);
        if (i == 1) {
            EXPECT_TRUE(res.allowFirstPerson);
            EXPECT_FALSE(state.inCutsceneLock);
        }
    }

    // Engaging Enemy Lock-On in gameplay (inputRotationFixed=true, close combat dist=1.02m, fov=37.5) stays FPP!
    const CameraScenePolicy rawLockOn = EvaluateCameraScenePolicy(
        true, false, true, 0, true, true, false, true, 1.02f, true, 37.5f, false, true);
    const CameraScenePolicy resLockOn = ApplyCutsceneHysteresis(rawLockOn, dt, 37.5f, true, 1.02f, state, 2.5f);
    EXPECT_TRUE(resLockOn.allowFirstPerson);
    EXPECT_FALSE(state.inCutsceneLock);
}

TEST(ReBridgeMathTest, ReqFppGraceHoldsThroughTransientDropsAndExitsCleanlyOnSustainedDrop) {
    uint32_t dropStreak = 0u;
    // Frames 1..3 of reqFpp==0 while FPP was active hold FPP cleanly
    EXPECT_TRUE(ComputeReqFppGraceActive(0u, true, true, dropStreak, 4u));
    EXPECT_EQ(dropStreak, 1u);
    EXPECT_TRUE(ComputeReqFppGraceActive(0u, true, true, dropStreak, 4u));
    EXPECT_EQ(dropStreak, 2u);
    EXPECT_TRUE(ComputeReqFppGraceActive(0u, true, true, dropStreak, 4u));
    EXPECT_EQ(dropStreak, 3u);

    // Frame 4 (sustained off request) tears down FPP cleanly
    EXPECT_FALSE(ComputeReqFppGraceActive(0u, true, true, dropStreak, 4u));
    EXPECT_EQ(dropStreak, 4u);

    // Active preset resets streak immediately
    EXPECT_FALSE(ComputeReqFppGraceActive(2u, true, true, dropStreak, 4u));
    EXPECT_EQ(dropStreak, 0u);
}

TEST(ReBridgeMathTest, LookDownPitchAdvancesEyeForwardToClearCollar) {
    const StereixPose6DOF nullHmd = IdentityHmdPose(0.0f, 0.0f, 0.0f);
    const Vec3 headAnchor{0.0f, 1.62f, 0.0f};

    // Level gaze (worldLookDir.y >= 0 -> zero look-down collar clearance)
    bool hasNeutralLevel = false;
    Vec3 neutralLevel{};
    Vec3 lastFwdLevel{0.0f, 0.0f, -1.0f};
    const ComputedFppCamera levelCam = ComputeFirstPersonCamera(
        {0.0f, 2.0f, 3.0f}, {0.0f, 2.0f, 0.0f}, 50.0f, 0.0f,
        true, headAnchor, 2u, nullHmd, hasNeutralLevel, neutralLevel, lastFwdLevel,
        true, true, true, true);
    ASSERT_TRUE(levelCam.applied);

    // Looking down (-35 deg pitch) advances eye forward (-Z) and slightly up to clear collar
    bool hasNeutralDown = false;
    Vec3 neutralDown{};
    Vec3 lastFwdDown{0.0f, 0.0f, -1.0f};
    const float downDrop = 3.0f * std::tan(35.0f * 0.01745329252f);
    const ComputedFppCamera downCam = ComputeFirstPersonCamera(
        {0.0f, 2.0f, 3.0f}, {0.0f, 2.0f - downDrop, 0.0f}, 50.0f, 0.0f,
        true, headAnchor, 2u, nullHmd, hasNeutralDown, neutralDown, lastFwdDown,
        true, true, true, true);
    ASSERT_TRUE(downCam.applied);
    const Vec3 downDir = Normalize(Sub(downCam.lookAtPos, downCam.eyePos));
    const float lookDownFactor = std::clamp(-downDir.y, 0.0f, 1.0f);
    EXPECT_GT(lookDownFactor, 0.35f);
    EXPECT_NEAR(levelCam.eyePos.z - downCam.eyePos.z, 0.065f * lookDownFactor, 1e-4f);
    EXPECT_NEAR(downCam.eyePos.y - levelCam.eyePos.y, 0.020f * lookDownFactor, 1e-4f);

    // Looking up (+30 deg pitch) adds zero look-down shift
    bool hasNeutralUp = false;
    Vec3 neutralUp{};
    Vec3 lastFwdUp{0.0f, 0.0f, -1.0f};
    const float upRise = 3.0f * std::tan(30.0f * 0.01745329252f);
    const ComputedFppCamera upCam = ComputeFirstPersonCamera(
        {0.0f, 2.0f, 3.0f}, {0.0f, 2.0f + upRise, 0.0f}, 50.0f, 0.0f,
        true, headAnchor, 2u, nullHmd, hasNeutralUp, neutralUp, lastFwdUp,
        true, true, true, true);
    ASSERT_TRUE(upCam.applied);
    EXPECT_NEAR(upCam.eyePos.z, levelCam.eyePos.z, 1e-4f);
    EXPECT_NEAR(upCam.eyePos.y, levelCam.eyePos.y, 1e-4f);
}

TEST(ReBridgeMathTest, CombatHunchFloorPreventsCollarDipWhileSustainedCrouchTracks) {
    StabilizedAnchorState state{};
    const Vec3 root{0.0f, 0.0f, 0.0f};
    const Vec3 uprightHead{0.0f, 1.62f, 0.0f};

    const Vec3 p0 = UpdateStabilizedEyeAnchor(uprightHead, true, root, 1.0f / 72.0f, state);
    EXPECT_NEAR(p0.y, 1.62f, 1e-4f);

    // Sudden -0.25m combat hunch dip (< 0.45s) stays clamped within 0.10m of upright height
    const Vec3 hunchedHead{0.0f, 1.37f, 0.0f};
    Vec3 pHunch{};
    for (int i = 0; i < 10; ++i) {
        pHunch = UpdateStabilizedEyeAnchor(hunchedHead, true, root, 1.0f / 72.0f, state);
    }
    EXPECT_GE(pHunch.y, 1.62f - 0.105f);

    // Sustained crouch (> 0.45s) lowers camera smoothly toward crouched eye level
    for (int i = 0; i < 120; ++i) {
        pHunch = UpdateStabilizedEyeAnchor(hunchedHead, true, root, 1.0f / 60.0f, state);
    }
    EXPECT_LT(pHunch.y, 1.48f);
}

TEST(ReBridgeMathTest, OpenXrMatchedFovDerivesFullVrFovFromEyeTangents) {
    constexpr float kDegToRad = 0.017453292519943295f;

    // 1. Symmetric +/-45 deg tangents (90 deg span - 4 deg = 86.0 deg vertical)
    const StereixFovTangents sym{-1.0f, 1.0f, -1.0f, 1.0f};
    EXPECT_NEAR(ComputeOpenXrMatchedFovDeg(&sym, &sym, true, 72.0f), 86.0f, 0.1f);

    // 2. Asymmetric wide-vertical tangents (-55 deg down, +44 deg up -> 99 - 4 = 95 deg clamped to 94.0 deg)
    const StereixFovTangents asymL{
        -std::tan(54.0f * kDegToRad),
        std::tan(40.0f * kDegToRad),
        -std::tan(55.0f * kDegToRad),
        std::tan(44.0f * kDegToRad)
    };
    const StereixFovTangents asymR{
        -std::tan(40.0f * kDegToRad),
        std::tan(54.0f * kDegToRad),
        -std::tan(55.0f * kDegToRad),
        std::tan(44.0f * kDegToRad)
    };
    EXPECT_NEAR(ComputeOpenXrMatchedFovDeg(&asymL, &asymR, true, 72.0f), 94.0f, 0.15f);

    // 3. Horizontal FOV conversion when verticalEnable == false
    const float horizFov = ComputeOpenXrMatchedFovDeg(&asymL, &asymR, false, 96.0f, 16.0f / 9.0f);
    EXPECT_GE(horizFov, 104.0f);
    EXPECT_LE(horizFov, 124.0f);

    // 4. Null / invalid tangents fall back to VR floor (>= 84 deg vertical)
    const StereixFovTangents invalid{};
    EXPECT_GE(ComputeOpenXrMatchedFovDeg(nullptr, nullptr, true, 72.0f), 84.0f);
    EXPECT_GE(ComputeOpenXrMatchedFovDeg(&invalid, &invalid, true, 72.0f), 84.0f);
}

TEST(ReBridgeMathTest, StabilizedEyeAnchorTracksFastLocomotionOneToOneWithoutLag) {
    StabilizedAnchorState state{};
    Vec3 root{0.0f, 0.0f, 0.0f};
    Vec3 head{0.0f, 1.62f, 0.0f};
    const Vec3 p0 = UpdateStabilizedEyeAnchor(head, true, root, 1.0f / 72.0f, state);
    EXPECT_NEAR(p0.z, 0.0f, 1e-4f);

    // Sprint forward along -Z at ~8.6 m/s (0.12m per 72 Hz frame): camera must track 1:1 with zero trailing lag
    Vec3 pRun{};
    for (int i = 1; i <= 25; ++i) {
        root.z -= 0.12f;
        head.z -= 0.12f;
        pRun = UpdateStabilizedEyeAnchor(head, true, root, 1.0f / 72.0f, state);
    }
    EXPECT_NEAR(pRun.x, head.x, 1e-3f);
    EXPECT_NEAR(pRun.z, head.z, 1e-3f);
}

TEST(ReBridgeMathTest, TightNeckPivotCapsUpwardFloatAndAutoRecentersOnStand) {
    bool hasNeutral = false;
    Vec3 neutral{};
    Vec3 lastFwd{0.0f, 0.0f, -1.0f};
    const Vec3 origEye{0.0f, 2.0f, 2.0f};
    const Vec3 origLookAt{0.0f, 2.0f, 0.0f};
    const Vec3 eyeMid{0.0f, 1.64f, 0.0f};

    // Initial seated HMD height = 0.73m
    const ComputedFppCamera f0 = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, eyeMid, 2u, IdentityHmdPose(0.0f, 0.73f, 0.0f),
        hasNeutral, neutral, lastFwd, true, true, false, true);
    ASSERT_TRUE(f0.applied);

    // Moderate upward head lift (+0.28m, below reset threshold) is capped strictly to <= +0.12m above eye bridge
    const ComputedFppCamera fUp = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, eyeMid, 2u, IdentityHmdPose(0.0f, 1.01f, 0.0f),
        hasNeutral, neutral, lastFwd, true, true, false, true);
    ASSERT_TRUE(fUp.applied);
    EXPECT_LE(fUp.eyePos.y - (eyeMid.y + PresetOffsetsForMode(2u, true).upMeters), 0.121f);

    // Large sit-to-stand delta (+0.50m > 0.36m threshold) auto-recenters neutralHmdPos cleanly
    const ComputedFppCamera fStand = ComputeFirstPersonCamera(
        origEye, origLookAt, 50.0f, 0.0f,
        true, eyeMid, 2u, IdentityHmdPose(0.0f, 1.23f, 0.0f),
        hasNeutral, neutral, lastFwd, true, true, false, true);
    ASSERT_TRUE(fStand.applied);
    EXPECT_NEAR(neutral.y, 1.23f, 1e-4f);
    EXPECT_NEAR(fStand.eyePos.y, eyeMid.y + PresetOffsetsForMode(2u, true).upMeters, 1e-4f);
}

TEST(ReBridgeMathTest, LocomotionHeadFollowTurnsWithBodyAndHoldsOnStop) {
    LocomotionHeadFollowState state{};
    const Vec3 origCamFwd{0.0f, 0.0f, -1.0f}; // Game 3rd-person cam stays staring north while walking East
    const Quat bodyEast = QuatFromAxisY(1.5707963f); // Body +Z rotated +90 deg -> +X (East)

    // Walking/running while body turns East must pull FPP heading toward +X
    float bias = 0.0f;
    for (int i = 0; i < 60; ++i) {
        bias = UpdateLocomotionHeadFollowBias(origCamFwd, true, bodyEast, 3.0f, false, 1.0f / 60.0f, state);
    }
    const Vec3 turnedFwd = Normalize(RotateFlatDirY(origCamFwd, bias));
    EXPECT_GT(turnedFwd.x, 0.90f);

    // Stopping movement must hold heading East (zero snap-back to stale origCamFwd)
    const float stopBias = UpdateLocomotionHeadFollowBias(origCamFwd, true, bodyEast, 0.0f, false, 1.0f / 60.0f, state);
    EXPECT_NEAR(stopBias, bias, 1e-5f);

    // Enemy lock-on smoothly decays bias back toward target cam direction
    float lockBias = stopBias;
    for (int i = 0; i < 90; ++i) {
        lockBias = UpdateLocomotionHeadFollowBias(origCamFwd, true, bodyEast, 0.0f, true, 1.0f / 60.0f, state);
    }
    EXPECT_LT(std::fabs(lockBias), 0.05f);
}

TEST(ReBridgeMathTest, CombatParryZoomAndCloseupStayInFirstPerson) {
    const CameraScenePolicy parryCloseup = EvaluateCameraScenePolicy(
        true, false, true, 1 /*cam_type_action*/, true, true, false, true, 0.63f, true, 25.0f, false, false);
    EXPECT_TRUE(parryCloseup.allowFirstPerson);
    EXPECT_EQ(parryCloseup.sceneHint, STEREIX_SCENE_HINT_GAMEPLAY);

    const CameraScenePolicy wallBackingCloseup = EvaluateCameraScenePolicy(
        true, false, true, 0 /*cam_type_game*/, true, true, false, true, 0.62f, true, 39.7f, false, false);
    EXPECT_TRUE(wallBackingCloseup.allowFirstPerson);
    EXPECT_EQ(wallBackingCloseup.sceneHint, STEREIX_SCENE_HINT_GAMEPLAY);
}

TEST(ReBridgeMathTest, ZeroBobRootAnchorLocksHorizonDuringCombatHeadSway) {
    StabilizedAnchorState state{};
    const Vec3 rootSteady{2.0f, 1.0f, -4.0f};
    const Vec3 initHead{2.0f, 2.60f, -4.02f};
    UpdateStabilizedEyeAnchor(initHead, true, rootSteady, 1.0f / 72.0f, state, 0.0f);

    // Violent +/- 0.14m horizontal & vertical head-bone attack bob must NOT rock the camera when headBobScale==0
    for (int i = 0; i < 16; ++i) {
        const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
        const Vec3 wildHead{rootSteady.x + 0.14f * sign, 2.60f - 0.12f, rootSteady.z - 0.02f + 0.10f * sign};
        const Vec3 out = UpdateStabilizedEyeAnchor(wildHead, true, rootSteady, 1.0f / 72.0f, state, 0.0f);
        EXPECT_NEAR(out.x, rootSteady.x, 1e-4f);
        EXPECT_NEAR(out.z, rootSteady.z - 0.02f, 1e-4f);
        EXPECT_NEAR(out.y, 2.60f, 1e-4f);
    }
}

TEST(ReBridgeMathTest, AsymmetricReverseZProjectionMapsFrustumCornersAndPlanes) {
    const StereixFovTangents questFov{-1.19f, 0.88f, -1.04f, 1.01f};
    const float nearP = 0.045f;
    const float farP = 1000.0f;
    Mat4 proj{};
    ASSERT_TRUE(BuildOpenXrAsymmetricProjectionD3DReverseZ(questFov, nearP, farP, proj));

    auto projectPoint = [&](float vx, float vy, float vz) {
        const float xClip = vx * proj.row[0].x + vz * proj.row[2].x;
        const float yClip = vy * proj.row[1].y + vz * proj.row[2].y;
        const float zClip = vz * proj.row[2].z + proj.row[3].z;
        const float wClip = vz * proj.row[2].w;
        return Vec3{xClip / wClip, yClip / wClip, zClip / wClip};
    };

    const Vec3 nearTopRight = projectPoint(questFov.tanRight * nearP, questFov.tanUp * nearP, -nearP);
    EXPECT_NEAR(nearTopRight.x,  1.0f, 1e-4f);
    EXPECT_NEAR(nearTopRight.y,  1.0f, 1e-4f);
    EXPECT_NEAR(nearTopRight.z,  1.0f, 1e-4f);

    const Vec3 farBotLeft = projectPoint(questFov.tanLeft * farP, questFov.tanDown * farP, -farP);
    EXPECT_NEAR(farBotLeft.x, -1.0f, 1e-4f);
    EXPECT_NEAR(farBotLeft.y, -1.0f, 1e-4f);
    EXPECT_NEAR(farBotLeft.z,  0.0f, 1e-4f);
}

} // namespace
