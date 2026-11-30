#include <gtest/gtest.h>
#include "heuristics/depth_lock_manager.h"
#include "heuristics/depth_candidate_collector.h"
#include "core/subsystem_context.h"
#include "core/logger.h"

using namespace vrinject;

class TestLogger : public vrinject::ILogger {
public:
    void Init(const std::string& logPath) override {}
    void Log(vrinject::ILogger::Level level, const char* file, int line, const char* fmt, ...) override {}
    void Shutdown() override {}
};

class DepthLockTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::cout << "SetUp started\n";
        auto config = std::make_shared<ConfigManager>();
        std::cout << "Created config\n";
        auto logger = std::make_shared<TestLogger>();
        std::cout << "Created logger\n";
        SubsystemContext::Get().Initialize(logger, config);
        std::cout << "Initialized SubsystemContext\n";
    }
    
    void TearDown() override {
        SubsystemContext::Get().Shutdown();
    }
};

TEST_F(DepthLockTest, StateMachineWorks) {
    std::cout << "Starting test" << std::endl;
    DepthLockManager& manager = *SubsystemContext::Get().GetDepthLockManager();
    std::cout << "Got manager" << std::endl;
    manager.OnDeviceLost(); // Reset
    std::cout << "OnDeviceLost done" << std::endl;
    
    EXPECT_EQ(manager.GetState(), DepthLockState::LOST);
    
    // Simulate candidate
    void* dummyPtr = (void*)0x1234;
    SubsystemContext::Get().GetDepthCandidateCollector()->OnDepthSurfaceCreated(dummyPtr, 1920, 1080, 40, 1, 1, 1, 1); // DXGI_FORMAT_D32_FLOAT = 40
    SubsystemContext::Get().GetDepthCandidateCollector()->OnOMSetRenderTargets(dummyPtr);
    SubsystemContext::Get().GetDepthCandidateCollector()->OnClearDepthStencilView(dummyPtr, 1.0f);
    std::cout << "Collector setup done" << std::endl;
    
    for (int i = 0; i < 5; ++i) {
        std::cout << "Frame " << i << std::endl;
        manager.OnFrameEnd(i, 1, 1, 1920, 1080);
        if (i == 0) {
            EXPECT_EQ(manager.GetState(), DepthLockState::VERIFYING);
        }
    }
    
    EXPECT_EQ(manager.GetState(), DepthLockState::LOCKED);
    EXPECT_EQ(manager.GetSnapshot().convention, DepthConvention::Standard);
}

TEST_F(DepthLockTest, CollectorPrunesInactiveCandidatesWithoutDroppingActive) {
    auto* collector = SubsystemContext::Get().GetDepthCandidateCollector();
    collector->Clear();

    GraphicsResourceIdentity activeId{};
    activeId.backend = GraphicsBackend::DX12;
    activeId.nativeHandle = reinterpret_cast<void*>(0xAAAA);
    activeId.width = 640;
    activeId.height = 360;
    activeId.format = 20;
    activeId.arraySize = 1;
    activeId.epoch.resourceGeneration = 1;

    GraphicsResourceIdentity staleId{};
    staleId.backend = GraphicsBackend::DX12;
    staleId.nativeHandle = reinterpret_cast<void*>(0xBBBB);
    staleId.width = 768;
    staleId.height = 768;
    staleId.format = 40;
    staleId.arraySize = 4;
    staleId.epoch.resourceGeneration = 2;

    collector->OnOMSetRenderTargets(staleId);
    collector->OnOMSetRenderTargets(activeId);
    collector->OnFrameEnd(1);

    for (uint64_t f = 2; f <= 40; ++f) {
        collector->OnOMSetRenderTargets(activeId);
        collector->OnFrameEnd(f);
    }

    auto snap = collector->GetCandidatesSnapshot();
    ASSERT_EQ(snap.size(), 1u);
    EXPECT_EQ(snap[0].identity.nativeHandle, activeId.nativeHandle);
}

TEST_F(DepthLockTest, ReleasingLockedDepthSurfaceTransitionsToLostAndPurgesCollector) {
    DepthLockManager& manager = *SubsystemContext::Get().GetDepthLockManager();
    auto* collector = SubsystemContext::Get().GetDepthCandidateCollector();
    manager.OnDeviceLost();
    collector->Clear();

    void* trackedPtr = reinterpret_cast<void*>(0x2468);
    void* unrelatedPtr = reinterpret_cast<void*>(0x1357);
    collector->OnDepthSurfaceCreated(trackedPtr, 428, 240, 55, 1, 1, 1, 1);
    collector->OnOMSetRenderTargets(trackedPtr);
    collector->OnClearDepthStencilView(trackedPtr, 1.0f);

    for (uint64_t f = 0; f < 5; ++f) {
        manager.OnFrameEnd(f, 1, 1, 1920, 1080);
    }
    ASSERT_EQ(manager.GetState(), DepthLockState::LOCKED);
    ASSERT_TRUE(manager.GetSnapshot().IsValid());

    // Unrelated resource release must preserve current depth lock
    manager.OnDepthSurfaceReleased(unrelatedPtr);
    EXPECT_EQ(manager.GetState(), DepthLockState::LOCKED);

    // Releasing the locked depth surface must immediately purge collector & drop lock
    collector->OnDepthSurfaceReleased(trackedPtr);
    manager.OnDepthSurfaceReleased(trackedPtr);
    EXPECT_EQ(manager.GetState(), DepthLockState::LOST);
    EXPECT_FALSE(manager.GetSnapshot().IsValid());

    auto snap = collector->GetCandidatesSnapshot();
    for (const auto& candidate : snap) {
        EXPECT_NE(candidate.identity.nativeHandle, trackedPtr);
    }
}
