#include <gtest/gtest.h>
#include <cmath>
#include <limits>
#include "vr/vr_pose_rig.h"

namespace vrinject {
namespace {

StereixPose6DOF MakeYawPose(float yawDeg, float x, float y, float z) {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    float half = yawDeg * kDegToRad * 0.5f;
    return StereixPose6DOF{0.0f, std::sin(half), 0.0f, std::cos(half), x, y, z, 3u};
}

TEST(VrPoseRigTest, CoherentPublishAndIpdComputation) {
    VrPoseRig rig;
    StereixPose6DOF leftEye = MakeYawPose(0.0f, -0.033f, 1.60f, 0.0f);
    StereixPose6DOF rightEye = MakeYawPose(0.0f, 0.033f, 1.60f, 0.0f);
    StereixFovTangents fov{-1.05f, 0.95f, -0.98f, 0.98f};
    VrHandPoseState lh{};
    lh.gripPose = MakeYawPose(0.0f, -0.25f, 1.20f, -0.40f);
    lh.aimPose = lh.gripPose;
    lh.isTracked = true;
    VrHandPoseState rh{};
    rh.gripPose = MakeYawPose(0.0f, 0.25f, 1.20f, -0.40f);
    rh.aimPose = rh.gripPose;
    rh.isTracked = true;

    ASSERT_TRUE(rig.PublishFrame(123456789LL, leftEye, fov, rightEye, fov, lh, rh, true));
    VrFramePosePacket pkt = rig.ReadLatest();

    EXPECT_TRUE(pkt.trackingValid);
    EXPECT_EQ(pkt.predictedDisplayTimeNs, 123456789LL);
    EXPECT_NEAR(pkt.measuredIpdMeters, 0.066f, 1e-4f);
    EXPECT_TRUE(pkt.seatedMode);
    EXPECT_TRUE(pkt.hands[0].isTracked);
    EXPECT_TRUE(pkt.hands[1].isTracked);
    EXPECT_NEAR(pkt.rawHeadPose.py, 1.60f, 1e-4f);
}

TEST(VrPoseRigTest, RecenterZeroesYawAndOriginGravityLeveled) {
    VrPoseRig rig;
    StereixPose6DOF leftEye = MakeYawPose(45.0f, 1.0f - 0.032f, 1.50f, 2.0f);
    StereixPose6DOF rightEye = MakeYawPose(45.0f, 1.0f + 0.032f, 1.50f, 2.0f);
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState empty{};

    rig.RequestRecenter();
    ASSERT_TRUE(rig.PublishFrame(1000LL, leftEye, fov, rightEye, fov, empty, empty, true));
    VrFramePosePacket pkt = rig.ReadLatest();

    EXPECT_NEAR(pkt.calibratedHeadPose.px, 0.0f, 1e-3f);
    EXPECT_NEAR(pkt.calibratedHeadPose.py, 0.0f, 1e-3f);
    EXPECT_NEAR(pkt.calibratedHeadPose.pz, 0.0f, 1e-3f);
    EXPECT_NEAR(VrPoseRig::ExtractYawRad(pkt.calibratedHeadPose), 0.0f, 1e-3f);
}

TEST(VrPoseRigTest, NanPoseRejectedWithoutCorruptingLastValidPacket) {
    VrPoseRig rig;
    StereixPose6DOF validL = MakeYawPose(0.0f, -0.032f, 1.70f, 0.0f);
    StereixPose6DOF validR = MakeYawPose(0.0f, 0.032f, 1.70f, 0.0f);
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState empty{};

    ASSERT_TRUE(rig.PublishFrame(500LL, validL, fov, validR, fov, empty, empty, false));

    StereixPose6DOF badPose = validL;
    badPose.px = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(rig.PublishFrame(600LL, badPose, fov, validR, fov, empty, empty, false));

    VrFramePosePacket pkt = rig.ReadLatest();
    EXPECT_EQ(pkt.predictedDisplayTimeNs, 500LL);
    EXPECT_TRUE(std::isfinite(pkt.rawHeadPose.px));
}

} // namespace
} // namespace vrinject
