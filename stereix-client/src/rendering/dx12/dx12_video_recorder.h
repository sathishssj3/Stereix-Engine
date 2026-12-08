#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vrinject {

class DX12FenceManager;

// Zero-VRAM, non-blocking DX12 -> Windows Media Foundation H.264 MP4 recorder.
// - Activated/stopped via Ctrl+F11 (toggles ConfigManager video capture state).
// - Uses 3 system-RAM D3D12_HEAP_TYPE_READBACK buffers (0 MB dedicated GPU VRAM),
//   allocated lazily on Start() and freed immediately on Stop().
// - Render thread NEVER blocks on GPU fences or touches pixel data; a dedicated
//   background worker thread maps completed readback slots, applies a 64 KB
//   FP16->sRGB8 LUT + 2x2 box downscale, and encodes hardware H.264 via IMFSinkWriter.
class DX12VideoRecorder {
public:
    static constexpr uint32_t kMaxOutputDim = 1280u;
    static constexpr uint32_t kTargetFps = 30u;
    static constexpr uint32_t kBitrateBps = 14000000u; // 14 Mbps crisp combat & foliage
    static constexpr uint32_t kMaxDurationSec = 180u;  // 3-minute safety cap
    static constexpr size_t   kSlotCount = 3u;

    DX12VideoRecorder() = default;
    ~DX12VideoRecorder();

    DX12VideoRecorder(const DX12VideoRecorder&) = delete;
    DX12VideoRecorder& operator=(const DX12VideoRecorder&) = delete;

    // Computes aspect-preserving output dimensions (capped to kMaxOutputDim, multiple of 16).
    static void ComputeOutputDims(uint32_t srcW, uint32_t srcH, uint32_t& outW, uint32_t& outH);

    // Standalone synchronous encoder helper for unit testing Media Foundation H.264 output
    // without requiring a live D3D12 device.
    static bool EncodeSyntheticBgraMp4ForTest(
        const std::string& outputPath,
        uint32_t width,
        uint32_t height,
        uint32_t frameCount,
        uint32_t fps = kTargetFps);

    // Polls completed GPU readback fences and hands finished slots to the background encoder.
    // Non-blocking: safe to call every frame on the render thread.
    void PollCompletedCopies(DX12FenceManager* fenceManager);

    // Starts a new recording session (if not already active) and records a non-blocking
    // CopyTextureRegion from srcEye (must already be in D3D12_RESOURCE_STATE_COPY_SOURCE).
    // Returns the slot index (>= 0) if a copy was queued on cmdList (caller must later call
    // MarkSlotSubmitted(slotIdx, signaledFenceValue)), or -1 if skipped/throttled.
    int RecordEyeCopyIfDue(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12Resource* srcEye,
        bool eyeIsLinear,
        const std::string& outputDir,
        bool& outAutoStopped);

    // Associates the GPU fence signaled for the command list with the slot returned by RecordEyeCopyIfDue.
    void MarkSlotSubmitted(int slotIndex, uint64_t fenceValue);

    // Aborts a prepared slot if ExecuteCommandLists failed before signaling a fence.
    void CancelPendingSlot(int slotIndex);

    // Finalizes the MP4 file cleanly, joins the encoder thread, and frees all readback buffers.
    void Stop(DX12FenceManager* fenceManager = nullptr, bool playAudioCue = true);

    bool IsRecording() const { return m_active.load(std::memory_order_acquire); }
    std::string GetLastOutputPath() const;

private:
    enum class SlotState : uint8_t {
        Free = 0,
        RecordingCmd,
        GpuInFlight,
        QueuedForEncode,
        Encoding
    };

    struct ReadbackSlot {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 totalBytes = 0;
        uint64_t fenceValue = 0;
        int64_t captureTimeUs = 0;
        SlotState state = SlotState::Free;
    };

    bool StartLocked(
        ID3D12Device* device,
        uint32_t srcW,
        uint32_t srcH,
        DXGI_FORMAT srcFmt,
        bool eyeIsLinear,
        const std::string& outputDir);

    void EncoderThreadMain();
    void ConvertSlotToBgra(const ReadbackSlot& slot, std::vector<uint8_t>& outBgra) const;

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::atomic<bool> m_active{false};
    bool m_stopRequested = false;
    bool m_encoderInitFailed = false;

    std::string m_outputPath;
    uint32_t m_srcWidth = 0;
    uint32_t m_srcHeight = 0;
    DXGI_FORMAT m_srcFormat = DXGI_FORMAT_UNKNOWN;
    bool m_eyeIsLinear = true;
    uint32_t m_outWidth = 0;
    uint32_t m_outHeight = 0;

    std::chrono::steady_clock::time_point m_startClock{};
    std::chrono::steady_clock::time_point m_lastCaptureClock{};
    bool m_hasCapturedAnyFrame = false;

    ReadbackSlot m_slots[kSlotCount];
    std::deque<int> m_encodeQueue;
    std::thread m_encoderThread;

    uint64_t m_framesEncoded = 0;
    uint64_t m_framesDropped = 0;
};

} // namespace vrinject
