#pragma once

#include <dxgi1_4.h>
#include <cstdint>

namespace vrinject {

struct DxgiLatencyPacerStats {
    bool attached = false;
    uint32_t maxFrameLatency = 1;
    uint64_t waitCalls = 0;
    uint64_t waitTimeouts = 0;
    double lastWaitMs = 0.0;
};

// Upgrades swapchain creation parameters for flip-discard low-latency waitable presentation.
// Returns true if the descriptor was modified, false if already compliant.
bool UpgradeSwapChainDescForLowLatency(DXGI_SWAP_CHAIN_DESC1& desc);

// Clamps requested maximum frame latency to safe low-latency range [1, 2].
uint32_t ClampMaxFrameLatency(uint32_t requested);

// Clean-room Flip-Model Waitable Swapchain start-of-frame latency pacer.
// Never retains IDXGISwapChain* across ResizeBuffers (BUG-13 invariant).
class DxgiLatencyPacer {
public:
    DxgiLatencyPacer() = default;
    ~DxgiLatencyPacer();

    DxgiLatencyPacer(const DxgiLatencyPacer&) = delete;
    DxgiLatencyPacer& operator=(const DxgiLatencyPacer&) = delete;

    // Transiently queries IDXGISwapChain2, sets SetMaximumFrameLatency, and stores the
    // waitable handle without keeping a COM reference to the swapchain.
    bool AttachSwapChain(IDXGISwapChain* swapChain, uint32_t maxFrameLatency = 1u);

    // Waits on the DXGI frame latency waitable object at start of frame.
    // Returns true if signaled (or nothing attached), false on timeout.
    bool WaitForFrameStart(uint32_t timeoutMs = 16u);

    // Releases waitable handle cleanly on swapchain teardown or resize.
    void Detach();

    bool IsAttached() const { return m_waitableHandle != nullptr; }
    DxgiLatencyPacerStats GetStats() const { return m_stats; }

private:
    void* m_waitableHandle = nullptr;
    DxgiLatencyPacerStats m_stats{};
};

} // namespace vrinject
