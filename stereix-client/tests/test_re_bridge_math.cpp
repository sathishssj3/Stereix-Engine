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

TEST(ReBridgeMathTest, AccessoryFilterHidesHeadHairCapeButPreservesArmsAndKatana) {
    EXPECT_TRUE(ShouldHideAccessoryName("ch0000_Head"));
    EXPECT_TRUE(ShouldHideAccessoryName("pl_Hair_Long"));
    EXPECT_TRUE(ShouldHideAccessoryName("Musashi_MantleCape"));
    EXPECT_TRUE(ShouldHideAccessoryName("Eyeball_L"));

    EXPECT_FALSE(ShouldHideAccessoryName("ch0000_Body"));
    EXPECT_FALSE(ShouldHideAccessoryName("L_Arm_Gauntlet"));
    EXPECT_FALSE(ShouldHideAccessoryName("OniGauntletMesh"));
    EXPECT_FALSE(ShouldHideAccessoryName("wp_Katana_01"));
    EXPECT_FALSE(ShouldHideAccessoryName("R_Hand_Glove"));
}

} // namespace
