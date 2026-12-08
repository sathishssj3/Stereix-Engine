#include <gtest/gtest.h>
#include "memory_scanner/camera_delta_tracker.h"
#include "memory_scanner/page_scanner.h"
#include "memory_scanner/pointer_chain_resolver.h"
#include "hooks/input_hook.h"
#include "core/config_manager.h"
#include "core/subsystem_context.h"
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

using namespace vrinject;

TEST(CameraDeltaTrackerTest, ViewMatrixValidationFloat) {
    // Identity view matrix (looking forward from origin)
    float identityView[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 5.0f, 1.0f
    };
    EXPECT_TRUE(PageScanner::IsValidViewMatrixFloat(identityView));

    // Rotated 90 degrees around Y axis
    float rotatedView[16] = {
        0.0f, 0.0f, -1.0f, 0.0f,
        0.0f, 1.0f,  0.0f, 0.0f,
        1.0f, 0.0f,  0.0f, 0.0f,
        10.0f, -2.0f, 5.0f, 1.0f
    };
    EXPECT_TRUE(PageScanner::IsValidViewMatrixFloat(rotatedView));

    // Invalid: non-normalized basis vector
    float invalidScaled[16] = {
        2.5f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    EXPECT_FALSE(PageScanner::IsValidViewMatrixFloat(invalidScaled));

    // Invalid: non-orthogonal vectors
    float nonOrthogonal[16] = {
        0.707f, 0.707f, 0.0f, 0.0f,
        0.707f, 0.707f, 0.0f, 0.0f,
        0.0f,   0.0f,   1.0f, 0.0f,
        0.0f,   0.0f,   0.0f, 1.0f
    };
    EXPECT_FALSE(PageScanner::IsValidViewMatrixFloat(nonOrthogonal));

    // Compact 3x4 (48-byte) RE Engine matrix where [15] is the next matrix's Tx (not 1.0)
    float compact3x4[12] = {
        0.92f,  0.40f, -0.04f,  1.06f,
       -0.39f,  0.91f,  0.15f, 36.89f,
        0.09f, -0.12f,  0.99f,-24.98f
    };
    EXPECT_TRUE(PageScanner::IsValidCompact3x4ViewFloat(compact3x4));

    // Compact 3x4 with zero/near-zero translation must be rejected to avoid false positives
    float originCompact3x4[12] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f
    };
    EXPECT_FALSE(PageScanner::IsValidCompact3x4ViewFloat(originCompact3x4));
}

TEST(CameraDeltaTrackerTest, ViewMatrixValidationDouble) {
    double identityViewD[16] = {
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, -10.0, 1.0
    };
    EXPECT_TRUE(PageScanner::IsValidViewMatrixDouble(identityViewD));

    double invalidD[16] = { 0.0 };
    EXPECT_FALSE(PageScanner::IsValidViewMatrixDouble(invalidD));
}

