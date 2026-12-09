#include <gtest/gtest.h>
#include "core/engine_scanners/universal_scanner.h"
#include "vr/data_space_camera_adapter.h"
#include <cstring>
#include <cmath>
#include <array>

using namespace vrinject;
using namespace vrinject::engine_scanners;

namespace {

std::array<float, 16> MakeIdentity4x4() {
    return {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
}

std::array<float, 16> MakeProj16x9(bool rowMajor) {
    // 90 deg horizontal FOV, 16:9 widescreen, LH reverse-Z
    if (rowMajor) {
        return {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.7777f, 0.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
            0.0f, 0.0f, 0.1f, 0.0f
        };
    }
    return {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.7777f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.1f,
        0.0f, 0.0f, 1.0f, 0.0f
    };
}

} // namespace

TEST(UniversalScannerTest, RejectsSkeletalBonePaletteWithoutProjection) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    // 8 consecutive rigid 3x4 compact transforms at 48-byte stride (skinning bones)
    struct BoneCb {
        float bones[8][12];
        uint8_t pad[64];
    } cb{};
    for (int b = 0; b < 8; ++b) {
        cb.bones[b][0] = 1.0f; cb.bones[b][5] = 1.0f; cb.bones[b][10] = 1.0f;
        cb.bones[b][3] = 0.5f * static_cast<float>(b + 1);
        cb.bones[b][7] = 1.2f;
        cb.bones[b][11] = -2.0f;
    }

    scanner.SetFppOverride(true, 2.1f, 0.18f, 0.0f, true, false, true);
    for (int f = 0; f < 5; ++f) {
        cb.bones[0][0] = std::cos(0.05f * f);
        cb.bones[0][2] = std::sin(0.05f * f);
        cb.bones[0][8] = -cb.bones[0][2];
        cb.bones[0][10] = cb.bones[0][0];
        EXPECT_FALSE(scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xBEEF0000ULL));
    }
    EXPECT_FALSE(scanner.HasLockedCamera());
}

TEST(UniversalScannerTest, LocksCompact3x4ViewWithProjAndAppliesNonAccumulatingFpp) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    struct CameraCb {
        float view3x4ColMajor[12]; // 48 bytes at offset +0
        float extraFloats[4];      // 16-byte neighbor data at +48 (must never be corrupted!)
        float proj[16];            // 64-byte widescreen proj at +64
        float pad[32];
    } cb{};

    cb.extraFloats[0] = 42.0f;
    cb.extraFloats[1] = -99.0f;
    cb.extraFloats[2] = 7.5f;
    cb.extraFloats[3] = 1.0f;
    auto proj = MakeProj16x9(false);
    std::memcpy(cb.proj, proj.data(), sizeof(proj));

    scanner.SetFppOverride(true, 2.10f, 0.18f, 0.0f, true, false, true);

    // Simulate 3 frames of dynamic camera CBV upload with subtle rotation
    bool applied = false;
    for (int f = 0; f < 4; ++f) {
        scanner.BeginFrame();
        const float ang = 0.02f * static_cast<float>(f);
        // Column-major 3x4 view matrix (cam looking +Z in LH, world pos at (10, 2, -5))
        cb.view3x4ColMajor[0] = std::cos(ang); cb.view3x4ColMajor[1] = 0.0f; cb.view3x4ColMajor[2] = -std::sin(ang); cb.view3x4ColMajor[3] = -10.0f;
        cb.view3x4ColMajor[4] = 0.0f;          cb.view3x4ColMajor[5] = 1.0f; cb.view3x4ColMajor[6] = 0.0f;           cb.view3x4ColMajor[7] = -2.0f;
        cb.view3x4ColMajor[8] = std::sin(ang); cb.view3x4ColMajor[9] = 0.0f; cb.view3x4ColMajor[10] = std::cos(ang); cb.view3x4ColMajor[11] = 5.0f;
        applied = scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xCAFE1000ULL);
    }

    ASSERT_TRUE(scanner.HasLockedCamera());
    ASSERT_TRUE(applied);
    EXPECT_TRUE(scanner.WasLastWriteApplied());
    EXPECT_EQ(scanner.GetLockedMatrixOffset(), 0u);

    // Adjacent +48 bytes MUST remain intact (strict 48-byte compact write)
    EXPECT_FLOAT_EQ(cb.extraFloats[0], 42.0f);
    EXPECT_FLOAT_EQ(cb.extraFloats[1], -99.0f);

    // Re-running on same untouched persisted CBV MUST NOT accumulate forward offset again!
    const float tzFirst = cb.view3x4ColMajor[11];
    const float tyFirst = cb.view3x4ColMajor[7];
    scanner.BeginFrame();
    ASSERT_TRUE(scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xCAFE1000ULL));
    EXPECT_NEAR(cb.view3x4ColMajor[11], tzFirst, 1e-4f);
    EXPECT_NEAR(cb.view3x4ColMajor[7], tyFirst, 1e-4f);

    // Disabling FPP restores the original untouched view matrix cleanly
    scanner.SetFppOverride(false, 0.0f, 0.0f, 0.0f, true, false);
    scanner.BeginFrame();
    EXPECT_FALSE(scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xCAFE1000ULL));
    EXPECT_NEAR(cb.view3x4ColMajor[11], 5.0f, 1e-4f);
    EXPECT_NEAR(cb.view3x4ColMajor[7], -2.0f, 1e-4f);
}

