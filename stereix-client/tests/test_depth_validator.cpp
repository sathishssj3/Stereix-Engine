#include <gtest/gtest.h>
#include "heuristics/depth_validator.h"

using namespace vrinject;

TEST(DepthValidator, RejectsFalsePositives) {
    DepthCandidate shadowCascade;
    shadowCascade.identity.width = 1024;
    shadowCascade.identity.height = 1024;
    shadowCascade.identity.arraySize = 4;
    DepthValidator::Validate(shadowCascade, 1920, 1080);
    EXPECT_FALSE(shadowCascade.valid);

    DepthCandidate cubemap;
    cubemap.identity.width = 512;
    cubemap.identity.height = 512;
    cubemap.identity.arraySize = 6;
    DepthValidator::Validate(cubemap, 1920, 1080);
    EXPECT_FALSE(cubemap.valid);

    DepthCandidate mainDepth;
    mainDepth.identity.width = 1920;
    mainDepth.identity.height = 1080;
    mainDepth.identity.arraySize = 1;
    mainDepth.clearCount = 1;
    mainDepth.bindCount = 10;
    DepthValidator::Validate(mainDepth, 1920, 1080);
    EXPECT_TRUE(mainDepth.valid);
    EXPECT_EQ(mainDepth.resolutionScore, 1.0f);
}

TEST(DepthValidator, AcceptsUpscaledUltraPerformanceAndRejectsSquareShadowMaps) {
    // DLSS / FSR / XeSS Ultra Performance (33.3% = 640x360 on 1920x1080)
    DepthCandidate dlssUltraPerf;
    dlssUltraPerf.identity.width = 640;
    dlssUltraPerf.identity.height = 360;
    dlssUltraPerf.identity.arraySize = 1;
    dlssUltraPerf.clearCount = 1;
    dlssUltraPerf.bindCount = 12;
    DepthValidator::Validate(dlssUltraPerf, 1920, 1080);
    EXPECT_TRUE(dlssUltraPerf.valid);
    EXPECT_GT(dlssUltraPerf.resolutionScore, 0.70f);
    EXPECT_LT(dlssUltraPerf.resolutionScore, 0.85f);

    // Extreme dynamic resolution (22.3% = 428x240 on 1920x1080, exact 16:9)
    DepthCandidate extremeDrs;
    extremeDrs.identity.width = 428;
    extremeDrs.identity.height = 240;
    extremeDrs.identity.arraySize = 1;
    extremeDrs.clearCount = 0;
    extremeDrs.bindCount = 12;
    DepthValidator::Validate(extremeDrs, 1920, 1080);
    EXPECT_TRUE(extremeDrs.valid);
    EXPECT_LT(extremeDrs.resolutionScore, dlssUltraPerf.resolutionScore);

    // Square single-slice shadow map (768x768 on 16:9 swapchain) must be rejected
    DepthCandidate squareShadow;
    squareShadow.identity.width = 768;
    squareShadow.identity.height = 768;
    squareShadow.identity.arraySize = 1;
    squareShadow.clearCount = 1;
    squareShadow.bindCount = 20;
    DepthValidator::Validate(squareShadow, 1920, 1080);
    EXPECT_FALSE(squareShadow.valid);

    // Tiny thumbnail (128x64) must remain rejected
    DepthCandidate tiny;
    tiny.identity.width = 128;
    tiny.identity.height = 64;
    tiny.identity.arraySize = 1;
    tiny.clearCount = 1;
    tiny.bindCount = 20;
    DepthValidator::Validate(tiny, 1920, 1080);
    EXPECT_FALSE(tiny.valid);
}