TEST(CameraDeltaTrackerTest, ProjectionMatrixValidation) {
    // Row-major standard DX perspective projection
    float projRowMajor[16] = {
        1.3f, 0.0f, 0.0f,  0.0f,
        0.0f, 1.7f, 0.0f,  0.0f,
        0.0f, 0.0f, 1.001f, 1.0f,
        0.0f, 0.0f, -0.1f, 0.0f
    };
    EXPECT_TRUE(PageScanner::IsValidProjectionMatrixFloat(projRowMajor, 90.0f));

    // Column-major perspective projection
    float projColMajor[16] = {
        1.3f, 0.0f, 0.0f,   0.0f,
        0.0f, 1.7f, 0.0f,   0.0f,
        0.0f, 0.0f, 1.001f, -0.1f,
        0.0f, 0.0f, 1.0f,   0.0f
    };
    EXPECT_TRUE(PageScanner::IsValidProjectionMatrixFloat(projColMajor, 90.0f));

    // Non-perspective matrix (w-divide is zero)
    float orthoMat[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    EXPECT_FALSE(PageScanner::IsValidProjectionMatrixFloat(orthoMat, 90.0f));
}

TEST(CameraDeltaTrackerTest, InputHookDeltaAccumulation) {
    InputHook& input = InputHook::GetInstance();
    
    // Drain any prior residual deltas
    float mDelta = 0.0f, sDelta = 0.0f;
    input.ConsumeAccumulatedInputDeltas(mDelta, sDelta);

    // Record mouse movement
    input.RecordPhysicalMouseDelta(30, 40);
    input.RecordThumbstickDelta(0.5f, 0.5f);

    input.ConsumeAccumulatedInputDeltas(mDelta, sDelta);
    EXPECT_NEAR(mDelta, 50.0f, 0.1f); // sqrt(30^2 + 40^2) = 50
    EXPECT_GT(sDelta, 0.5f);

    // Subsequent call must return 0 (consumed)
    input.ConsumeAccumulatedInputDeltas(mDelta, sDelta);
    EXPECT_EQ(mDelta, 0.0f);
    EXPECT_EQ(sDelta, 0.0f);
}

TEST(CameraDeltaTrackerTest, PointerChainResolutionAndDereference) {
    PointerChainResolver resolver;

    // Simulate module memory buffer: static pointer -> dynamic object -> matrix
    uint8_t dummyModule[1024] = {};
    float targetMatrix[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    // Object base address
    uint8_t* objectBase = reinterpret_cast<uint8_t*>(targetMatrix) - 0x40;

    // Module base points to objectBase at offset 0x80
    uintptr_t* staticPtrSlot = reinterpret_cast<uintptr_t*>(dummyModule + 0x80);
    *staticPtrSlot = reinterpret_cast<uintptr_t>(objectBase);

    resolver.SetModuleBounds(dummyModule, sizeof(dummyModule));

    PointerChain chain;
    bool resolved = resolver.ResolveChain(reinterpret_cast<uint8_t*>(targetMatrix), chain, 0x1000);
    EXPECT_TRUE(resolved);
    EXPECT_EQ(chain.baseOffset, 0x80);
    ASSERT_EQ(chain.offsets.size(), 1u);
    EXPECT_EQ(chain.offsets[0], 0x40);

    // Dereference chain
    uint8_t* derefAddr = resolver.DereferenceChain(chain);
    EXPECT_EQ(derefAddr, reinterpret_cast<uint8_t*>(targetMatrix));
}

TEST(CameraDeltaTrackerTest, PointerChainCacheSerialization) {
    PointerChainResolver resolver;

    PointerChain originalChain;
    originalChain.baseOffset = 0x1A40;
    originalChain.offsets = { 0x30, 0x180 };
    originalChain.isDoublePrecision = true;
    originalChain.valid = true;

    std::string testExe = "TestCameraGame.exe";
    EXPECT_TRUE(resolver.SaveCache(testExe, originalChain));

    PointerChain loadedChain;
    EXPECT_TRUE(resolver.LoadCache(testExe, loadedChain));
    EXPECT_TRUE(loadedChain.valid);
    EXPECT_EQ(loadedChain.baseOffset, originalChain.baseOffset);
    EXPECT_EQ(loadedChain.offsets, originalChain.offsets);
    EXPECT_EQ(loadedChain.isDoublePrecision, originalChain.isDoublePrecision);
}

TEST(CameraDeltaTrackerTest, PageScannerEligibilityFiltersReadOnlyAndExecPages) {
    EXPECT_TRUE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READWRITE, MEM_PRIVATE, 65536));
    EXPECT_TRUE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_WRITECOPY, MEM_PRIVATE, 65536));
    EXPECT_TRUE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READWRITE, MEM_MAPPED, 4ULL * 1024ULL * 1024ULL));

    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_RESERVE, PAGE_READWRITE, MEM_PRIVATE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READONLY, MEM_PRIVATE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_EXECUTE_READ, MEM_PRIVATE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_EXECUTE_READWRITE, MEM_PRIVATE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READWRITE, MEM_IMAGE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READWRITE | PAGE_GUARD, MEM_PRIVATE, 65536));
    EXPECT_FALSE(PageScanner::IsEligibleScanRegion(MEM_COMMIT, PAGE_READWRITE, MEM_MAPPED, 128ULL * 1024ULL * 1024ULL));
}

