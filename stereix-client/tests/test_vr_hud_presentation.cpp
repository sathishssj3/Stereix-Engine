#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "core/config_manager.h"
#include "vr/vr_hud_presentation_manager.h"

namespace vrinject {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

VrHudFrameInput MakeBaseGameplayInput(float yawDeg = 0.0f, float pitchDeg = 0.0f) {
    VrHudFrameInput in{};
    in.uiSurfaceFound = true;
    in.freshUiSnapshot = true;
    in.originalHudClearedThisFrame = true;
    in.preUiSceneActive = true;
    in.theaterModeActive = false;
    in.opaqueCurtainLatched = false;
    in.translucentMenuLatched = false;
    in.gameCursorVisible = false;
    in.leftHandTracked = false;
    in.headYawRad = yawDeg * kDegToRad;
    in.headPitchRad = pitchDeg * kDegToRad;
    in.dtSeconds = 1.0f / 72.0f;
    in.zones.valid = true;
    return in;
}

TEST(VrHudPresentationTest, Scenario01_NormalExploration_NoCenterObstruction) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.lowerLeftOpaque = 1; // Subtle stamina/vital corner icon

    const auto out = mgr.Update(cfg, in);
    EXPECT_EQ(out.context, HudGameplayContext::Exploration);
    EXPECT_TRUE(out.renderAdaptedShaderHud);
    EXPECT_FALSE(out.suppressDuplicateOverlay);
    EXPECT_FALSE(out.originalHudPreserved);
    EXPECT_TRUE(out.centerSightlineClear);
    EXPECT_EQ(out.shader.hudPresentationMode, 1u);
    EXPECT_LT(out.shader.subtitleOpacity, 0.01f);
    EXPECT_LT(out.shader.objectiveOpacity, 0.01f);
    EXPECT_LT(out.shader.modalOpacity, 0.01f);
}

TEST(VrHudPresentationTest, Scenario02_CombatSingleEnemy_PeripheralOnlyAndUnsupportedVfx) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.interiorOpaque = 2; // World-projected enemy gauge or lock-on marker
    in.zones.lowerLeftOpaque = 2;
    in.zones.lowerRightOpaque = 1;

    const auto out = mgr.Update(cfg, in);
    EXPECT_EQ(out.context, HudGameplayContext::Combat);
    EXPECT_TRUE(out.renderAdaptedShaderHud);
    EXPECT_TRUE(out.centerSightlineClear);
    EXPECT_EQ(out.GetCategory(HudElementCategory::CombatHud).state, HudPresentationState::ADAPTED);
    EXPECT_EQ(out.GetCategory(HudElementCategory::SurvivalVitals).state, HudPresentationState::ADAPTED);
    EXPECT_EQ(out.GetCategory(HudElementCategory::SurvivalVitals).anchor, HudAnchorType::LowerPeripheral);
    EXPECT_EQ(out.GetCategory(HudElementCategory::WorldSpacePostProcess).state, HudPresentationState::UNSUPPORTED);
}

TEST(VrHudPresentationTest, Scenario03_CombatMultipleEnemies_CurrencySuppressedAndCenterClear) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.currencyHudEnabled = false; // Separate/suppress currency clutter during heavy combat

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.interiorOpaque = 3;
    in.zones.lowerLeftOpaque = 2;
    in.zones.lowerRightOpaque = 2;

    const auto out = mgr.Update(cfg, in);
    EXPECT_EQ(out.context, HudGameplayContext::Combat);
    EXPECT_TRUE(out.centerSightlineClear);
    EXPECT_EQ(out.GetCategory(HudElementCategory::CurrencyInventory).state, HudPresentationState::HIDDEN_WITH_VERIFICATION);
    EXPECT_FLOAT_EQ(out.GetCategory(HudElementCategory::CurrencyInventory).alpha, 0.0f);
    EXPECT_EQ(out.GetCategory(HudElementCategory::CombatHud).state, HudPresentationState::ADAPTED);
}

