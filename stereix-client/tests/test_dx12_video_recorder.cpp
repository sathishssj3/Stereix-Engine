#include <gtest/gtest.h>
#include "rendering/dx12/dx12_video_recorder.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <vector>

namespace vrinject {
namespace {

TEST(DX12VideoRecorderTest, ComputeOutputDimsPreservesAspectAndAligns16) {
    uint32_t w = 0, h = 0;

    // Meta Quest 2 eye (1824x1872) -> 1248x1280 (multiple of 16, aspect ~0.975)
    DX12VideoRecorder::ComputeOutputDims(1824u, 1872u, w, h);
    EXPECT_EQ(w % 16u, 0u);
    EXPECT_EQ(h % 16u, 0u);
    EXPECT_LE(w, DX12VideoRecorder::kMaxOutputDim);
    EXPECT_LE(h, DX12VideoRecorder::kMaxOutputDim);
    EXPECT_NEAR(static_cast<double>(w) / h, 1824.0 / 1872.0, 0.02);

    // 16:9 widescreen (1920x1080) -> 1280x720
    DX12VideoRecorder::ComputeOutputDims(1920u, 1080u, w, h);
    EXPECT_EQ(w, 1280u);
    EXPECT_EQ(h, 720u);

    // SteamVR Null Driver (1800x2000) -> 1152x1280
    DX12VideoRecorder::ComputeOutputDims(1800u, 2000u, w, h);
    EXPECT_EQ(w % 16u, 0u);
    EXPECT_EQ(h, 1280u);
    EXPECT_NEAR(static_cast<double>(w) / h, 1800.0 / 2000.0, 0.02);
}

TEST(DX12VideoRecorderTest, EncodesValidPlayableH264Mp4ViaMediaFoundation) {
    char tempDir[MAX_PATH] = {};
    ASSERT_GT(GetTempPathA(MAX_PATH, tempDir), 0u);
    const std::string outPath = std::string(tempDir) + "stereix_test_vr_capture.mp4";
    std::error_code ec;
    std::filesystem::remove(outPath, ec);

    ASSERT_TRUE(DX12VideoRecorder::EncodeSyntheticBgraMp4ForTest(outPath, 320u, 240u, 15u, 30u));
    ASSERT_TRUE(std::filesystem::exists(outPath));
    const auto fileSize = std::filesystem::file_size(outPath);
    EXPECT_GT(fileSize, 4096u);

    // Verify ISO BMFF / MP4 'ftyp' header at byte offset 4
    std::ifstream ifs(outPath, std::ios::binary);
    ASSERT_TRUE(ifs.is_open());
    char hdr[12] = {};
    ifs.read(hdr, sizeof(hdr));
    EXPECT_EQ(std::string(hdr + 4, 4), "ftyp");
    ifs.close();

    std::filesystem::remove(outPath, ec);
}

} // namespace
} // namespace vrinject