TEST(CameraDeltaTrackerTest, PageScannerProjectionValidationRejectsZeroScaleAndNaN) {
    float degenerateZeroScale[16] = {};
    degenerateZeroScale[10] = 1.0f;
    degenerateZeroScale[11] = 1.0f;
    degenerateZeroScale[14] = 0.1f;
    EXPECT_FALSE(PageScanner::IsValidProjectionMatrixFloat(degenerateZeroScale, 90.0f));

    float validDx12RevZ[16] = {
        1.299f, 0.0f,   0.0f, 0.0f,
        0.0f,   2.309f, 0.0f, 0.0f,
        0.0f,   0.0f,   0.0f, 1.0f,
        0.0f,   0.0f,   0.1f, 0.0f
    };
    EXPECT_TRUE(PageScanner::IsValidProjectionMatrixFloat(validDx12RevZ, 90.0f));

    float validVkNegY[16] = {
        1.299f,  0.0f,   0.0f, 0.0f,
        0.0f,   -2.309f, 0.0f, 0.0f,
        0.0f,    0.0f,   0.0f, 1.0f,
        0.0f,    0.0f,   0.1f, 0.0f
    };
    EXPECT_TRUE(PageScanner::IsValidProjectionMatrixFloat(validVkNegY, 90.0f));

    validDx12RevZ[14] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(PageScanner::IsValidProjectionMatrixFloat(validDx12RevZ, 90.0f));
}

TEST(CameraDeltaTrackerTest, IngestCandidatesSyncsWhenSweepSizeRemainsAtCap608) {
    constexpr size_t kViewCap = 512;
    constexpr size_t kProjCount = 96;
    constexpr size_t kCap = kViewCap + kProjCount; // 608 total (matches PageScanner cap)
    struct MatrixSlot {
        float data[16];
    };
    std::vector<MatrixSlot> batch1Buffers(kCap);
    std::vector<MatrixSlot> batch2Buffers(kCap);
    std::vector<MemoryMatrixCandidate> batch1(kCap);
    std::vector<MemoryMatrixCandidate> batch2(kCap);

    for (size_t i = 0; i < kCap; ++i) {
        const bool isView = (i < kViewCap);
        batch1Buffers[i].data[0] = 1.0f;
        batch1Buffers[i].data[5] = 1.0f;
        batch1Buffers[i].data[10] = 1.0f;
        batch1Buffers[i].data[15] = 1.0f;
        batch1Buffers[i].data[12] = static_cast<float>(i) + 1.0f;
        batch1[i].address = reinterpret_cast<uint8_t*>(batch1Buffers[i].data);
        batch1[i].isViewMatrix = isView;
        batch1[i].isProjectionMatrix = !isView;

        batch2Buffers[i].data[0] = 1.0f;
        batch2Buffers[i].data[5] = 1.0f;
        batch2Buffers[i].data[10] = 1.0f;
        batch2Buffers[i].data[15] = 1.0f;
        batch2Buffers[i].data[12] = static_cast<float>(i) + 100.0f;
        batch2[i].address = reinterpret_cast<uint8_t*>(batch2Buffers[i].data);
        batch2[i].isViewMatrix = isView;
        batch2[i].isProjectionMatrix = !isView;
    }

    CameraDeltaTracker tracker;
    EXPECT_EQ(tracker.GetLastSyncedSweepGeneration(), 0u);

    tracker.IngestCandidates(1, batch1);
    EXPECT_EQ(tracker.GetLastSyncedSweepGeneration(), 1u);
    EXPECT_EQ(tracker.GetCandidateCount(), kCap);

    // Repeating same generation must be a no-op
    tracker.IngestCandidates(1, batch1);
    EXPECT_EQ(tracker.GetLastSyncedSweepGeneration(), 1u);
    EXPECT_EQ(tracker.GetCandidateCount(), kCap);

    // Equal-size batch (608 == 608) at generation 2 must STILL synchronize new candidates!
    tracker.IngestCandidates(2, batch2);
    EXPECT_EQ(tracker.GetLastSyncedSweepGeneration(), 2u);
    EXPECT_EQ(tracker.GetCandidateCount(), kCap);
}

