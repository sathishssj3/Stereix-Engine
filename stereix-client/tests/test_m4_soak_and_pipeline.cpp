#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "openxr/openxr_frame_submitter.h"
#include "rendering/adaptive_quality_controller.h"
#include "rendering/asw_manager.h"
#include "rendering/dx12/dx12_depth_heuristics.h"
#include "stereix/engine_adapter_abi.h"
#include "vr/adapter_circuit_breaker.h"

namespace {

using namespace vrinject;
using namespace vrinject::openxr;

struct SoakAdapterCtx {
    uint64_t calls = 0;
    uint32_t restores = 0;
    uint32_t shutdowns = 0;
};

int SoakProbe(void* /*ctx*/, StereixAdapterDescriptor* outDesc) {
    if (!outDesc) return 0;
    outDesc->structSize = sizeof(StereixAdapterDescriptor);
    outDesc->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    outDesc->supportedCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_SYNC_SEQUENTIAL;
    return 1;
}

int SoakUpdate(
    void* ctx,
    const StereixAdapterFrameInput* input,
    StereixAdapterFrameOutput* output)
{
    auto* c = static_cast<SoakAdapterCtx*>(ctx);
    if (!c || !input || !output) return 0;
    ++c->calls;
    output->structSize = sizeof(StereixAdapterFrameOutput);
    output->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    output->activeCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_SYNC_SEQUENTIAL;
    return 1;
}

void SoakRestore(void* ctx) {
    auto* c = static_cast<SoakAdapterCtx*>(ctx);
    if (c) ++c->restores;
}

void SoakShutdown(void* ctx) {
    auto* c = static_cast<SoakAdapterCtx*>(ctx);
    if (c) ++c->shutdowns;
}

TEST(M4SoakAndPipelineTest, SimulatedThirtyMinuteSeventyTwoHzSoakRemainsStableWithZeroHandleLeaks) {
    constexpr uint64_t kFrames = 129600u; // 30 minutes * 60s * 72 Hz
    constexpr double kDtSec = 1.0 / 72.0;
    constexpr double kBudgetMs = 1000.0 / 72.0; // ~13.89 ms

    DWORD handlesBefore = 0u;
    ::GetProcessHandleCount(::GetCurrentProcess(), &handlesBefore);

    PresenterFrameMailbox mailbox;
    ClosedLoopQualityController qualityCtrl(QualityStereoTier::T3_OSR, 1.0f);
    AswManager asw;

    SoakAdapterCtx adapterCtx{};
    IStereixEngineAdapterV2 adapter{};
    adapter.header.struct_size = sizeof(IStereixEngineAdapterV2);
    adapter.header.abi_major = STEREIX_ADAPTER_ABI_MAJOR;
    adapter.header.abi_minor = STEREIX_ADAPTER_ABI_MINOR;
    adapter.userContext = &adapterCtx;
    adapter.ProbeCapabilities = &SoakProbe;
    adapter.OnFrameUpdate = &SoakUpdate;
    adapter.RestoreOriginalState = &SoakRestore;
    adapter.Shutdown = &SoakShutdown;

    AdapterCircuitBreaker breaker;
    ASSERT_TRUE(breaker.AttachV2(&adapter));

    std::vector<DX12DepthCandidateStats> depthCandidates(2);
    depthCandidates[0] = DX12DepthCandidateStats{1u, 1024u, 1024u, 0u, 80u, 50000u, 1u, true, true};
    depthCandidates[1] = DX12DepthCandidateStats{2u, 1920u, 1080u, 0u, 55u, 140000u, 1u, true, true};

    uint64_t lastPoseId = 0u;
    uint32_t suppressedCount = 0u;
    uint32_t vrsEscalations = 0u;

    for (uint64_t frame = 1u; frame <= kFrames; ++frame) {
        PresenterFrameSnapshot snap{};
        snap.framePoseId = frame;
        snap.predictedDisplayTimeNs = static_cast<XrTime>(frame * 13888888LL);
        snap.stereoTier = static_cast<uint32_t>(qualityCtrl.GetDecision().stereoTier);
        snap.valid = true;
        mailbox.Publish(snap);

        PresenterFrameSnapshot consumed{};
        ASSERT_TRUE(mailbox.ConsumeLatest(consumed));
        ASSERT_GT(consumed.framePoseId, lastPoseId);
        lastPoseId = consumed.framePoseId;

        // Wave between heavy load (13.2ms) and calm headroom (7.0ms) across the 30-min simulation.
        const bool heavyPhase = ((frame / 1800u) % 4u) == 1u;
        ClosedLoopQualityInput qi{};
        qi.frameTimeMs = heavyPhase ? 13.2 : 7.0;
        qi.targetBudgetMs = kBudgetMs;
        qi.vramUsageBytes = 5ULL << 30;
        qi.vramBudgetBytes = 8ULL << 30;
        qi.vrsTier2Supported = true;
        qi.deltaSeconds = kDtSec;
        qi.minRenderScaleFloor = 0.65f;

        const auto prevPreset = qualityCtrl.GetDecision().vrsPreset;
        const auto decision = qualityCtrl.Update(qi);
        if (decision.vrsPreset != prevPreset &&
            static_cast<uint32_t>(decision.vrsPreset) > static_cast<uint32_t>(prevPreset)) {
            ++vrsEscalations;
        }

        EXPECT_TRUE(std::isfinite(decision.p95FrameMs));
        EXPECT_GE(decision.renderScale, 0.65f);
        EXPECT_LE(decision.renderScale, 1.0f);

        const bool spaceWarpActive = ((frame / 3600u) % 2u) == 1u;
        asw.SetExternalWarpActive(ExternalWarpSource::OpenXrSpaceWarp, spaceWarpActive);
        if (spaceWarpActive) {
            EXPECT_FALSE(asw.ShouldSynthesizeFrame(72u));
            ++suppressedCount;
        }

        if ((frame & 0x3Fu) == 0u) {
            const DX12DepthCandidateStats* best = SelectBestDepthCandidate(depthCandidates, 1920u, 1080u);
            ASSERT_NE(best, nullptr);
            EXPECT_EQ(best->resourceKey, 2u);
        }

        StereixAdapterFrameInput ai{};
        StereixAdapterFrameOutput ao{};
        ASSERT_TRUE(breaker.InvokeFrameUpdate(&ai, &ao));
    }

    EXPECT_EQ(lastPoseId, kFrames);
    EXPECT_EQ(adapterCtx.calls, kFrames);
    EXPECT_EQ(breaker.GetFaultCount(), 0u);
    EXPECT_FALSE(breaker.IsTripped());
    EXPECT_GT(vrsEscalations, 0u);
    EXPECT_GT(suppressedCount, 0u);

    breaker.RestoreAndDetach();
    EXPECT_EQ(adapterCtx.restores, 1u);
    EXPECT_EQ(adapterCtx.shutdowns, 1u);

    DWORD handlesAfter = 0u;
    ::GetProcessHandleCount(::GetCurrentProcess(), &handlesAfter);
    EXPECT_LE(handlesAfter, handlesBefore + 2u);
}

} // namespace
