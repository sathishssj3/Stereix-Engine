#include <gtest/gtest.h>
#include "vr/vr_session_orchestrator.h"
#include <array>
#include <cstring>
#include <memory>

namespace vrinject {
namespace {

std::array<float, 16> MakeOrthonormalRowMajorView(float zTranslation) {
    return {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, zTranslation, 1.0f
    };
}

void PublishTestVrPose(VrSessionOrchestrator& orch) {
    StereixPose6DOF leftEye{0.0f, 0.0f, 0.0f, 1.0f, -0.032f, 1.6f, 0.0f, 3u};
    StereixPose6DOF rightEye{0.0f, 0.0f, 0.0f, 1.0f, 0.032f, 1.6f, 0.0f, 3u};
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState emptyHand{};
    orch.GetPoseRig().PublishFrame(1000000, leftEye, fov, rightEye, fov, emptyHand, emptyHand, true);
}

TEST(VrSessionOrchestratorTest, LowVram72HzPriorityPrefersAerOverForcingNativeDualEye) {
    constexpr uint64_t k6GbBudget = 6ULL * 1024ULL * 1024ULL * 1024ULL;
    constexpr uint64_t k16GbBudget = 16ULL * 1024ULL * 1024ULL * 1024ULL;
    const uint32_t fullCaps = STEREIX_CAP_DUAL_EYE_NATIVE | STEREIX_CAP_AER_EYE_ALTERNATE;

    // Locked PO decision: RTX 3050 6 GB prioritizes 72 Hz stability (AER) over forcing Dual-Eye in Auto mode
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("Auto", fullCaps, true, true, false, k6GbBudget, true),
        STEREIX_STEREO_TIER_2_AER);

    // Explicit user override NativeDualEye still allows benchmarking Tier 1
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("NativeDualEye", fullCaps, true, true, false, k6GbBudget, true),
        STEREIX_STEREO_TIER_1_NATIVE_DUAL);

    // High-VRAM GPU (16 GB) selects Tier 1 Native Dual-Eye automatically when adapter supports it
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("Auto", fullCaps, true, true, false, k16GbBudget, true),
        STEREIX_STEREO_TIER_1_NATIVE_DUAL);
}

TEST(VrSessionOrchestratorTest, FiveStepFallbackHierarchyWithNoAdapter) {
    constexpr uint64_t k6GbBudget = 6ULL * 1024ULL * 1024ULL * 1024ULL;

    // No adapter + OSR ready + safe depth -> Tier 3 OSR
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("Auto", STEREIX_CAP_NONE, true, true, false, k6GbBudget, true),
        STEREIX_STEREO_TIER_3_OSR);

    // No adapter + OSR not ready + safe depth -> Tier 4 Depth Reproj
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("Auto", STEREIX_CAP_NONE, true, false, false, k6GbBudget, true),
        STEREIX_STEREO_TIER_4_DEPTH_REPROJ);

    // Unsafe depth -> Tier 5 Mono / Theater
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("Auto", STEREIX_CAP_NONE, false, true, false, k6GbBudget, true),
        STEREIX_STEREO_TIER_5_MONO_THEATER);

    // Theater active ALWAYS forces Tier 5 regardless of capabilities
    EXPECT_EQ(
        VrSessionOrchestrator::ResolveStereoTier("NativeDualEye", STEREIX_CAP_DUAL_EYE_NATIVE, true, true, true, k6GbBudget, false),
        STEREIX_STEREO_TIER_5_MONO_THEATER);
}

TEST(VrSessionOrchestratorTest, RejectsInvalidAbiAndRestoresOnUnregister) {
    VrSessionOrchestrator orch;
    IStereixEngineAdapter bad{};
    bad.structSize = sizeof(IStereixEngineAdapter);
    bad.abiVersion = 999u; // Mismatch
    EXPECT_FALSE(orch.RegisterAdapter(&bad));

    static int s_restoreCount = 0;
    s_restoreCount = 0;

    IStereixEngineAdapter good{};
    good.structSize = sizeof(IStereixEngineAdapter);
    good.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    good.ProbeCapabilities = [](void*, StereixAdapterDescriptor* outDesc) -> int {
        outDesc->supportedCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF;
        return 1;
    };
    good.OnFrameUpdate = [](void*, const StereixAdapterFrameInput*, StereixAdapterFrameOutput* out) -> int {
        out->activeCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF;
        out->cameraWriteApplied = 1;
        out->activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
        return 1;
    };
    good.RestoreOriginalState = [](void*) { ++s_restoreCount; };

    EXPECT_TRUE(orch.RegisterAdapter(&good));
    orch.UnregisterAdapter();
    EXPECT_EQ(s_restoreCount, 1);
}

