#include <gtest/gtest.h>
#include <cmath>
#include "vr/scene_mode_classifier.h"

namespace vrinject {
namespace {

TEST(SceneModeClassifierTest, AngularVelocityAloneNeverTriggersTheater) {
    SceneModeClassifier clf;
    SceneClassifierInputs in{};
    in.dtSeconds = 0.05f;
    in.depthClearCount = 2;
    in.draw3DCount = 200;
    in.hasValidCameraLock = true;
    in.cursorVisibleInGame = false;
    in.letterboxBarsDetected = false;
    in.cameraAngularVelDegPerSec = 500.0f; // Extreme sword spin / combat turn
    in.autoTheaterEnabled = true;

    for (int i = 0; i < 40; ++i) {
        auto out = clf.Update(in);
        EXPECT_EQ(out.mode, SceneDisplayMode::GAMEPLAY_STEREO);
    }
}

TEST(SceneModeClassifierTest, MultiSignalMenuEntersAndExitsWithHysteresis) {
    SceneModeClassifier clf;
    SceneClassifierInputs menuIn{};
    menuIn.dtSeconds = 0.05f;
    menuIn.depthClearCount = 0;
    menuIn.draw3DCount = 0;
    menuIn.hasValidCameraLock = false;
    menuIn.cursorVisibleInGame = true;
    menuIn.autoTheaterEnabled = true;

    // 2 frames = 0.10s (< 0.15s entry hysteresis) -> still gameplay
    clf.Update(menuIn);
    auto mid = clf.Update(menuIn);
    EXPECT_EQ(mid.mode, SceneDisplayMode::GAMEPLAY_STEREO);

    // 2 more frames = 0.20s (>= 0.15s) -> switches cleanly to THEATER_2D
    clf.Update(menuIn);
    auto entered = clf.Update(menuIn);
    EXPECT_EQ(entered.mode, SceneDisplayMode::THEATER_2D);

    // Return to gameplay: needs >= 0.30s exit hysteresis
    SceneClassifierInputs gameIn{};
    gameIn.dtSeconds = 0.05f;
    gameIn.depthClearCount = 2;
    gameIn.draw3DCount = 150;
    gameIn.hasValidCameraLock = true;
    gameIn.cursorVisibleInGame = false;
    gameIn.autoTheaterEnabled = true;

    for (int i = 0; i < 4; ++i) {
        auto stillTheater = clf.Update(gameIn);
        EXPECT_EQ(stillTheater.mode, SceneDisplayMode::THEATER_2D);
    }
    for (int i = 0; i < 4; ++i) {
        clf.Update(gameIn);
    }
    EXPECT_EQ(clf.GetCurrentMode(), SceneDisplayMode::GAMEPLAY_STEREO);
}

TEST(SceneModeClassifierTest, AuthoritativeAdapterHintAndManualOverrideRespected) {
    SceneModeClassifier clf;
    SceneClassifierInputs in{};
    in.dtSeconds = 0.10f;
    in.depthClearCount = 3;
    in.draw3DCount = 300;
    in.hasValidCameraLock = true;
    in.adapterSceneHint = STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE;
    in.autoTheaterEnabled = true;

    clf.Update(in);
    auto out = clf.Update(in);
    EXPECT_EQ(out.mode, SceneDisplayMode::THEATER_2D);

    // Manual override FORCE_VR immediately forces gameplay stereo
    in.manualOverride = TheaterOverrideMode::FORCE_VR;
    auto forced = clf.Update(in);
    EXPECT_EQ(forced.mode, SceneDisplayMode::GAMEPLAY_STEREO);
}

TEST(SceneModeClassifierTest, CinemaAnchorHoldsForTwoSecondsAcrossCuts) {
    SceneModeClassifier clf;
    StereixPose6DOF headA{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.6f, 0.0f, 3u};
    auto anchor1 = clf.UpdateCinemaAnchor(headA, true, 2.5f, 0.05f, false);
    ASSERT_TRUE(anchor1.valid);

    // Brief 0.5s gap (within 2.0s hold) while head turns 90 deg -> anchor must NOT snap/jump
    StereixPose6DOF headB{0.0f, 0.70710678f, 0.0f, 0.70710678f, 0.0f, 1.6f, 0.0f, 3u};
    clf.UpdateCinemaAnchor(headB, false, 2.5f, 0.5f, false);
    auto anchor2 = clf.UpdateCinemaAnchor(headB, true, 2.5f, 0.05f, false);
    EXPECT_NEAR(anchor1.pose.pz, anchor2.pose.pz, 1e-4f);
    EXPECT_NEAR(anchor1.pose.px, anchor2.pose.px, 1e-4f);
}

} // namespace
} // namespace vrinject