TEST(VrHudPresentationTest, Scenario04_DialogueSubtitles_CurvedBelowSightlineAndSmoothFade) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.fadeInSec = 0.15f;
    cfg.fadeOutSec = 0.30f;
    cfg.subtitlePersistenceSec = 0.25f;

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.subtitleOpaque = 2;
    in.zones.lowerLeftOpaque = 1;

    // 2 frames enter hysteresis + ramp up
    VrHudFrameOutput out{};
    for (int f = 0; f < 14; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_EQ(out.context, HudGameplayContext::Dialogue);
    EXPECT_GT(out.shader.subtitleOpacity, 0.85f);
    EXPECT_LT(out.shader.subtitleVerticalOffset, -0.10f); // Positioned below central sightline
    EXPECT_EQ(out.GetCategory(HudElementCategory::DialogueSubtitles).state, HudPresentationState::ADAPTED);
    EXPECT_EQ(out.GetCategory(HudElementCategory::DialogueSubtitles).anchor, HudAnchorType::BelowSightlineCurved);

    // Dialogue ends: persists briefly then fades smoothly toward zero
    in.zones.subtitleOpaque = 0;
    const auto afterEnd = mgr.Update(cfg, in);
    EXPECT_GT(afterEnd.shader.subtitleOpacity, 0.80f);
    in.dtSeconds = 0.20f;
    for (int f = 0; f < 5; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_FLOAT_EQ(out.shader.subtitleOpacity, 0.0f);
}

TEST(VrHudPresentationTest, Scenario05_ObjectiveTutorial_CompactPeripheralAndCompletionFade) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.fadeInSec = 0.10f;
    cfg.fadeOutSec = 0.25f;
    cfg.objectivePersistenceSec = 0.40f;

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.objectiveOpaque = 2;

    VrHudFrameOutput out{};
    for (int f = 0; f < 10; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_GT(out.shader.objectiveOpacity, 0.85f);
    EXPECT_GT(out.shader.objectiveHorizontalOffset, 0.0f); // Compact right-peripheral placement
    EXPECT_EQ(out.GetCategory(HudElementCategory::ObjectiveTutorial).state, HudPresentationState::ADAPTED);
    EXPECT_EQ(out.GetCategory(HudElementCategory::ObjectiveTutorial).anchor, HudAnchorType::RightPeripheral);

    // Objective completed / disappears -> must fade away rather than stay permanently visible
    in.zones.objectiveOpaque = 0;
    in.dtSeconds = 0.25f;
    for (int f = 0; f < 6; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_FLOAT_EQ(out.shader.objectiveOpacity, 0.0f);
}

TEST(VrHudPresentationTest, Scenario06_TutorialModal_TemporaryPanelDismissesCleanlyOnClose) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.fadeInSec = 0.12f;

    VrHudFrameInput in = MakeBaseGameplayInput(15.0f, 5.0f);
    in.zones.interiorOpaque = 12;
    in.zones.interiorSolid = 4;
    in.zones.outerBackdropOpaque = 1;
    in.gameCursorVisible = true;
    in.translucentMenuLatched = true;

    VrHudFrameOutput out{};
    for (int f = 0; f < 10; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_EQ(out.context, HudGameplayContext::TutorialModalPaused);
    EXPECT_EQ(out.shader.hudPresentationMode, 2u);
    EXPECT_GT(out.shader.modalOpacity, 0.85f);
    EXPECT_LT(out.shader.effectiveScale, 0.90f); // Never stretched fullscreen
    EXPECT_EQ(out.GetCategory(HudElementCategory::TutorialModal).state, HudPresentationState::ADAPTED);

    // Game closes tutorial modal -> after 3-frame exit debounce, modal is completely dismissed
    in.zones.interiorOpaque = 0;
    in.zones.interiorSolid = 0;
    in.zones.outerBackdropOpaque = 0;
    in.gameCursorVisible = false;
    in.translucentMenuLatched = false;
    for (int f = 0; f < 4; ++f) {
        out = mgr.Update(cfg, in);
    }
    EXPECT_NE(out.context, HudGameplayContext::TutorialModalPaused);
    EXPECT_NE(out.shader.hudPresentationMode, 2u);
    EXPECT_FLOAT_EQ(out.shader.modalOpacity, 0.0f);
}

TEST(VrHudPresentationTest, Scenario07_InventoryMenuAndOpaqueCurtain_SeparatedFromCombatHud) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};

    // Translucent menu overlay
    VrHudFrameInput menuIn = MakeBaseGameplayInput();
    menuIn.translucentMenuLatched = true;
    menuIn.zones.interiorOpaque = 14;
    menuIn.zones.interiorSolid = 13;
    const auto menuOut = mgr.Update(cfg, menuIn);
    EXPECT_EQ(menuOut.context, HudGameplayContext::MenuInventory);
    EXPECT_NE(menuOut.shader.hudPresentationMode, 2u);
    EXPECT_FALSE(menuOut.GetCategory(HudElementCategory::CombatHud).visible);

    // Opaque loading/menu curtain preserves original UI in theater/curtain mode
    VrHudFrameInput curtainIn = MakeBaseGameplayInput();
    curtainIn.opaqueCurtainLatched = true;
    curtainIn.theaterModeActive = true;
    curtainIn.zones.interiorOpaque = 16;
    curtainIn.zones.interiorSolid = 16;
    const auto curtainOut = mgr.Update(cfg, curtainIn);
    EXPECT_EQ(curtainOut.context, HudGameplayContext::TheaterCurtain);
    EXPECT_FALSE(curtainOut.renderAdaptedShaderHud);
    EXPECT_TRUE(curtainOut.originalHudPreserved);
}