TEST(VrSessionOrchestratorTest, F5AndF4StayHonestWithoutAttachedCameraBackend) {
    VrSessionOrchestrator orch;
    PublishTestVrPose(orch);

    orch.CycleFirstPersonCamera(); // F5 -> CloseOverShoulder requested
    orch.ToggleFppViewmodel();     // F4 -> toggle enabled (should remain BLOCKED!)
    EXPECT_EQ(orch.GetRequestedFirstPersonPreset(), FirstPersonPreset::CloseOverShoulder);
    EXPECT_TRUE(orch.IsFppViewmodelEnabled());

    SceneClassifierInputs sceneIn{};
    sceneIn.draw3DCount = 64u;
    sceneIn.depthClearCount = 1u;
    sceneIn.hasValidCameraLock = false;
    sceneIn.hasValidProjectionMatrix = false;
    sceneIn.stereoSessionActive = true;
    sceneIn.profileAllowSyntheticFppViewmodel = false;
    sceneIn.thirdPersonObstructionCleared = false;
    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    // Case 1: Nothing attached, nothing scanning -> NO_CAMERA_BACKEND
    orch.UpdateFrame(0ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::NO_CAMERA_BACKEND);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::OffThirdPerson);
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
    auto snap = orch.GetTelemetrySnapshot();
    EXPECT_FALSE(snap.inGame6DofActive);
    EXPECT_FALSE(snap.fppWriteAuthorized);
    EXPECT_NE(snap.activeCameraMode, STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP);

    // Case 2..4: PageScanner / Candidate discovery states still report honest effective=OFF
    sceneIn.pageScanActive = true;
    orch.UpdateFrame(1ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::SCANNING);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::OffThirdPerson);
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());

    sceneIn.trackerCandidateCount = 3u;
    orch.UpdateFrame(2ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::CANDIDATE_FOUND);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::OffThirdPerson);

    sceneIn.trackerValidating = true;
    orch.UpdateFrame(3ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::CANDIDATE_VALIDATING);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::OffThirdPerson);
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
}

