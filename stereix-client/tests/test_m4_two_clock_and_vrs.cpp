#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "openxr/openxr_frame_submitter.h"
#include "rendering/adaptive_quality_controller.h"
#include "rendering/asw_manager.h"
#include "rendering/dx12/dx12_vrs_foveation.h"
#include "rendering/dxgi_latency_pacer.h"

namespace {

using namespace vrinject;
using namespace vrinject::openxr;

TEST(M4TwoClockAndVrsTest, PresenterMailboxPublishesLatestWithoutBlockingAndDropsStaleFrames) {
    PresenterFrameMailbox mailbox;
    PresenterFrameSnapshot out{};
    EXPECT_FALSE(mailbox.ConsumeLatest(out));

    for (uint64_t i = 1; i <= 3; ++i) {
        PresenterFrameSnapshot snap{};
        snap.framePoseId = i * 10u;
        snap.predictedDisplayTimeNs = static_cast<XrTime>(1000000LL + static_cast<int64_t>(i) * 11111111LL);
        snap.stereoTier = 1u;
        snap.valid = true;
        mailbox.Publish(snap);
    }

    EXPECT_EQ(mailbox.GetPublishedCount(), 3u);
    EXPECT_EQ(mailbox.GetOverwrittenCount(), 2u);
    EXPECT_EQ(mailbox.GetLastPublishedPoseId(), 30u);

    ASSERT_TRUE(mailbox.ConsumeLatest(out));
    EXPECT_EQ(out.framePoseId, 30u);
    EXPECT_EQ(out.stereoTier, 1u);
    EXPECT_EQ(mailbox.GetConsumedCount(), 1u);

    // Second consume without an intervening publish acts as a non-destructive latest-frame latch.
    ASSERT_TRUE(mailbox.ConsumeLatest(out));
    EXPECT_EQ(out.framePoseId, 30u);
    EXPECT_EQ(mailbox.GetConsumedCount(), 2u);
}

TEST(M4TwoClockAndVrsTest, PresenterMailboxConcurrentPublishConsumeIsMonotonic) {
    PresenterFrameMailbox mailbox;
    constexpr uint64_t kTotalFrames = 5000u;
    std::atomic<bool> producerDone{false};
    std::atomic<bool> monotonicOk{true};
    uint64_t consumedCount = 0u;
    uint64_t prevPoseId = 0u;

    std::thread consumer([&]() {
        PresenterFrameSnapshot snap{};
        while (!producerDone.load(std::memory_order_acquire)) {
            if (mailbox.ConsumeLatest(snap)) {
                if (!snap.valid || snap.framePoseId < prevPoseId) {
                    monotonicOk.store(false, std::memory_order_relaxed);
                }
                prevPoseId = snap.framePoseId;
                ++consumedCount;
            }
        }
        if (mailbox.ConsumeLatest(snap)) {
            if (!snap.valid || snap.framePoseId < prevPoseId) {
                monotonicOk.store(false, std::memory_order_relaxed);
            }
            prevPoseId = snap.framePoseId;
            ++consumedCount;
        }
    });

    std::thread producer([&]() {
        for (uint64_t i = 1; i <= kTotalFrames; ++i) {
            PresenterFrameSnapshot snap{};
            snap.framePoseId = i;
            snap.predictedDisplayTimeNs = static_cast<XrTime>(i * 11111111LL);
            snap.valid = true;
            mailbox.Publish(snap);
        }
        producerDone.store(true, std::memory_order_release);
    });

    producer.join();
    consumer.join();

    EXPECT_TRUE(monotonicOk.load());
    EXPECT_EQ(mailbox.GetPublishedCount(), kTotalFrames);
    EXPECT_EQ(prevPoseId, kTotalFrames);
    EXPECT_GE(consumedCount, 1u);
    EXPECT_LE(mailbox.GetOverwrittenCount(), kTotalFrames);
}

TEST(M4TwoClockAndVrsTest, DxgiLatencyPacerUpgradesFlipModelAndClampsLatency) {
    EXPECT_EQ(ClampMaxFrameLatency(0u), 1u);
    EXPECT_EQ(ClampMaxFrameLatency(1u), 1u);
    EXPECT_EQ(ClampMaxFrameLatency(2u), 2u);
    EXPECT_EQ(ClampMaxFrameLatency(16u), 2u);

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 1920;
    desc.Height = 1080;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferCount = 1;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    desc.Flags = 0u;

    EXPECT_TRUE(UpgradeSwapChainDescForLowLatency(desc));
    EXPECT_EQ(desc.SwapEffect, DXGI_SWAP_EFFECT_FLIP_DISCARD);
    EXPECT_NE((desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT), 0u);
    EXPECT_GE(desc.BufferCount, 2u);

    // Calling again on an already compliant descriptor is a no-op.
    EXPECT_FALSE(UpgradeSwapChainDescForLowLatency(desc));

    DxgiLatencyPacer pacer;
    EXPECT_FALSE(pacer.IsAttached());
    EXPECT_FALSE(pacer.AttachSwapChain(nullptr, 1u));
    EXPECT_TRUE(pacer.WaitForFrameStart(1u));
    pacer.Detach();
    EXPECT_EQ(pacer.GetStats().maxFrameLatency, 1u);
}

TEST(M4TwoClockAndVrsTest, ClosedLoopQualityEscalatesVrsFirstAndRecoversWithHysteresis) {
    ClosedLoopQualityController ctrl(QualityStereoTier::T3_OSR, 1.0f);
    EXPECT_EQ(ctrl.GetDecision().vrsPreset, VrsFoveationPreset::Off);
    EXPECT_EQ(ctrl.GetDecision().stereoTier, QualityStereoTier::T3_OSR);

    ClosedLoopQualityInput overload{};
    overload.frameTimeMs = 10.6; // > 90% of 11.1 ms (9.99 ms)
    overload.targetBudgetMs = 11.1;
    overload.vramUsageBytes = 4ULL << 30;
    overload.vramBudgetBytes = 8ULL << 30;
    overload.vrsTier2Supported = true;
    overload.deltaSeconds = 1.0 / 90.0;
    overload.minRenderScaleFloor = 0.65f;

    for (uint32_t i = 0; i < ClosedLoopQualityController::kWindowFrames; ++i) {
        ctrl.Update(overload);
    }
    auto d1 = ctrl.GetDecision();
    EXPECT_EQ(d1.vrsPreset, VrsFoveationPreset::Mild);
    EXPECT_FLOAT_EQ(d1.renderScale, 1.0f);
    EXPECT_EQ(d1.vramClass, VramTierClass::Mid_6To10GiB);

    // Sustain >5s dwell and fill another 120-frame window to confirm VRS reaches Balanced before scaling down.
    overload.deltaSeconds = 0.06; // 120 * 0.06 = 7.2s > kMinDwellSeconds
    for (uint32_t i = 0; i < ClosedLoopQualityController::kWindowFrames; ++i) {
        ctrl.Update(overload);
    }
    auto d2 = ctrl.GetDecision();
    EXPECT_EQ(d2.vrsPreset, VrsFoveationPreset::Balanced);

    // Sustain calm frames (< 70% budget = 7.77ms) across 4 windows (48s at 0.1s/frame) so
    // transient overload drains from the 120-frame p95 window and hysteresis recovers both
    // renderScale and VRS preset cleanly.
    ClosedLoopQualityInput calm = overload;
    calm.frameTimeMs = 6.8;
    calm.deltaSeconds = 0.1;
    for (uint32_t i = 0; i < 4u * ClosedLoopQualityController::kWindowFrames; ++i) {
        ctrl.Update(calm);
    }
    EXPECT_FLOAT_EQ(ctrl.GetDecision().renderScale, 1.0f);
    EXPECT_LT(static_cast<uint32_t>(ctrl.GetDecision().vrsPreset),
              static_cast<uint32_t>(VrsFoveationPreset::Balanced));
}

TEST(M4TwoClockAndVrsTest, TightVramClassTriggersEightBitLowVramFlag) {
    ClosedLoopQualityController ctrl(QualityStereoTier::T2_AER, 1.0f);
    ClosedLoopQualityInput tight{};
    tight.frameTimeMs = 8.0;
    tight.targetBudgetMs = 11.1;
    tight.vramBudgetBytes = 4ULL << 30;  // < 6 GiB
    tight.vramUsageBytes = 3800ULL << 20; // > 85%
    tight.vrsTier2Supported = false;
    tight.deltaSeconds = 1.0 / 90.0;

    for (uint32_t i = 0; i < ClosedLoopQualityController::kWindowFrames; ++i) {
        ctrl.Update(tight);
    }
    const auto d = ctrl.GetDecision();
    EXPECT_EQ(d.vramClass, VramTierClass::Tight_Under6GiB);
    EXPECT_TRUE(d.vramPressureActive);
    EXPECT_TRUE(d.force8BitLowVram);
}

TEST(M4TwoClockAndVrsTest, Dx12VrsFoveationPatternHasFullRateFoveaAndCoarsePeriphery) {
    std::vector<uint8_t> tiles;
    uint32_t tilesX = 0u;
    uint32_t tilesY = 0u;

    EXPECT_FALSE(BuildFoveatedShadingRatePattern(0u, 1080u, 16u, VrsFoveationPreset::Aggressive, tiles, tilesX, tilesY));
    EXPECT_FALSE(BuildFoveatedShadingRatePattern(1920u, 1080u, 0u, VrsFoveationPreset::Aggressive, tiles, tilesX, tilesY));

    ASSERT_TRUE(BuildFoveatedShadingRatePattern(
        1920u, 1080u, 16u, VrsFoveationPreset::Aggressive, tiles, tilesX, tilesY));
    EXPECT_EQ(tilesX, 120u);
    EXPECT_EQ(tilesY, 68u);
    ASSERT_EQ(tiles.size(), static_cast<size_t>(tilesX) * tilesY);

    const uint8_t centerTile = tiles[(tilesY / 2u) * tilesX + (tilesX / 2u)];
    const uint8_t cornerTile = tiles[0];
    EXPECT_EQ(centerTile, static_cast<uint8_t>(D3D12_SHADING_RATE_1X1));
    EXPECT_GE(cornerTile, static_cast<uint8_t>(D3D12_SHADING_RATE_2X2));

    ASSERT_TRUE(BuildFoveatedShadingRatePattern(
        1920u, 1080u, 16u, VrsFoveationPreset::Off, tiles, tilesX, tilesY));
    EXPECT_EQ(tiles[0], static_cast<uint8_t>(D3D12_SHADING_RATE_1X1));
}

TEST(M4TwoClockAndVrsTest, AswManagerSuppressesSynthesisWhenExternalWarpActive) {
    AswManager asw;
    asw.SetExternalWarpActive(ExternalWarpSource::None, false);
    EXPECT_FALSE(asw.IsSuppressedByExternalWarp());

    asw.SetExternalWarpActive(ExternalWarpSource::OculusAsw, true);
    EXPECT_TRUE(asw.IsSuppressedByExternalWarp());
    EXPECT_FALSE(asw.ShouldSynthesizeFrame(90u));
    EXPECT_NE(std::string(asw.GetStatusString()).find("Suppressed"), std::string::npos);

    asw.SetExternalWarpActive(ExternalWarpSource::OpenXrSpaceWarp, true);
    asw.SetExternalWarpActive(ExternalWarpSource::OculusAsw, false);
    EXPECT_TRUE(asw.IsSuppressedByExternalWarp());
    EXPECT_FALSE(asw.ShouldSynthesizeFrame(90u));

    asw.SetExternalWarpActive(ExternalWarpSource::OpenXrSpaceWarp, false);
    EXPECT_FALSE(asw.IsSuppressedByExternalWarp());
}

TEST(M4TwoClockAndVrsTest, OpenXrProjectionViewChainsDepthAndSpaceWarpCleanly) {
    XrCompositionLayerProjectionView views[2]{};
    views[0].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    views[1].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;

    OpenXRFrameSubmitter::DepthLayerSubmissionConfig depthCfg{};
    OpenXRFrameSubmitter::SpaceWarpLayerSubmissionConfig swCfg{};
    XrCompositionLayerDepthInfoKHR depthStorage[2]{};
    XrCompositionLayerSpaceWarpInfoFB swStorage[2]{};

    // Disabled configs keep clean null chains.
    EXPECT_EQ(OpenXRFrameSubmitter::BuildProjectionViewNextChains(
                  views, depthCfg, swCfg, depthStorage, swStorage),
              0u);
    EXPECT_EQ(views[0].next, nullptr);

    depthCfg.enabled = true;
    depthCfg.leftDepthSwapchain = reinterpret_cast<XrSwapchain>(0x101);
    depthCfg.rightDepthSwapchain = reinterpret_cast<XrSwapchain>(0x102);
    depthCfg.width = 1600;
    depthCfg.height = 1600;
    depthCfg.minDepth = 0.0f;
    depthCfg.maxDepth = 1.0f;
    depthCfg.nearZ = 0.1f;
    depthCfg.farZ = 1000.0f;

    swCfg.enabled = true;
    swCfg.leftMotionSwapchain = reinterpret_cast<XrSwapchain>(0x201);
    swCfg.rightMotionSwapchain = reinterpret_cast<XrSwapchain>(0x202);
    swCfg.leftDepthSwapchain = depthCfg.leftDepthSwapchain;
    swCfg.rightDepthSwapchain = depthCfg.rightDepthSwapchain;
    swCfg.width = 1600;
    swCfg.height = 1600;
    swCfg.minDepth = 0.0f;
    swCfg.maxDepth = 1.0f;
    swCfg.nearZ = 0.1f;
    swCfg.farZ = 1000.0f;

    const uint32_t chained = OpenXRFrameSubmitter::BuildProjectionViewNextChains(
        views, depthCfg, swCfg, depthStorage, swStorage);
    EXPECT_GT(chained, 0u);

    for (int eye = 0; eye < 2; ++eye) {
        bool sawDepth = false;
        bool sawSpaceWarp = false;
        const XrBaseInStructure* cur = static_cast<const XrBaseInStructure*>(views[eye].next);
        int hops = 0;
        while (cur != nullptr && hops < 8) {
            if (cur->type == XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR) {
                sawDepth = true;
            } else if (cur->type == XR_TYPE_COMPOSITION_LAYER_SPACE_WARP_INFO_FB) {
                sawSpaceWarp = true;
            }
            cur = cur->next;
            ++hops;
        }
        EXPECT_TRUE(sawDepth);
        EXPECT_TRUE(sawSpaceWarp);
        EXPECT_EQ(cur, nullptr);
    }
}

} // namespace