TEST(VrHudPresentationTest, Scenario08_ExplorationToCombatTransition_SmoothNoPop) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.fadeInSec = 0.20f;

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.lowerLeftOpaque = 1;
    const auto explOut = mgr.Update(cfg, in);
    EXPECT_EQ(explOut.context, HudGameplayContext::Exploration);

    in.zones.interiorOpaque = 2;
    in.zones.lowerRightOpaque = 1;
    in.dtSeconds = 1.0f / 72.0f;
    const auto cbtFrame1 = mgr.Update(cfg, in);
    EXPECT_EQ(cbtFrame1.context, HudGameplayContext::Combat);
    // Alpha ramps smoothly from 0 upward instead of hard popping to max on frame 1
    EXPECT_GT(cbtFrame1.GetCategory(HudElementCategory::CombatHud).alpha, 0.01f);
    EXPECT_LT(cbtFrame1.GetCategory(HudElementCategory::CombatHud).alpha, 0.30f);
}

TEST(VrHudPresentationTest, Scenario09_UiLifecycleHysteresis_FiltersSingleFrameFlicker) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};

    VrHudFrameInput in = MakeBaseGameplayInput();
    // 1-frame subtitle/objective/modal spike
    in.zones.subtitleOpaque = 1;
    in.zones.objectiveOpaque = 1;
    in.zones.interiorOpaque = 10;
    in.zones.interiorSolid = 2;
    in.gameCursorVisible = true;
    const auto spikeOut = mgr.Update(cfg, in);
    EXPECT_FALSE(mgr.IsTutorialModalLatched());
    EXPECT_FLOAT_EQ(spikeOut.shader.subtitleOpacity, 0.0f);
    EXPECT_FLOAT_EQ(spikeOut.shader.objectiveOpacity, 0.0f);
    EXPECT_FLOAT_EQ(spikeOut.shader.modalOpacity, 0.0f);
}

TEST(VrHudPresentationTest, Scenario10_HeadTurnLazyFollowAndStereoConsistency_IdenticalEyeGeometry) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.hudYawDeadzoneDeg = 48.0f; // +/- 24 deg half-cone

    VrHudFrameInput in = MakeBaseGameplayInput(0.0f, 0.0f);
    in.zones.subtitleOpaque = 2;
    const auto out0 = mgr.Update(cfg, in);
    const float anchor0 = mgr.GetAnchoredYawRad();

    // Small head look (+12 deg inside +/- 24 deg half-cone) does not drag anchored panel
    in.headYawRad = 12.0f * kDegToRad;
    const auto outInside = mgr.Update(cfg, in);
    EXPECT_FALSE(mgr.IsCatchingUp());
    EXPECT_NEAR(mgr.GetAnchoredYawRad(), anchor0, 1e-5f);
    EXPECT_NEAR(outInside.shader.hudYawDelta, 12.0f * kDegToRad, 1e-4f);

    // Large head turn (+45 deg outside deadzone) smoothly catches up without sudden snapping
    in.headYawRad = 45.0f * kDegToRad;
    in.dtSeconds = 0.05f;
    const auto outOutside = mgr.Update(cfg, in);
    EXPECT_TRUE(mgr.IsCatchingUp());
    EXPECT_GT(mgr.GetAnchoredYawRad(), anchor0);
    EXPECT_LT(mgr.GetAnchoredYawRad(), 45.0f * kDegToRad);
    // Same shader struct drives Left & Right eyes with identical panel distance/scale/curvature
    EXPECT_TRUE(std::isfinite(outOutside.shader.effectiveDistance));
    EXPECT_TRUE(std::isfinite(outOutside.shader.effectiveScale));
    EXPECT_TRUE(std::isfinite(outOutside.shader.effectiveCurvature));
    EXPECT_FLOAT_EQ(outOutside.shader.subtitleDistance, cfg.subtitleDistance);
    EXPECT_FLOAT_EQ(out0.shader.subtitleScale, cfg.subtitleScale);
}