TEST(UniversalScannerTest, Updates4x4RowMajorViewAndViewProjCoherently) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    struct RowCb {
        float view[16];
        float proj[16];
        float viewProj[16];
    } cb{};

    auto id = MakeIdentity4x4();
    id[14] = 8.0f; // camera-space z translation
    auto proj = MakeProj16x9(true);
    std::memcpy(cb.view, id.data(), sizeof(id));
    std::memcpy(cb.proj, proj.data(), sizeof(proj));

    scanner.SetFppOverride(true, 1.35f, 0.12f, 0.0f, true, true, true);
    for (int f = 0; f < 4; ++f) {
        scanner.BeginFrame();
        const float a = 0.015f * static_cast<float>(f);
        cb.view[0] = std::cos(a);  cb.view[2] = std::sin(a);
        cb.view[8] = -std::sin(a); cb.view[10] = std::cos(a);
        cb.view[12] = 0.0f; cb.view[13] = 0.0f; cb.view[14] = 8.0f; cb.view[15] = 1.0f;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                cb.viewProj[r * 4 + c] =
                    cb.view[r * 4 + 0] * cb.proj[0 * 4 + c] +
                    cb.view[r * 4 + 1] * cb.proj[1 * 4 + c] +
                    cb.view[r * 4 + 2] * cb.proj[2 * 4 + c] +
                    cb.view[r * 4 + 3] * cb.proj[3 * 4 + c];
            }
        }
        scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xFACE2000ULL);
    }

    ASSERT_TRUE(scanner.HasLockedCamera());
    ASSERT_TRUE(scanner.WasLastWriteApplied());
    EXPECT_NEAR(cb.view[14], 8.0f - 1.35f, 1e-3f);
    EXPECT_NEAR(cb.view[13], -0.12f, 1e-3f);
    // In LH reverse-Z proj (near=0.1 at m[3][2]), viewProj[3][2] = newView[3][2]*0 + 0.1, viewProj[3][3] = newView[3][2]
    EXPECT_NEAR(cb.viewProj[15], 8.0f - 1.35f, 1e-3f);
}

