#include <gtest/gtest.h>
#include "vr/vr_session_orchestrator.h"

namespace vrinject {
namespace {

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

} // namespace
} // namespace vrinject
