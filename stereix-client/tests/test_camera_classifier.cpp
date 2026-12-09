#include <gtest/gtest.h>
#include "heuristics/camera_classifier.h"

using namespace vrinject;

TEST(CameraClassifierTest, RejectsInvalidMatrix) {
    Matrix4x4 m = {}; // All zeros
    bool rowMajor, revZ;
    EXPECT_FALSE(CameraClassifier::ClassifyMatrix(m, rowMajor, revZ));
}

TEST(CameraClassifierTest, DetectsPerspective) {
    Matrix4x4 m = {};
    // Typical perspective matrix
    m.m[0][0] = 1.0f;
    m.m[1][1] = 1.0f;
    m.m[2][2] = 1.0f; // z scale
    m.m[2][3] = 1.0f; // w = z
    m.m[3][3] = 0.0f; // w from z
    
    bool rowMajor, revZ;
    EXPECT_TRUE(CameraClassifier::ClassifyMatrix(m, rowMajor, revZ));
    EXPECT_TRUE(rowMajor);
}

TEST(CameraClassifierTest, CreatesCandidate) {
    Matrix4x4 m = {};
    m.m[0][0] = 1.0f;
    m.m[1][1] = 1.0f;
    m.m[2][2] = 1.0f;
    m.m[2][3] = 1.0f;
    m.m[3][3] = 0.0f;
    
    CameraCandidate candidate;
    EXPECT_TRUE(CameraClassifier::TryCreateCandidate(123, nullptr, m, candidate));
    EXPECT_EQ(candidate.id, 123);
    EXPECT_TRUE(candidate.valid);
    EXPECT_TRUE(candidate.rowMajor);
}

TEST(CameraClassifierTest, RejectsDegenerateZeroScaleProjection) {
    // Reproduces Vulkan id=5176589728-style false lock where m00=0 and m11=0
    Matrix4x4 zeroScale = {};
    zeroScale.m[2][2] = 1.0f;
    zeroScale.m[2][3] = 1.0f;
    zeroScale.m[3][2] = 0.1f;

    CameraCandidate candidate;
    EXPECT_FALSE(CameraClassifier::TryCreateCandidate(5176589728ULL, nullptr, zeroScale, candidate));

    // Zero X scale alone is also not a valid perspective projection
    Matrix4x4 zeroX = zeroScale;
    zeroX.m[1][1] = 2.0f;
    EXPECT_FALSE(CameraClassifier::TryCreateCandidate(5176589729ULL, nullptr, zeroX, candidate));
}

TEST(CameraClassifierTest, RejectsNonFiniteAndSkewedProjection) {
    Matrix4x4 skewed = {};
    skewed.m[0][0] = 1.3f;
    skewed.m[0][1] = 0.45f; // Significant off-diagonal shear/skew
    skewed.m[1][1] = 2.1f;
    skewed.m[2][2] = 0.0f;
    skewed.m[2][3] = 1.0f;
    skewed.m[3][2] = 0.1f;

    CameraCandidate candidate;
    EXPECT_FALSE(CameraClassifier::TryCreateCandidate(201, nullptr, skewed, candidate));

    Matrix4x4 withNaN = {};
    withNaN.m[0][0] = 1.3f;
    withNaN.m[1][1] = 2.1f;
    withNaN.m[2][3] = 1.0f;
    withNaN.m[3][2] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(CameraClassifier::TryCreateCandidate(202, nullptr, withNaN, candidate));
}

TEST(CameraClassifierTest, AcceptsValidDx12ReverseZAndVulkanNegYProjection) {
    Matrix4x4 dx12RevZ = {};
    dx12RevZ.m[0][0] = 1.299f;
    dx12RevZ.m[1][1] = 2.309f;
    dx12RevZ.m[2][2] = 0.0f;
    dx12RevZ.m[2][3] = 1.0f;
    dx12RevZ.m[3][2] = 0.1f;

    CameraCandidate dx12Cand;
    EXPECT_TRUE(CameraClassifier::TryCreateCandidate(301, nullptr, dx12RevZ, dx12Cand));
    EXPECT_TRUE(dx12Cand.valid);

    Matrix4x4 vkNegY = dx12RevZ;
    vkNegY.m[1][1] = -2.309f;
    CameraCandidate vkCand;
    EXPECT_TRUE(CameraClassifier::TryCreateCandidate(302, nullptr, vkNegY, vkCand));
    EXPECT_TRUE(vkCand.valid);
}