TEST(UniversalScannerTest, BlocksCbvWriteWithoutWriteAuthorizationAndTracksCandidates) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    struct CameraCb {
        float view3x4ColMajor[12];
        float pad[4];
        float proj[16];
    } cb{};
    auto proj = MakeProj16x9(false);
    std::memcpy(cb.proj, proj.data(), sizeof(proj));

    // Request FPP preset, but DO NOT grant write authorization (writeAuthorized = false)
    scanner.SetFppOverride(true, 2.10f, 0.18f, 0.0f, true, false, false);
    EXPECT_FALSE(scanner.IsWriteAuthorized());

    bool applied = false;
    for (int f = 0; f < 4; ++f) {
        scanner.BeginFrame();
        const float ang = 0.02f * static_cast<float>(f);
        cb.view3x4ColMajor[0] = std::cos(ang); cb.view3x4ColMajor[1] = 0.0f; cb.view3x4ColMajor[2] = -std::sin(ang); cb.view3x4ColMajor[3] = 0.0f;
        cb.view3x4ColMajor[4] = 0.0f;          cb.view3x4ColMajor[5] = 1.0f; cb.view3x4ColMajor[6] = 0.0f;           cb.view3x4ColMajor[7] = -2.0f;
        cb.view3x4ColMajor[8] = std::sin(ang); cb.view3x4ColMajor[9] = 0.0f; cb.view3x4ColMajor[10] = std::cos(ang); cb.view3x4ColMajor[11] = 5.0f;
        applied = scanner.ProcessConstantBuffer(&cb, sizeof(cb), 0xDEAD3000ULL);
        if (f == 0) {
            EXPECT_GT(scanner.GetCandidateCount(), 0u);
            EXPECT_TRUE(scanner.IsValidatingCandidates());
        }
    }

    EXPECT_TRUE(scanner.HasLockedCamera());
    EXPECT_FALSE(applied);
    EXPECT_FALSE(scanner.WasLastWriteApplied());
    EXPECT_NEAR(cb.view3x4ColMajor[11], 5.0f, 1e-4f);
    EXPECT_NEAR(cb.view3x4ColMajor[7], -2.0f, 1e-4f);
}

TEST(UniversalScannerTest, LocksLargeUploadRingBufferAbove64KB) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    // Simulate a large (> 64 KB) DX12 upload ring buffer containing a suballocated camera CBV
    constexpr size_t kLargeRingBytes = 131072; // 128 KB
    std::vector<uint8_t> ringBuf(kLargeRingBytes, 0);
    const std::array<float, 16> proj = MakeProj16x9(false);

    scanner.SetFppOverride(true, 1.5f, 0.2f, 0.0f, true, false, false);

    for (int f = 0; f < 6; ++f) {
        scanner.BeginFrame();
        const float yaw = 0.08f * static_cast<float>(f);
        const float c = std::cos(yaw);
        const float s = std::sin(yaw);

        float view3x4[12] = {
            c,    0.0f,  s,    3.0f + 0.1f * static_cast<float>(f),
            0.0f, 1.0f,  0.0f, -1.8f,
            -s,   0.0f,  c,    7.0f
        };
        float guard[4] = { 11.0f, 22.0f, 33.0f, 44.0f };
        std::memcpy(ringBuf.data() + 0, view3x4, sizeof(view3x4));
        std::memcpy(ringBuf.data() + 48, guard, sizeof(guard));
        std::memcpy(ringBuf.data() + 64, proj.data(), sizeof(float) * 16);

        // Even with a 128 KB slice, analysis must inspect the sub-window and lock without rejecting
        scanner.ProcessConstantBuffer(ringBuf.data(), ringBuf.size(), 0xABCD0000ULL);
    }

    EXPECT_TRUE(scanner.HasLockedCamera());
    const auto diag = scanner.GetDiscoveryDiagnostics();
    EXPECT_GE(diag.totalSlicesObserved, 6u);
    EXPECT_GT(diag.slicesAnalyzed, 0u);
    EXPECT_TRUE(diag.hasLockedCamera);
    EXPECT_TRUE(diag.lockedHasSameSliceProj);
    EXPECT_FALSE(diag.descriptorTableHooksActive);
    EXPECT_FALSE(diag.copyBufferRegionHooksActive);
}

