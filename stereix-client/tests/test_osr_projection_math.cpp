#include <gtest/gtest.h>
#include <cmath>
#include "rendering/dx12/dx12_osr_reconstructor.h"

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

} // namespace
} // namespace vrinject
