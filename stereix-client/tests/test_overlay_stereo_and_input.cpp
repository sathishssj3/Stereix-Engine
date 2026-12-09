#include <gtest/gtest.h>
#include "core/overlay_manager.h"
#include <cmath>

namespace vrinject {
namespace {

TEST(OverlayStereoAndInputTest, SymmetricFovConvergesAtVirtualMenuDepth) {
    const float symFov[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    float leftShiftX = 0.0f, leftShiftY = 0.0f;
    float rightShiftX = 0.0f, rightShiftY = 0.0f;

    ASSERT_TRUE(OverlayManager::ComputeEyeConvergenceShiftPixels(
        0, symFov, 0.064f, 2000.0f, 2000.0f, 1.65f, leftShiftX, leftShiftY));
    ASSERT_TRUE(OverlayManager::ComputeEyeConvergenceShiftPixels(
        1, symFov, 0.064f, 2000.0f, 2000.0f, 1.65f, rightShiftX, rightShiftY));

    EXPECT_GT(leftShiftX, 0.0f);
    EXPECT_NEAR(rightShiftX, -leftShiftX, 1e-3f);
    EXPECT_NEAR(leftShiftY, 0.0f, 1e-3f);
    EXPECT_NEAR(rightShiftY, 0.0f, 1e-3f);

    const float expectedShift = (0.032f / 1.65f) / 2.0f * 2000.0f;
    EXPECT_NEAR(leftShiftX, expectedShift, 1e-2f);
}

TEST(OverlayStereoAndInputTest, CantedAsymmetricOpenXrFovProducesExactNasalAndVerticalShift) {
    // Typical outward-canted Quest 3 / Index OpenXR per-eye FOV tangents (~12-16 deg cant)
    const float leftCanted[4]  = { -1.376f, 0.900f, -1.050f, 0.950f };
    const float rightCanted[4] = { -0.900f, 1.376f, -1.050f, 0.950f };

    float lShiftX = 0.0f, lShiftY = 0.0f;
    float rShiftX = 0.0f, rShiftY = 0.0f;
    ASSERT_TRUE(OverlayManager::ComputeEyeConvergenceShiftPixels(
        0, leftCanted, 0.064f, 2048.0f, 2048.0f, 1.65f, lShiftX, lShiftY));
    ASSERT_TRUE(OverlayManager::ComputeEyeConvergenceShiftPixels(
        1, rightCanted, 0.064f, 2048.0f, 2048.0f, 1.65f, rShiftX, rShiftY));

    // Must be substantially larger than the old broken hardcoded ±2.2% offset (which left ~18% double vision)
    EXPECT_GT(lShiftX, 0.08f * 2048.0f);
    EXPECT_NEAR(rShiftX, -lShiftX, 1e-2f);
    // Asymmetric vertical FOV (|tanD| = 1.05 > tanU = 0.95) shifts horizon slightly upward (vCenter < 0.5 => shiftY < 0)
    EXPECT_LT(lShiftY, 0.0f);
    EXPECT_NEAR(lShiftY, rShiftY, 1e-3f);

    // Round-trip through singleton calibration state
    auto& overlay = OverlayManager::GetInstance();
    overlay.SetEyeStereoCalibration(leftCanted, rightCanted, 0.064f);
    float cachedLX = 0.0f, cachedLY = 0.0f;
    float cachedRX = 0.0f, cachedRY = 0.0f;
    overlay.GetEyeConvergenceOffsetPixels(0, 2048.0f, 2048.0f, cachedLX, cachedLY);
    overlay.GetEyeConvergenceOffsetPixels(1, 2048.0f, 2048.0f, cachedRX, cachedRY);
    EXPECT_NEAR(cachedLX, lShiftX, 1e-3f);
    EXPECT_NEAR(cachedLY, lShiftY, 1e-3f);
    EXPECT_NEAR(cachedRX, rShiftX, 1e-3f);
    EXPECT_NEAR(cachedRY, rShiftY, 1e-3f);
}

TEST(OverlayStereoAndInputTest, InvalidFovFallsBackSafely) {
    const float degenerate[4] = { 1.0f, 1.0f, -1.0f, 1.0f };
    float sx = 0.0f, sy = 0.0f;
    EXPECT_FALSE(OverlayManager::ComputeEyeConvergenceShiftPixels(
        0, degenerate, 0.064f, 1920.0f, 1080.0f, 1.65f, sx, sy));
    EXPECT_NEAR(sx, 0.022f * 1920.0f, 1e-3f);
    EXPECT_NEAR(sy, 0.0f, 1e-3f);
}

TEST(OverlayStereoAndInputTest, SonyDualSenseHidMapsCrossCircleL3R3AndStickCorrectly) {
    XINPUT_GAMEPAD pad{};
    bool chord = false;

    // Cross (bit 1 = 0x0002), R1 (0x0020), POV Down (18000), Stick pushed full Up-Right (65535, 0)
    const uint32_t buttons = 0x0002u | 0x0020u;
    ASSERT_TRUE(OverlayManager::ConvertJoyInfoToXInputGamepad(
        0x054Cu, buttons, 18000u, 65535u, 0u, 0u, 65535u, 0u, 65535u, pad, chord));

    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_A) != 0);
    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_B) == 0);
    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0);
    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0);
    EXPECT_GT(pad.sThumbLX, 30000);
    EXPECT_GT(pad.sThumbLY, 30000); // Y=0 in WinMM is Up (+32767)
    EXPECT_FALSE(chord);

    // Sony Circle (0x0004) + L3 (0x0400) + R3 (0x0800) + centered POV (65535)
    ASSERT_TRUE(OverlayManager::ConvertJoyInfoToXInputGamepad(
        0x054Cu, 0x0004u | 0x0400u | 0x0800u, 65535u, 32768u, 32768u, 0u, 65535u, 0u, 65535u, pad, chord));
    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_B) != 0);
    EXPECT_TRUE((pad.wButtons & (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB)) ==
                (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB));
    EXPECT_TRUE(chord);
}

TEST(OverlayStereoAndInputTest, GenericDirectInputGamepadMapsStandardButtonsAndChord) {
    XINPUT_GAMEPAD pad{};
    bool chord = false;
    // Generic HID: bit 0 = A, bit 6+7 = Back+Start (0xC0)
    ASSERT_TRUE(OverlayManager::ConvertJoyInfoToXInputGamepad(
        0x046Du, 0x0001u | 0x00C0u, 27000u, 0u, 65535u, 0u, 65535u, 0u, 65535u, pad, chord));

    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_A) != 0);
    EXPECT_TRUE((pad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) != 0);
    EXPECT_LT(pad.sThumbLX, -30000);
    EXPECT_LT(pad.sThumbLY, -30000);
    EXPECT_TRUE(chord);
}

} // namespace
} // namespace vrinject