TEST(CameraDeltaTrackerTest, Rejects2dUiOrthoScreenTransformFrom6DofLock) {
    // Reproduces 2D/UI pixel-space matrix (e.g. t=(1613.74, 1395.33, 0.00) with planar Z=(0,0,1))
    float uiMatrix[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        1613.74f, 1395.33f, 0.0f, 1.0f
    };
    MemoryMatrixCandidate cand{};
    cand.address = reinterpret_cast<uint8_t*>(uiMatrix);
    cand.isViewMatrix = true;

    CameraDeltaTracker tracker;
    tracker.IngestCandidates(1, { cand });

    for (int f = 0; f < 10; ++f) {
        const float angle = 0.12f * static_cast<float>(f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        uiMatrix[0] = c;
        uiMatrix[1] = s;
        uiMatrix[4] = -s;
        uiMatrix[5] = c;
        uiMatrix[12] = 1613.74f + 15.0f * static_cast<float>(f);

        XrPosef hmdPose{};
        hmdPose.orientation.y = std::sin(angle * 0.5f);
        hmdPose.orientation.w = std::cos(angle * 0.5f);
        tracker.UpdateHeadsetPose(hmdPose);
        tracker.PollAndTrackCandidates();
    }

    EXPECT_FALSE(tracker.IsLocked());
    EXPECT_EQ(tracker.GetLockedViewAddress(), nullptr);
}

namespace {
struct ScopedSubsystemConfigGuard {
    explicit ScopedSubsystemConfigGuard(const std::shared_ptr<ConfigManager>& cfg) {
        SubsystemContext::Get().Initialize(nullptr, cfg);
    }
    ~ScopedSubsystemConfigGuard() {
        SubsystemContext::Get().Shutdown();
    }
};

struct alignas(16) MockPairedCameraBlock {
    float view[16]{};
    float world[16]{};
    float proj[16]{};
};

void FillRowMajorYRotatedView(float angle, float tx, float ty, float tz, float out[16]) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    out[0] = c;    out[1] = 0.0f; out[2] = -s;   out[3] = 0.0f;
    out[4] = 0.0f; out[5] = 1.0f; out[6] = 0.0f; out[7] = 0.0f;
    out[8] = s;    out[9] = 0.0f; out[10] = c;   out[11] = 0.0f;
    out[12] = tx;  out[13] = ty;  out[14] = tz;  out[15] = 1.0f;
}

void FillRowMajorRhRevZProj(float m00, float m11, float out[16]) {
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = m00;
    out[5] = m11;
    out[10] = 0.0f;
    out[11] = -1.0f;
    out[14] = 0.1f;
    out[15] = 0.0f;
}
} // namespace

