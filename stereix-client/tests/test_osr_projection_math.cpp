#include <gtest/gtest.h>
#include <cmath>
#include "rendering/dx12/dx12_osr_reconstructor.h"
#include "openxr/openxr_swapchain_manager.h"

namespace vrinject {
namespace {

TEST(OsrProjectionMathTest, ReversedZAndStandardZRoundTripAccurate) {
    const float nearP = 0.1f;
    const float farP = 1000.0f;
    const float testDepths[] = { 0.25f, 1.0f, 3.5f, 15.0f, 120.0f, 500.0f };

    for (float z : testDepths) {
        float encRev = OsrProjectionMath::EncodeDepthFromMeters(z, true, nearP, farP);
        float decRev = OsrProjectionMath::LinearizeDepthMeters(encRev, true, nearP, farP);
        EXPECT_NEAR(decRev, z, z * 1e-3f);

        float encStd = OsrProjectionMath::EncodeDepthFromMeters(z, false, nearP, farP);
        float decStd = OsrProjectionMath::LinearizeDepthMeters(encStd, false, nearP, farP);
        EXPECT_NEAR(decStd, z, z * 1e-3f);
    }
}

TEST(OsrProjectionMathTest, AsymmetricQuest3FovTangentRoundTrip) {
    // Typical asymmetric Quest 3 left-eye canted FOV tangents
    const float questLeftFov[4] = { -1.19f, 0.88f, -1.04f, 1.01f };
    const float uvs[][2] = { {0.0f, 0.0f}, {0.5f, 0.5f}, {0.25f, 0.75f}, {1.0f, 1.0f} };

    for (const auto& uv : uvs) {
        float rx = 0.0f, ry = 0.0f;
        float outU = 0.0f, outV = 0.0f;
        OsrProjectionMath::EyeUvToTanRay(uv[0], uv[1], questLeftFov, rx, ry);
        OsrProjectionMath::TanRayToEyeUv(rx, ry, questLeftFov, outU, outV);
        EXPECT_NEAR(outU, uv[0], 1e-5f);
        EXPECT_NEAR(outV, uv[1], 1e-5f);
    }
}

TEST(OsrProjectionMathTest, SquarePixelEyeDimsAlignedAndClamped) {
    uint32_t w = 0, h = 0;
    OsrProjectionMath::ComputeSquarePixelEyeDims(2064, 2208, 0.85f, w, h);
    EXPECT_EQ(w % 8u, 0u);
    EXPECT_EQ(h % 8u, 0u);
    EXPECT_GE(w, 640u);
    EXPECT_LE(w, 4096u);
    // Aspect ratio preserved (no 16:9 letterbox distortion)
    float origAspect = 2064.0f / 2208.0f;
    float outAspect = static_cast<float>(w) / static_cast<float>(h);
    EXPECT_NEAR(outAspect, origAspect, 0.02f);
}

TEST(OsrProjectionMathTest, FullFovGameplayFramingAndCurvedMenuTransitionPreserveAspect) {
    // SteamVR Null Driver symmetric 90x90 deg FOV: tanL=-1, tanR=+1, tanD=-1, tanU=+1
    const float nullEyeFov[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    const float aspect16x9 = 16.0f / 9.0f;
    const float baseTanX = 1.0f;
    const float baseTanY = 1.0f / aspect16x9; // 0.5625

    // In Full-FOV 3D Gameplay (theaterWeight == 0), vertical tan fills 100% of eye lens height (1.0)
    // while keeping exact 1:1 unstretched square-pixel aspect (zero top/bottom black bars)
    float effTanX = 0.0f, effTanY = 0.0f;
    OsrProjectionMath::ComputeEffectiveImmersiveTan(nullEyeFov, baseTanX, baseTanY, aspect16x9, 0.0f, effTanX, effTanY);
    EXPECT_NEAR(effTanY, 1.0f, 1e-4f);
    EXPECT_NEAR(effTanX / effTanY, aspect16x9, 1e-4f);

    // At eye top/bottom (ry = +-1.0), game UV maps cleanly to [0, 1] with zero vertical bars
    const float topUvY = 0.5f - 0.5f * (1.0f / effTanY);
    const float botUvY = 0.5f - 0.5f * (-1.0f / effTanY);
    EXPECT_NEAR(topUvY, 0.0f, 1e-4f);
    EXPECT_NEAR(botUvY, 1.0f, 1e-4f);

    // In Curved Menu / Theater mode (theaterWeight == 1), blends smoothly to floating cinema screen
    float thTanX = 0.0f, thTanY = 0.0f;
    OsrProjectionMath::ComputeEffectiveImmersiveTan(nullEyeFov, baseTanX, baseTanY, aspect16x9, 1.0f, thTanX, thTanY);
    EXPECT_NEAR(thTanX, baseTanX * 0.72f, 1e-4f);
    EXPECT_NEAR(thTanY, baseTanY * 0.72f, 1e-4f);
}

TEST(OsrProjectionMathTest, ShaderConstantsAlignmentAndOrthoscopicMenuConvergence) {
    // Verify 256-byte CBV alignment preserved after adding transparent UI overlay + stereo menu fields
    EXPECT_EQ(sizeof(DX12OsrShaderConstants), 256u);

    // Mirror SampleFloatingMenuScreen orthoscopic math at dist=2.0m, screenW=2.8m, halfIpd=0.032m:
    // Left eye (eyeSign=-1) sees screen center (hitX=0) at rx = +halfIpd/dist (+0.016, shifted nasally right);
    // Right eye (eyeSign=+1) sees screen center (hitX=0) at rx = -halfIpd/dist (-0.016, shifted nasally left).
    const float dist = 2.0f;
    const float screenW = 2.8f;
    const float screenH = screenW / (16.0f / 9.0f);
    const float halfIpd = 0.032f;
    const float leftCenterRayX = +halfIpd / dist;
    const float rightCenterRayX = -halfIpd / dist;
    EXPECT_NEAR(0.5f + (-halfIpd + leftCenterRayX * dist) / screenW, 0.5f, 1e-6f);
    EXPECT_NEAR(0.5f + (+halfIpd + rightCenterRayX * dist) / screenW, 0.5f, 1e-6f);

    // Full 16:9 menu fits well inside symmetric +/-45 deg (tan +/-1.0) FOV with comfortable margins (zero cropping)
    const float edgeTanX = (screenW * 0.5f) / dist; // 0.70
    const float edgeTanY = (screenH * 0.5f) / dist; // 0.39375
    EXPECT_LT(edgeTanX, 0.80f);
    EXPECT_LT(edgeTanY, 0.50f);
    EXPECT_NEAR(edgeTanX / edgeTanY, 16.0f / 9.0f, 1e-4f);
}

TEST(OsrProjectionMathTest, Quest2AsymmetricVerticalFovZeroBottomBlackBar) {
    // Real Meta Quest 2 OpenXR left-eye FOV tangents: tanDown (-1.1918) > tanUp (+1.1106)
    const float quest2LeftFov[4] = { -1.1918f, 1.0355f, -1.1918f, 1.1106f };
    const float aspect16x9 = 16.0f / 9.0f;
    const float baseTanX = 1.0f;
    const float baseTanY = 1.0f / aspect16x9;

    float effTanX = 0.0f, effTanY = 0.0f;
    OsrProjectionMath::ComputeEffectiveImmersiveTan(quest2LeftFov, baseTanX, baseTanY, aspect16x9, 0.0f, effTanX, effTanY);
    EXPECT_NEAR(effTanY, 1.1918f, 1e-4f);
    EXPECT_NEAR(effTanX / effTanY, aspect16x9, 1e-4f);

    // Both top (+1.1106) and bottom (-1.1918) rays map cleanly inside [0, 1] -> zero bottom black bar!
    const float topUvY = 0.5f - 0.5f * (quest2LeftFov[3] / effTanY);
    const float horizonUvY = 0.5f - 0.5f * (0.0f / effTanY);
    const float botUvY = 0.5f - 0.5f * (quest2LeftFov[2] / effTanY);
    EXPECT_GE(topUvY, 0.0f);
    EXPECT_LE(topUvY, 0.05f);
    EXPECT_NEAR(horizonUvY, 0.5f, 1e-5f);
    EXPECT_NEAR(botUvY, 1.0f, 1e-4f);
}

TEST(OsrProjectionMathTest, UniversalAdaptiveSwapchainPlanScalesByVramTierWithoutStretching) {
    using openxr::GpuVramTier;
    using openxr::OpenXRSwapchainManager;

    constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
    EXPECT_EQ(OpenXRSwapchainManager::ClassifyGpuVramBudget(0ULL), GpuVramTier::Unknown);
    EXPECT_EQ(OpenXRSwapchainManager::ClassifyGpuVramBudget(3ULL * kGiB), GpuVramTier::Tight);
    EXPECT_EQ(OpenXRSwapchainManager::ClassifyGpuVramBudget(8ULL * kGiB), GpuVramTier::Mid);
    EXPECT_EQ(OpenXRSwapchainManager::ClassifyGpuVramBudget(16ULL * kGiB), GpuVramTier::High);

    // 1. Tight VRAM budget (e.g. 4-6 GB card under Quest Link): 8-bit sRGB + aspect-preserved auto scale
    const auto tightPlan = OpenXRSwapchainManager::ComputeAdaptiveEyeSwapchainPlan(
        1824u, 1872u, 1.0f, 3ULL * kGiB + 200ULL * 1024ULL * 1024ULL, true, false);
    EXPECT_EQ(tightPlan.tier, GpuVramTier::Tight);
    EXPECT_FALSE(tightPlan.preferFp16);
    EXPECT_EQ(tightPlan.width % 8u, 0u);
    EXPECT_EQ(tightPlan.height % 8u, 0u);
    EXPECT_LT(tightPlan.width, 1824u);
    EXPECT_NEAR(static_cast<float>(tightPlan.width) / static_cast<float>(tightPlan.height), 1824.0f / 1872.0f, 0.02f);

    // 2. Mid VRAM tier (8 GB): 1.0x native + FP16 only if game source is HDR
    const auto midSdr = OpenXRSwapchainManager::ComputeAdaptiveEyeSwapchainPlan(1824u, 1872u, 1.0f, 8ULL * kGiB, true, false);
    const auto midHdr = OpenXRSwapchainManager::ComputeAdaptiveEyeSwapchainPlan(1824u, 1872u, 1.0f, 8ULL * kGiB, true, true);
    EXPECT_EQ(midSdr.tier, GpuVramTier::Mid);
    EXPECT_FALSE(midSdr.preferFp16);
    EXPECT_TRUE(midHdr.preferFp16);
    EXPECT_EQ(midSdr.width, 1824u);

    // 3. High VRAM tier (12-24 GB+): full FP16 precision + 1.0x native resolution
    const auto highPlan = OpenXRSwapchainManager::ComputeAdaptiveEyeSwapchainPlan(2064u, 2208u, 1.0f, 16ULL * kGiB, true, false);
    EXPECT_EQ(highPlan.tier, GpuVramTier::High);
    EXPECT_TRUE(highPlan.preferFp16);
    EXPECT_EQ(highPlan.width, 2064u);
    EXPECT_EQ(highPlan.height, 2208u);
}

} // namespace
} // namespace vrinject
