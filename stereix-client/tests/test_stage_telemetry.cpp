#include <gtest/gtest.h>
#include "core/stage_telemetry.h"
#include "core/config_manager.h"

#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>
#include <windows.h>

namespace fs = std::filesystem;

namespace vrinject {
namespace {

class StageTelemetryTest : public ::testing::Test {
protected:
    void SetUp() override {
        const DWORD pid = ::GetCurrentProcessId();
        testDir = fs::temp_directory_path() / ("stereix_stage_telemetry_test_" + std::to_string(pid));
        std::error_code ec;
        fs::remove_all(testDir, ec);
        fs::create_directories(testDir, ec);
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(testDir, ec);
    }

    fs::path testDir;
};

TEST_F(StageTelemetryTest, DisabledByDefault) {
    VRConfig cfg{};
    EXPECT_FALSE(cfg.enableStageTelemetry);
    EXPECT_EQ(ResolveConsentMode(cfg, true), TelemetryConsentMode::Disabled);

    StageTelemetryEvent ev{};
    ev.stage = TelemetryStage::Running;
    ev.buildKey = std::string(64, 'a') + ":123456";

    std::string outJson = "preexisting";
    EXPECT_FALSE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::Disabled, outJson));
    EXPECT_TRUE(outJson.empty());
}

TEST_F(StageTelemetryTest, ConfigManagerRoundTripPreservesEnableStageTelemetry) {
    const fs::path cfgFile = testDir / "vrinject.json";
    {
        std::ofstream ofs(cfgFile);
        ofs << R"({ "ipd": 0.064 })";
    }
    ConfigManager cm;
    ASSERT_TRUE(cm.Load(testDir.string(), testDir.string()));
    EXPECT_FALSE(cm.GetConfig().enableStageTelemetry);

    cm.GetConfigMutable().enableStageTelemetry = true;
    ASSERT_TRUE(cm.Save());

    ConfigManager cmReloaded;
    ASSERT_TRUE(cmReloaded.Load(testDir.string(), testDir.string()));
    EXPECT_TRUE(cmReloaded.GetConfig().enableStageTelemetry);
    EXPECT_EQ(ResolveConsentMode(cmReloaded.GetConfig(), false), TelemetryConsentMode::LocalDiagnosticsOnly);
    EXPECT_EQ(ResolveConsentMode(cmReloaded.GetConfig(), true), TelemetryConsentMode::OptInRemoteStageUpload);
}

TEST_F(StageTelemetryTest, SerializesEnumOnlyAllowlist) {
    StageTelemetryEvent ev{};
    ev.stage = TelemetryStage::Running;
    ev.failureStage = TelemetryFailureStage::None;
    ev.exitClass = TelemetryExitClass::CleanExit;
    ev.stereoTier = TelemetryStereoTier::T2_AER;
    ev.vrsMode = TelemetryVrsMode::Tier2_FFR;
    ev.adapterState = TelemetryAdapterState::Active;
    ev.gpuVendor = TelemetryGpuVendor::Nvidia;
    ev.vramClass = TelemetryVramClass::Tight_Under6GiB;
    ev.openxrRuntime = TelemetryOpenXrRuntime::Oculus;
    ev.sessionDurationSec = 420u;
    ev.buildKey = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:987654";

    std::string outJson;
    ASSERT_TRUE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::OptInRemoteStageUpload, outJson));
    ASSERT_FALSE(outJson.empty());

    const auto parsed = nlohmann::json::parse(outJson);
    const std::set<std::string> expectedKeys = {
        "schemaVersion",
        "consentScope",
        "stage",
        "failureStage",
        "exitClass",
        "stereoTier",
        "vrsMode",
        "adapterState",
        "gpuVendor",
        "vramClass",
        "openxrRuntime",
        "durationBucketSec",
        "buildKey",
    };

    std::set<std::string> actualKeys;
    for (auto it = parsed.begin(); it != parsed.end(); ++it) {
        actualKeys.insert(it.key());
    }
    EXPECT_EQ(actualKeys, expectedKeys);
    EXPECT_EQ(parsed.at("schemaVersion").get<int>(), 1);
    EXPECT_EQ(parsed.at("consentScope").get<std::string>(), "opt_in_remote");
    EXPECT_EQ(parsed.at("stage").get<std::string>(), "running");
    EXPECT_EQ(parsed.at("stereoTier").get<std::string>(), "t2_aer");
    EXPECT_EQ(parsed.at("vrsMode").get<std::string>(), "tier2_ffr");
    EXPECT_EQ(parsed.at("durationBucketSec").get<uint32_t>(), 300u);
    EXPECT_EQ(parsed.at("buildKey").get<std::string>(), ev.buildKey);
}

TEST_F(StageTelemetryTest, RejectsPiiPathsAndMalformedBuildKeys) {
    const std::vector<std::string> forbiddenBuildKeys = {
        R"(C:\Users\alice\game.exe)",
        "alice@example.com",
        std::string(64, 'A') + ":123", // Uppercase hex forbidden
        "--token=secret_value",
        "deadbeef:123",                // Too short
        "../../secret",
        std::string(64, 'a') + ":123\"injected",
        std::string(64, 'a') + ":123\nline2",
        std::string(64, 'a'),          // Missing :size
        std::string(64, 'a') + ":",    // Empty size
    };

    for (const auto& badKey : forbiddenBuildKeys) {
        StageTelemetryEvent ev{};
        ev.stage = TelemetryStage::Error;
        ev.failureStage = TelemetryFailureStage::HardwareFault;
        ev.buildKey = badKey;

        std::string outJson = "should_clear";
        EXPECT_FALSE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::OptInRemoteStageUpload, outJson))
            << "Failed to reject bad buildKey: " << badKey;
        EXPECT_TRUE(outJson.empty());
    }
}

} // namespace
} // namespace vrinject