TEST(CameraDeltaTrackerTest, DoesNotDoubleTransposeRowMajorReEngineCameraWhenConfigSaysColumnMajor) {
    auto cfg = std::make_shared<ConfigManager>();
    cfg->GetConfigMutable().engineType = "REEngine";
    cfg->GetConfigMutable().hasRowMajorOverride = true;
    cfg->GetConfigMutable().rowMajorMatrices = false; // Intentionally wrong config claiming column-major
    ScopedSubsystemConfigGuard ctxGuard(cfg);

    auto camBlock = std::make_unique<MockPairedCameraBlock>();
    FillRowMajorYRotatedView(0.0f, 10.0f, 2.0f, -5.0f, camBlock->view);
    FillRowMajorYRotatedView(0.0f, 10.0f, 2.0f, -5.0f, camBlock->world);
    FillRowMajorRhRevZProj(1.358f, 2.414f, camBlock->proj);

    MemoryMatrixCandidate viewCand{};
    viewCand.address = reinterpret_cast<uint8_t*>(camBlock->view);
    viewCand.isViewMatrix = true;

    CameraDeltaTracker tracker;
    tracker.IngestCandidates(1, { viewCand });

    for (int f = 0; f < 8; ++f) {
        const float angle = 0.18f * static_cast<float>(f);
        FillRowMajorYRotatedView(angle, 10.0f, 2.0f, -5.0f, camBlock->view);

        XrPosef hmdPose{};
        hmdPose.orientation.y = std::sin(angle * 0.5f);
        hmdPose.orientation.w = std::cos(angle * 0.5f);
        tracker.UpdateHeadsetPose(hmdPose);
        tracker.PollAndTrackCandidates();
    }

    ASSERT_TRUE(tracker.IsLocked());
    EXPECT_EQ(tracker.GetLockedViewAddress(), reinterpret_cast<uint8_t*>(camBlock->view));

    Matrix4x4 outView{}, outProj{};
    ASSERT_TRUE(tracker.GetLockedCamera(outView, outProj));
    EXPECT_EQ(tracker.GetLockedProjAddress(), reinterpret_cast<uint8_t*>(camBlock->proj));
    // Row-major translation must remain intact in row 3 (never zeroed out by double-transpose!)
    EXPECT_NEAR(outView.m[3][0], 10.0f, 1e-3f);
    EXPECT_NEAR(outView.m[3][1], 2.0f, 1e-3f);
    EXPECT_NEAR(outView.m[3][2], -5.0f, 1e-3f);
    EXPECT_NEAR(outProj.m[2][3], -1.0f, 1e-3f);
    EXPECT_NEAR(outProj.m[3][2], 0.1f, 1e-3f);
}