TEST(VrHudPresentationTest, AntiDuplicationGuard_BlocksOverlayWhenOriginalHudNotCleared) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.hideOriginalHud = true;

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.originalHudClearedThisFrame = false; // e.g. F7 Pre-UI split toggled off or first frame before clear executes
    in.zones.subtitleOpaque = 2;
    in.zones.lowerLeftOpaque = 2;

    const auto out = mgr.Update(cfg, in);
    EXPECT_TRUE(out.suppressDuplicateOverlay);
    EXPECT_FALSE(out.renderAdaptedShaderHud);
    EXPECT_FALSE(out.allowOxrQuadFallback);
    EXPECT_TRUE(out.originalHudPreserved);
    // Honest reporting: never claim ADAPTED when original HUD stayed visible on backbuffer
    EXPECT_NE(out.GetCategory(HudElementCategory::CombatHud).state, HudPresentationState::ADAPTED);
    EXPECT_EQ(out.GetCategory(HudElementCategory::SurvivalVitals).state, HudPresentationState::ORIGINAL);
}

TEST(VrHudPresentationTest, OriginalHudFallback_PreservesOriginalAndReportsOriginalState) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    cfg.fallbackToOriginalHud = true;

    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.lowerLeftOpaque = 2;
    in.zones.objectiveOpaque = 2;

    const auto out = mgr.Update(cfg, in);
    EXPECT_FALSE(out.requestMidFrameUiClear);
    EXPECT_FALSE(out.renderAdaptedShaderHud);
    EXPECT_FALSE(out.allowOxrQuadFallback);
    EXPECT_TRUE(out.originalHudPreserved);
    EXPECT_EQ(out.GetCategory(HudElementCategory::SurvivalVitals).state, HudPresentationState::ORIGINAL);
    EXPECT_EQ(out.GetCategory(HudElementCategory::SurvivalVitals).anchor, HudAnchorType::OriginalUntouched);
}

TEST(VrHudPresentationTest, WristTrackingTruthfulness_NeverFabricatesHandTracking) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};

    // Unverified hand tracking (e.g., mouse/keyboard or Null driver) -> lower-peripheral fallback
    VrHudFrameInput noHand = MakeBaseGameplayInput();
    noHand.leftHandTracked = false;
    noHand.zones.lowerLeftOpaque = 2;
    const auto outNoHand = mgr.Update(cfg, noHand);
    EXPECT_FALSE(outNoHand.wristTrackingVerified);
    EXPECT_FALSE(outNoHand.GetCategory(HudElementCategory::SurvivalVitals).wristAnchorAvailable);
    EXPECT_EQ(outNoHand.GetCategory(HudElementCategory::SurvivalVitals).anchor, HudAnchorType::LowerPeripheral);

    // Verified tracked controller/hand -> wrist anchor metadata allowed
    VrHudFrameInput trackedHand = MakeBaseGameplayInput();
    trackedHand.leftHandTracked = true;
    trackedHand.zones.lowerLeftOpaque = 2;
    const auto outTracked = mgr.Update(cfg, trackedHand);
    EXPECT_TRUE(outTracked.wristTrackingVerified);
    EXPECT_TRUE(outTracked.GetCategory(HudElementCategory::SurvivalVitals).wristAnchorAvailable);
    EXPECT_EQ(outTracked.GetCategory(HudElementCategory::SurvivalVitals).anchor, HudAnchorType::WristVerified);
}

