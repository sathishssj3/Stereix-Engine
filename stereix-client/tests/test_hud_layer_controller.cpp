#include <gtest/gtest.h>
#include <cmath>
#include "vr/hud_layer_controller.h"

namespace vrinject {
namespace {

StereixPose6DOF MakeHeadYaw(float yawDeg) {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    float half = yawDeg * kDegToRad * 0.5f;
    return StereixPose6DOF{0.0f, std::sin(half), 0.0f, std::cos(half), 0.0f, 1.6f, 0.0f, 3u};
}

TEST(HudLayerControllerTest, LazyFollowDeadzoneStaysLockedInsideConeAndCatchesUpOutside) {
    HudLayerController hud;
    HudLayerSettings settings{};
    settings.showVrHud = true;
    settings.yawDeadzoneDeg = 30.0f; // +/- 30 deg = 60 deg free-look cone

    auto out0 = hud.Update(MakeHeadYaw(0.0f), settings, false, false, 16.0f / 9.0f, 0.016f, true);
    EXPECT_TRUE(out0.renderVrHudLayer);
    EXPECT_FALSE(out0.isCatchingUp);
    const float initialYaw = hud.GetAnchoredYawRad();

    // Turning 20 deg stays inside 30 deg half-cone -> HUD does NOT move
    auto outInside = hud.Update(MakeHeadYaw(20.0f), settings, false, false, 16.0f / 9.0f, 0.016f, false);
    EXPECT_FALSE(outInside.isCatchingUp);
    EXPECT_NEAR(hud.GetAnchoredYawRad(), initialYaw, 1e-5f);

    // Turning 50 deg exceeds 30 deg half-cone -> HUD begins smooth catch-up
    auto outOutside = hud.Update(MakeHeadYaw(50.0f), settings, false, false, 16.0f / 9.0f, 0.1f, false);
    EXPECT_TRUE(outOutside.isCatchingUp);
    EXPECT_GT(std::abs(hud.GetAnchoredYawRad() - initialYaw), 0.05f);
}

TEST(HudLayerControllerTest, NeverHidesOriginalHudUnlessSelectiveSeparationVerified) {
    HudLayerController hud;
    HudLayerSettings settings{};
    settings.showVrHud = true;
    settings.hideOriginalHud = true;

    // Separation NOT verified -> MUST NOT request hiding original game HUD
    auto outUnverified = hud.Update(MakeHeadYaw(0.0f), settings, false, false, 16.0f / 9.0f, 0.016f);
    EXPECT_TRUE(outUnverified.renderVrHudLayer);
    EXPECT_FALSE(outUnverified.requestHideOriginalGameHud);

    // Separation verified -> honors hideOriginalHud == true
    auto outVerified = hud.Update(MakeHeadYaw(0.0f), settings, false, true, 16.0f / 9.0f, 0.016f);
    EXPECT_TRUE(outVerified.renderVrHudLayer);
    EXPECT_TRUE(outVerified.requestHideOriginalGameHud);

    // User explicitly sets hideOriginalHud == false -> shows original HUD even when verified
    settings.hideOriginalHud = false;
    auto outUserShow = hud.Update(MakeHeadYaw(0.0f), settings, false, true, 16.0f / 9.0f, 0.016f);
    EXPECT_FALSE(outUserShow.requestHideOriginalGameHud);
}

TEST(HudLayerControllerTest, TheaterModeSuppressesVrHudAndPreservesOriginalUi) {
    HudLayerController hud;
    HudLayerSettings settings{};
    settings.showVrHud = true;
    settings.hideOriginalHud = true;

    auto outTheater = hud.Update(MakeHeadYaw(0.0f), settings, true, true, 16.0f / 9.0f, 0.016f);
    EXPECT_FALSE(outTheater.renderVrHudLayer);
    EXPECT_FALSE(outTheater.requestHideOriginalGameHud);
}

} // namespace
} // namespace vrinject