TEST(CameraDeltaTrackerTest, RejectsColumnMajorUiOrthoPlanarSpinnerAndFarPlaneAnchors) {
    // 1) Column-major 2D/UI pixel-space planar-Z spinner (translation in column 3)
    float colUiMatrix[16] = {
        1.0f, 0.0f, 0.0f, 960.0f,
        0.0f, 1.0f, 0.0f, 540.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    // 2) Float32 far-plane anchor (|t| > 10000)
    float farAnchorMatrix[16]{};
    FillRowMajorYRotatedView(0.0f, 12000.0f, 15000.0f, -8000.0f, farAnchorMatrix);

    MemoryMatrixCandidate uiCand{};
    uiCand.address = reinterpret_cast<uint8_t*>(colUiMatrix);
    uiCand.isViewMatrix = true;

    MemoryMatrixCandidate farCand{};
    farCand.address = reinterpret_cast<uint8_t*>(farAnchorMatrix);
    farCand.isViewMatrix = true;

    CameraDeltaTracker tracker;
    tracker.IngestCandidates(1, { uiCand, farCand });

    for (int f = 0; f < 10; ++f) {
        const float angle = 0.15f * static_cast<float>(f);
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        colUiMatrix[0] = c;
        colUiMatrix[1] = -s;
        colUiMatrix[4] = s;
        colUiMatrix[5] = c;
        colUiMatrix[3] = 960.0f + 12.0f * static_cast<float>(f);

        FillRowMajorYRotatedView(angle, 12000.0f, 15000.0f, -8000.0f, farAnchorMatrix);

        XrPosef hmdPose{};
        hmdPose.orientation.y = std::sin(angle * 0.5f);
        hmdPose.orientation.w = std::cos(angle * 0.5f);
        tracker.UpdateHeadsetPose(hmdPose);
        tracker.PollAndTrackCandidates();
    }

    EXPECT_FALSE(tracker.IsLocked());
    EXPECT_EQ(tracker.GetLockedViewAddress(), nullptr);
}

TEST(CameraDeltaTrackerTest, RejectsPortraitProjectionAndPrefersPairedCameraOverCompact3x4) {
    // Portrait projection block next to a compact 3x4 view (e.g., 9:16 portrait RT / shadow)
    auto portraitBlock = std::make_unique<MockPairedCameraBlock>();
    FillRowMajorYRotatedView(0.0f, 5.0f, 1.8f, 3.0f, portraitBlock->view);
    FillRowMajorRhRevZProj(2.414f, 1.358f, portraitBlock->proj); // Portrait m00 > m11 (aspect 0.562)

    // True paired landscape camera block (View + World + Landscape 16:9 Proj at +128)
    auto pairedBlock = std::make_unique<MockPairedCameraBlock>();
    FillRowMajorYRotatedView(0.0f, 12.0f, 2.0f, -4.0f, pairedBlock->view);
    FillRowMajorYRotatedView(0.0f, 12.0f, 2.0f, -4.0f, pairedBlock->world);
    FillRowMajorRhRevZProj(1.358f, 2.414f, pairedBlock->proj); // Landscape 16:9

    CameraDeltaTracker tracker;

    MemoryMatrixCandidate compactCand{};
    compactCand.address = reinterpret_cast<uint8_t*>(portraitBlock->view);
    compactCand.isViewMatrix = true;
    compactCand.isCompact3x4 = true;

    MemoryMatrixCandidate pairedCand{};
    pairedCand.address = reinterpret_cast<uint8_t*>(pairedBlock->view);
    pairedCand.isViewMatrix = true;
    pairedCand.isCompact3x4 = false;

    // Step 1: Lock onto the compact unpaired fallback first
    tracker.IngestCandidates(1, { compactCand });
    for (int f = 0; f < 8; ++f) {
        const float angle = 0.03f * static_cast<float>(f);
        FillRowMajorYRotatedView(angle, 5.0f, 1.8f, 3.0f, portraitBlock->view);
        XrPosef hmdPose{};
        hmdPose.orientation.y = std::sin(angle * 0.5f);
        hmdPose.orientation.w = std::cos(angle * 0.5f);
        tracker.UpdateHeadsetPose(hmdPose);
        tracker.PollAndTrackCandidates();
    }
    ASSERT_TRUE(tracker.IsLocked());
    EXPECT_EQ(tracker.GetLockedViewAddress(), reinterpret_cast<uint8_t*>(portraitBlock->view));

    // Portrait projection must NOT be accepted as a valid stereo camera projection
    Matrix4x4 outView{}, outProj{};
    ASSERT_TRUE(tracker.GetLockedCamera(outView, outProj));
    EXPECT_EQ(tracker.GetLockedProjAddress(), nullptr);
    EXPECT_FLOAT_EQ(outProj.m[0][0], 0.0f);
    EXPECT_FLOAT_EQ(outProj.m[1][1], 0.0f);

    // Step 2: Introduce genuine View+Proj camera struct -> must preempt unpaired compact 3x4 lock
    // across throttled 30-frame unpaired rescan intervals (frames 30, 60, 90).
    tracker.IngestCandidates(2, { compactCand, pairedCand });
    for (int f = 8; f < 100; ++f) {
        const float angle = 0.03f * static_cast<float>(f);
        FillRowMajorYRotatedView(angle, 5.0f, 1.8f, 3.0f, portraitBlock->view);
        FillRowMajorYRotatedView(angle, 12.0f, 2.0f, -4.0f, pairedBlock->view);
        XrPosef hmdPose{};
        hmdPose.orientation.y = std::sin(angle * 0.5f);
        hmdPose.orientation.w = std::cos(angle * 0.5f);
        tracker.UpdateHeadsetPose(hmdPose);
        tracker.PollAndTrackCandidates();
    }

    ASSERT_TRUE(tracker.IsLocked());
    EXPECT_EQ(tracker.GetLockedViewAddress(), reinterpret_cast<uint8_t*>(pairedBlock->view));
    ASSERT_TRUE(tracker.GetLockedCamera(outView, outProj));
    EXPECT_EQ(tracker.GetLockedProjAddress(), reinterpret_cast<uint8_t*>(pairedBlock->proj));
    EXPECT_GT(std::abs(outProj.m[1][1]), std::abs(outProj.m[0][0]));
}