TEST(VrHudPresentationTest, ConfigManager_RoundTripsAllVrHudFields) {
    const auto tempDir = std::filesystem::temp_directory_path() / "stereix_hud_cfg_test";
    std::filesystem::create_directories(tempDir);
    const auto cfgPath = tempDir / "vrinject.json";
    std::filesystem::remove(cfgPath);

    {
        std::ofstream f(cfgPath);
        f << "{}";
    }

    ConfigManager writer;
    ASSERT_TRUE(writer.Load(tempDir.string()));
    auto& wc = writer.GetConfigMutable();
    wc.fallbackToOriginalHud = true;
    wc.peripheralHudAdaptation = false;
    wc.hudVerticalOffset = -0.14f;
    wc.hudHorizontalOffset = 0.06f;
    wc.hudBrightnessCap = 0.82f;
    wc.hudFadeInSec = 0.25f;
    wc.hudFadeOutSec = 0.45f;
    wc.combatHudEnabled = false;
    wc.survivalHudEnabled = true;
    wc.currencyHudEnabled = false;
    wc.subtitlesEnabled = true;
    wc.subtitleDistance = 1.90f;
    wc.subtitleScale = 0.95f;
    wc.subtitleVerticalOffset = -0.26f;
    wc.subtitleCurvature = 0.32f;
    wc.subtitlePersistenceSec = 0.55f;
    wc.objectivesEnabled = false;
    wc.objectiveDistance = 2.05f;
    wc.objectiveScale = 0.80f;
    wc.objectiveHorizontalOffset = 0.18f;
    wc.objectiveVerticalOffset = -0.09f;
    wc.objectivePersistenceSec = 1.10f;
    wc.tutorialModalEnabled = true;
    wc.tutorialModalDistance = 2.15f;
    wc.tutorialModalScale = 0.72f;
    wc.tutorialModalVerticalOffset = -0.11f;
    wc.tutorialModalCurvature = 0.21f;
    ASSERT_TRUE(writer.Save());

    ConfigManager reader;
    ASSERT_TRUE(reader.Load(tempDir.string()));
    const auto& rc = reader.GetConfig();
    EXPECT_TRUE(rc.fallbackToOriginalHud);
    EXPECT_FALSE(rc.peripheralHudAdaptation);
    EXPECT_NEAR(rc.hudVerticalOffset, -0.14f, 1e-4f);
    EXPECT_NEAR(rc.hudHorizontalOffset, 0.06f, 1e-4f);
    EXPECT_NEAR(rc.hudBrightnessCap, 0.82f, 1e-4f);
    EXPECT_NEAR(rc.hudFadeInSec, 0.25f, 1e-4f);
    EXPECT_NEAR(rc.hudFadeOutSec, 0.45f, 1e-4f);
    EXPECT_FALSE(rc.combatHudEnabled);
    EXPECT_TRUE(rc.survivalHudEnabled);
    EXPECT_FALSE(rc.currencyHudEnabled);
    EXPECT_TRUE(rc.subtitlesEnabled);
    EXPECT_NEAR(rc.subtitleDistance, 1.90f, 1e-4f);
    EXPECT_NEAR(rc.subtitleScale, 0.95f, 1e-4f);
    EXPECT_NEAR(rc.subtitleVerticalOffset, -0.26f, 1e-4f);
    EXPECT_NEAR(rc.subtitleCurvature, 0.32f, 1e-4f);
    EXPECT_NEAR(rc.subtitlePersistenceSec, 0.55f, 1e-4f);
    EXPECT_FALSE(rc.objectivesEnabled);
    EXPECT_NEAR(rc.objectiveDistance, 2.05f, 1e-4f);
    EXPECT_NEAR(rc.objectiveScale, 0.80f, 1e-4f);
    EXPECT_NEAR(rc.objectiveHorizontalOffset, 0.18f, 1e-4f);
    EXPECT_NEAR(rc.objectiveVerticalOffset, -0.09f, 1e-4f);
    EXPECT_NEAR(rc.objectivePersistenceSec, 1.10f, 1e-4f);
    EXPECT_TRUE(rc.tutorialModalEnabled);
    EXPECT_NEAR(rc.tutorialModalDistance, 2.15f, 1e-4f);
    EXPECT_NEAR(rc.tutorialModalScale, 0.72f, 1e-4f);
    EXPECT_NEAR(rc.tutorialModalVerticalOffset, -0.11f, 1e-4f);
    EXPECT_NEAR(rc.tutorialModalCurvature, 0.21f, 1e-4f);

    std::filesystem::remove_all(tempDir);
}

TEST(VrHudPresentationTest, PerformanceBudget_UpdateCompletesWellUnderFrameBudget) {
    VrHudPresentationManager mgr;
    VrHudPresentationConfig cfg{};
    VrHudFrameInput in = MakeBaseGameplayInput();
    in.zones.subtitleOpaque = 2;
    in.zones.objectiveOpaque = 1;
    in.zones.lowerLeftOpaque = 2;
    in.zones.lowerRightOpaque = 1;

    constexpr int kIters = 10000;
    const auto t0 = std::chrono::steady_clock::now();
    float accAlpha = 0.0f;
    for (int i = 0; i < kIters; ++i) {
        in.headYawRad = static_cast<float>((i % 90) - 45) * kDegToRad;
        const auto out = mgr.Update(cfg, in);
        accAlpha += out.shader.subtitleOpacity;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double totalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double avgUs = (totalMs * 1000.0) / static_cast<double>(kIters);
    std::printf("[PERF] VrHudPresentationManager::Update x%d total=%.3fms avg=%.3fus (acc=%.1f)\n",
                kIters, totalMs, avgUs, accAlpha);
    EXPECT_GT(accAlpha, 0.0f);
    EXPECT_LT(avgUs, 50.0);
}

} // namespace
} // namespace vrinject
