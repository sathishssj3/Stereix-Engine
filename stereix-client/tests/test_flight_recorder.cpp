#include <gtest/gtest.h>
#include "core/flight_recorder.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <windows.h>

namespace fs = std::filesystem;

namespace vrinject {
namespace {

class FlightRecorderTest : public ::testing::Test {
protected:
    void SetUp() override {
        const DWORD pid = ::GetCurrentProcessId();
        testDir = fs::temp_directory_path() / ("stereix_flight_recorder_test_" + std::to_string(pid));
        std::error_code ec;
        fs::remove_all(testDir, ec);
        fs::create_directories(testDir, ec);
        mmfPath = testDir / "flight_test.mmf";
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(testDir, ec);
    }

    fs::path testDir;
    fs::path mmfPath;
};

TEST_F(FlightRecorderTest, StaticLayoutMatchesContract) {
    EXPECT_EQ(sizeof(FlightRecorderRecord), 128u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, magic), 0u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, version), 4u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, pid), 8u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, cleanDetach), 12u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, processCreateTime100ns), 16u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, lastStage), 24u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, failureStage), 28u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, stereoTier), 32u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, adapterState), 36u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, activeFeaturesMask), 40u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, lastHardwareExceptionCode), 48u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, lastDeviceRemovedHr), 52u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, lastFramePoseId), 56u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, updatedAtUtcMs), 64u);
    EXPECT_EQ(offsetof(FlightRecorderRecord, sequence), 72u);
}

TEST_F(FlightRecorderTest, CrashRecoveryPreservesLastStageAndFault) {
    constexpr uint32_t kFakePid = 42424u;
    constexpr uint64_t kFakeCreateTime = 133800000000000000ULL;
    constexpr uint64_t kFeatureMask = kFeatureLayer2Adapter | kFeatureNeuralInpainter | kFeatureHandInteraction;
    constexpr uint32_t kAccessViolation = 0xC0000005u;
    constexpr int32_t kDeviceRemovedHr = static_cast<int32_t>(0x887A0005L);

    {
        FlightRecorder recorder;
        ASSERT_TRUE(recorder.Open(mmfPath.wstring(), kFakePid, kFakeCreateTime));
        recorder.SetActiveFeaturesMask(kFeatureMask);
        recorder.SetStereoTier(3u);
        recorder.SetAdapterState(2u);
        recorder.SetLastFramePoseId(9912ULL);
        recorder.RecordStage(FlightStage::HooksInstalling);
        recorder.RecordFailure(FlightStage::VehHardwareFault, kAccessViolation, kDeviceRemovedHr);
        // Simulate abrupt exit without calling MarkCleanDetach().
    }

    FlightRecorderRecord recovered{};
    ASSERT_TRUE(FlightRecorder::ReadFromFile(mmfPath.wstring(), recovered));
    EXPECT_EQ(recovered.magic, kFlightRecorderMagic);
    EXPECT_EQ(recovered.version, kFlightRecorderVersion);
    EXPECT_EQ(recovered.pid, kFakePid);
    EXPECT_EQ(recovered.processCreateTime100ns, kFakeCreateTime);
    EXPECT_EQ(recovered.cleanDetach, 0u);
    EXPECT_EQ(recovered.lastStage, static_cast<uint32_t>(FlightStage::HooksInstalling));
    EXPECT_EQ(recovered.failureStage, static_cast<uint32_t>(FlightStage::VehHardwareFault));
    EXPECT_EQ(recovered.stereoTier, 3u);
    EXPECT_EQ(recovered.adapterState, 2u);
    EXPECT_EQ(recovered.activeFeaturesMask, kFeatureMask);
    EXPECT_EQ(recovered.lastHardwareExceptionCode, kAccessViolation);
    EXPECT_EQ(recovered.lastDeviceRemovedHr, kDeviceRemovedHr);
    EXPECT_EQ(recovered.lastFramePoseId, 9912ULL);
    EXPECT_GT(recovered.updatedAtUtcMs, 0ULL);
    EXPECT_GE(recovered.sequence, 5u);
}

TEST_F(FlightRecorderTest, CleanDetachMarksSessionClean) {
    {
        FlightRecorder recorder;
        ASSERT_TRUE(recorder.Open(mmfPath.wstring(), 7777u, 123456789ULL));
        recorder.RecordStage(FlightStage::Running);
        recorder.MarkCleanDetach(true);
        recorder.Close();
    }

    FlightRecorderRecord recovered{};
    ASSERT_TRUE(FlightRecorder::ReadFromFile(mmfPath.wstring(), recovered));
    EXPECT_EQ(recovered.cleanDetach, 1u);
    EXPECT_EQ(recovered.lastStage, static_cast<uint32_t>(FlightStage::TeardownComplete));
    EXPECT_EQ(recovered.failureStage, static_cast<uint32_t>(FlightStage::None));
    EXPECT_EQ(recovered.lastHardwareExceptionCode, 0u);
}

TEST_F(FlightRecorderTest, RejectsCorruptOrTruncatedFile) {
    FlightRecorderRecord out{};
    EXPECT_FALSE(FlightRecorder::ReadFromFile((testDir / "does_not_exist.mmf").wstring(), out));

    {
        std::ofstream trunc(mmfPath, std::ios::binary);
        const uint32_t magic = kFlightRecorderMagic;
        trunc.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    }
    EXPECT_FALSE(FlightRecorder::ReadFromFile(mmfPath.wstring(), out));

    {
        std::ofstream badMagic(mmfPath, std::ios::binary);
        FlightRecorderRecord bad{};
        bad.magic = 0xDEADBEEFu;
        bad.version = kFlightRecorderVersion;
        badMagic.write(reinterpret_cast<const char*>(&bad), sizeof(bad));
    }
    EXPECT_FALSE(FlightRecorder::ReadFromFile(mmfPath.wstring(), out));
}

} // namespace
} // namespace vrinject