TEST(UniversalScannerTest, TracksCrossSliceProjNegativeCooldownAndEvictionSafety) {
    UniversalScanner scanner;
    ASSERT_TRUE(scanner.Initialize());

    const std::array<float, 16> projCol = MakeProj16x9(false);
    const std::array<float, 16> projRow = MakeProj16x9(true);
    std::array<float, 64> noiseBuf{};
    for (size_t i = 0; i < noiseBuf.size(); ++i) {
        noiseBuf[i] = static_cast<float>(i + 1) * 0.37f;
    }

    // 260 stationary single-view CBVs (no proj) to exercise >=256 non-wiping candidate eviction
    std::vector<std::array<float, 16>> dummyViews(260);
    for (size_t d = 0; d < dummyViews.size(); ++d) {
        dummyViews[d] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            1.0f + 0.05f * static_cast<float>(d), 2.0f, 5.0f, 1.0f
        };
    }

    // Column-major CBV holding { View4x4, ViewProj4x4 } WITHOUT same-slice Proj
    struct ViewAndVpCb {
        float viewCol[16];
        float vpCol[16];
    } viewAndVp{};

    scanner.SetFppOverride(true, 1.0f, 0.15f, 0.0f, true, false, false);

    size_t dummyCursor = 0;
    for (int f = 0; f < 14; ++f) {
        scanner.BeginFrame();

        // Separate projection CBV slice (like RE Engine per-view proj constant buffer)
        std::array<float, 16> projCopy = projCol;
        scanner.RecordBoundConstantBuffer(projCopy.data(), projCopy.size() * sizeof(float), 0x10001000ULL);

        // Same noise buffer repeated each frame must trigger negative-probe cooldown
        scanner.RecordBoundConstantBuffer(noiseBuf.data(), noiseBuf.size() * sizeof(float), 0x20002000ULL);

        // Moving 4x4 column-major View + paired ViewProj (View * observed Proj)
        const float yaw = 0.09f * static_cast<float>(f);
        const float c = std::cos(yaw);
        const float s = std::sin(yaw);
        const float tz = 4.0f + 0.2f * static_cast<float>(f);
        float viewRow[16] = {
            c,    0.0f,  s,   0.0f,
            0.0f, 1.0f,  0.0f, 0.0f,
            -s,   0.0f,  c,   0.0f,
            2.0f, 1.5f,  tz,  1.0f
        };
        float vpRow[16]{};
        for (int r = 0; r < 4; ++r) {
            for (int col = 0; col < 4; ++col) {
                viewAndVp.viewCol[col * 4 + r] = viewRow[r * 4 + col];
                vpRow[r * 4 + col] =
                    viewRow[r * 4 + 0] * projRow[0 * 4 + col] +
                    viewRow[r * 4 + 1] * projRow[1 * 4 + col] +
                    viewRow[r * 4 + 2] * projRow[2 * 4 + col] +
                    viewRow[r * 4 + 3] * projRow[3 * 4 + col];
            }
        }
        for (int r = 0; r < 4; ++r) {
            for (int col = 0; col < 4; ++col) {
                viewAndVp.vpCol[col * 4 + r] = vpRow[r * 4 + col];
            }
        }

        scanner.RecordBoundConstantBuffer(&viewAndVp, sizeof(viewAndVp), 0x30003000ULL);
        scanner.ProcessPendingBoundConstantBuffers();

        // Spread 260 stationary single-view CBVs across frames (<=20/frame within 24/frame budget)
        for (int k = 0; k < 20 && dummyCursor < dummyViews.size(); ++k, ++dummyCursor) {
            scanner.ProcessConstantBuffer(
                dummyViews[dummyCursor].data(),
                dummyViews[dummyCursor].size() * sizeof(float),
                0x40000000ULL + (dummyCursor * 256ULL));
        }
    }

    const auto diag = scanner.GetDiscoveryDiagnostics();
    EXPECT_GE(diag.projSlicesDetected, 1u);
    EXPECT_GT(diag.negativeCooldownHits, 0u);
    EXPECT_TRUE(diag.hasLockedCamera);
    EXPECT_TRUE(diag.lockedHasCrossSliceProj);
    EXPECT_EQ(scanner.GetLockedBufferKey(), 0x30003000ULL);
    EXPECT_FALSE(diag.descriptorTableHooksActive);
    EXPECT_FALSE(diag.copyBufferRegionHooksActive);
}