TEST(VrSessionOrchestratorTest, F4NinePrerequisiteGateEnforcesEveryFailureCondition) {
    auto viewHeap = std::make_unique<std::array<float, 16>>(MakeOrthonormalRowMajorView(8.0f));

    VrSessionOrchestrator orch;
    PublishTestVrPose(orch);
    orch.UpdateLockedCameraMemory(reinterpret_cast<uint8_t*>(viewHeap->data()), nullptr, false, true, true);
    orch.CycleFirstPersonCamera(); // CloseOverShoulder
    orch.ToggleFppViewmodel();     // Request F4

    auto makeAllGoodInputs = []() {
        SceneClassifierInputs in{};
        in.draw3DCount = 64u;
        in.depthClearCount = 1u;
        in.hasValidCameraLock = true;
        in.hasValidProjectionMatrix = true;
        in.stereoSessionActive = true;
        in.cursorVisibleInGame = false;
        in.letterboxBarsDetected = false;
        in.adapterSceneHint = STEREIX_SCENE_HINT_UNKNOWN;
        in.profileAllowSyntheticFppViewmodel = true;
        in.thirdPersonObstructionCleared = true;
        return in;
    };

    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    // Positive path: all 9 gates pass cleanly
    auto goodIn = makeAllGoodInputs();
    orch.UpdateFrame(0ULL, goodIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::OVERRIDE_ACTIVE);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::CloseOverShoulder);
    EXPECT_TRUE(orch.ShouldRenderCustomFppViewmodel());
    EXPECT_TRUE(orch.GetFppViewmodelPrereqStatus().allPassed);

    // Every single one of the 9 failure gates MUST immediately block F4:
    {
        auto in = makeAllGoodInputs();
        in.profileAllowSyntheticFppViewmodel = false;
        orch.UpdateFrame(1ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
        EXPECT_EQ(orch.GetFppViewmodelPrereqStatus().denialReason, "profile_disallowed");
    }
    {
        auto in = makeAllGoodInputs();
        in.thirdPersonObstructionCleared = false;
        orch.UpdateFrame(2ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
        EXPECT_EQ(orch.GetFppViewmodelPrereqStatus().denialReason, "third_person_obstruction");
    }
    {
        auto in = makeAllGoodInputs();
        in.hasValidProjectionMatrix = false;
        orch.UpdateFrame(3ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
        EXPECT_EQ(orch.GetFppViewmodelPrereqStatus().denialReason, "invalid_camera_or_projection");
    }
    {
        auto in = makeAllGoodInputs();
        // depthAvailableAndSafe = false
        orch.UpdateFrame(4ULL, in, hudIn, "Auto", false, false, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
        EXPECT_EQ(orch.GetFppViewmodelPrereqStatus().denialReason, "stereo_or_depth_inactive");
    }
    {
        auto in = makeAllGoodInputs();
        in.draw3DCount = 4u; // Menu/death/loading low draw activity
        orch.UpdateFrame(5ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
    }
    {
        auto in = makeAllGoodInputs();
        in.cursorVisibleInGame = true;
        orch.UpdateFrame(6ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
    }
    {
        auto in = makeAllGoodInputs();
        in.letterboxBarsDetected = true;
        orch.UpdateFrame(7ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
    }
    {
        auto in = makeAllGoodInputs();
        in.adapterSceneHint = STEREIX_SCENE_HINT_LOADING;
        orch.UpdateFrame(8ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
    }

    // Re-running with good gameplay scene restores F4, then simulate 3 game overwrites -> OVERRIDE_FAILED blocks F4
    orch.UpdateFrame(9ULL, makeAllGoodInputs(), hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_TRUE(orch.ShouldRenderCustomFppViewmodel());

    const auto origView = MakeOrthonormalRowMajorView(8.0f);
    for (uint64_t f = 10ULL; f <= 12ULL; ++f) {
        *viewHeap = origView;
        orch.UpdateFrame(f, makeAllGoodInputs(), hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
    }
    EXPECT_EQ(orch.GetFppCameraState(), FppCameraState::OVERRIDE_FAILED);
    EXPECT_EQ(orch.GetEffectiveFirstPersonPreset(), FirstPersonPreset::OffThirdPerson);
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
}

TEST(VrSessionOrchestratorTest, ReadOnlyCameraDiscoveryBlocksAllWritesEvenWithAttachedBackendAndF5) {
    auto viewHeap = std::make_unique<std::array<float, 16>>(MakeOrthonormalRowMajorView(12.0f));
    const auto originalView = *viewHeap;

    VrSessionOrchestrator orch;
    PublishTestVrPose(orch);
    orch.UpdateLockedCameraMemory(reinterpret_cast<uint8_t*>(viewHeap->data()), nullptr, false, true, true);
    orch.CycleFirstPersonCamera(); // F5 -> CloseOverShoulder

    SceneClassifierInputs in{};
    in.draw3DCount = 64u;
    in.depthClearCount = 1u;
    in.hasValidCameraLock = true;
    in.hasValidProjectionMatrix = true;
    in.stereoSessionActive = true;
    in.profileAllowSyntheticFppViewmodel = false;
    in.thirdPersonObstructionCleared = false;
    in.readOnlyCameraDiscovery = true;

    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    orch.UpdateFrame(0ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);

    const auto snap = orch.GetTelemetrySnapshot();
    EXPECT_EQ(snap.requestedFppPreset, FirstPersonPreset::CloseOverShoulder);
    EXPECT_EQ(snap.effectiveFppPreset, FirstPersonPreset::OffThirdPerson);
    EXPECT_EQ(snap.fppCameraState, FppCameraState::CAMERA_ATTACHED);
    EXPECT_EQ(snap.fppCameraStateReason, "read_only_discovery_mode");
    EXPECT_FALSE(snap.fppWriteAuthorized);
    EXPECT_FALSE(snap.inGame6DofActive);
    EXPECT_FALSE(snap.fppViewmodelActive);
    EXPECT_EQ(*viewHeap, originalView);
}

TEST(VrSessionOrchestratorTest, Layer2AdapterIgnoresWin32CursorAndRespectsAuthoritativeSceneHints) {
    VrSessionOrchestrator orch;
    PublishTestVrPose(orch);

    struct AdapterCapture {
        uint32_t lastReqFirstPerson = 999u;
        uint32_t reportSceneHint = STEREIX_SCENE_HINT_GAMEPLAY;
    } cap;

    IStereixEngineAdapter adapter{};
    adapter.structSize = sizeof(IStereixEngineAdapter);
    adapter.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    adapter.userContext = &cap;
    adapter.ProbeCapabilities = [](void*, StereixAdapterDescriptor* outDesc) -> int {
        outDesc->supportedCapabilities =
            STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_FIRST_PERSON_ATTACH;
        return 1;
    };
    adapter.OnFrameUpdate = [](void* ctx, const StereixAdapterFrameInput* in, StereixAdapterFrameOutput* out) -> int {
        auto* c = static_cast<AdapterCapture*>(ctx);
        c->lastReqFirstPerson = in->requestFirstPerson;
        out->activeCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_FIRST_PERSON_ATTACH;
        out->sceneHint = c->reportSceneHint;
        out->cameraWriteApplied = (in->requestFirstPerson != 0u) ? 1u : 0u;
        out->activeCameraMode = (in->requestFirstPerson != 0u)
            ? STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP
            : STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        return 1;
    };
    adapter.RestoreOriginalState = [](void*) {};
    ASSERT_TRUE(orch.RegisterAdapter(&adapter));

    orch.CycleFirstPersonCamera(); // F5 -> CloseOverShoulder

    SceneClassifierInputs in{};
    in.draw3DCount = 64u;
    in.depthClearCount = 1u;
    in.hasValidCameraLock = true;
    in.hasValidProjectionMatrix = true;
    in.stereoSessionActive = true;
    in.autoTheaterEnabled = true;
    in.cursorVisibleInGame = true;
    in.letterboxBarsDetected = true;

    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    // 30 consecutive frames of Win32 cursor + heuristic letterbox bars must NEVER drop FPP or force 2D Theater
    // while Layer 2 adapter confirms active gameplay
    for (uint64_t f = 0; f < 30ULL; ++f) {
        orch.UpdateFrame(f, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                         sceneOut, cinemaOut, hudOut, tierOut);
        EXPECT_NE(cap.lastReqFirstPerson, 0u) << "Win32 cursor/letterbox prematurely dropped FPP on frame " << f;
        EXPECT_EQ(sceneOut.mode, SceneDisplayMode::GAMEPLAY_STEREO) << "Scene falsely dropped to Theater on frame " << f;
    }

    // Authoritative pause menu hint from Layer 2 adapter immediately drops FPP cleanly
    in.adapterSceneHint = STEREIX_SCENE_HINT_PAUSE_OR_SETTINGS;
    cap.reportSceneHint = STEREIX_SCENE_HINT_PAUSE_OR_SETTINGS;
    orch.UpdateFrame(30ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(cap.lastReqFirstPerson, 0u);

    // Restoring gameplay hint re-enables FPP, while explicit manual FORCE_THEATER override still blocks FPP
    in.adapterSceneHint = STEREIX_SCENE_HINT_UNKNOWN;
    cap.reportSceneHint = STEREIX_SCENE_HINT_GAMEPLAY;
    in.manualOverride = TheaterOverrideMode::FORCE_THEATER;
    orch.UpdateFrame(31ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(cap.lastReqFirstPerson, 0u);

    // Clearing manual override immediately restores FPP cleanly
    in.manualOverride = TheaterOverrideMode::AUTO;
    orch.UpdateFrame(32ULL, in, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.5f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_NE(cap.lastReqFirstPerson, 0u);
    orch.UnregisterAdapter();
}

TEST(VrSessionOrchestratorTest, F11PrefersForceVrFirstAndF5ClearsForceTheaterTrap) {
    VrSessionOrchestrator orch;
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::AUTO);

    // First F11 press enters FORCE_VR (keeps 3D VR + FPP active) instead of trapping user in ForceTheater
    orch.CycleTheaterOverride();
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::FORCE_VR);

    orch.CycleTheaterOverride();
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::FORCE_THEATER);

    // Pressing F5 to request a First-Person preset while stuck in FORCE_THEATER automatically returns to AUTO
    orch.CycleFirstPersonCamera();
    EXPECT_EQ(orch.GetRequestedFirstPersonPreset(), FirstPersonPreset::CloseOverShoulder);
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::AUTO);

    // Cycling F11 once more -> FORCE_VR -> FORCE_THEATER -> AUTO wraps cleanly
    orch.CycleTheaterOverride();
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::FORCE_VR);
    orch.CycleTheaterOverride();
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::FORCE_THEATER);
    orch.CycleTheaterOverride();
    EXPECT_EQ(orch.GetTheaterOverride(), TheaterOverrideMode::AUTO);
}

} // namespace
} // namespace vrinject
