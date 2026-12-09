#pragma once
// DX12GpuProfiler — Hardware GPU timestamp profiler for Stereix DX12 compute/copy passes.
// Uses ring-buffered ID3D12QueryHeap + readback buffer so readbacks occur only after
// that slot's fence completes (zero GPU stalls, ZERO singletons).

#include <d3d12.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>

namespace vrinject {

class DX12GpuProfiler {
public:
    static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;

    DX12GpuProfiler() = default;
    ~DX12GpuProfiler();

    bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue);
    void Shutdown();

    void BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameSlot);
    void EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameSlot);

    // Call ONLY after frameSlot's GPU fence has completed!
    float ReadCompletedPassMs(uint32_t frameSlot);
    float GetLastPassMs() const { return m_smoothedPassMs.load(std::memory_order_relaxed); }

private:
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_queryHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_readbackBuffer;
    uint64_t m_timestampFrequency = 0;
    bool m_slotHasPendingQuery[MAX_FRAMES_IN_FLIGHT] = {false, false, false};
    std::atomic<float> m_smoothedPassMs{0.0f};
};

} // namespace vrinject
