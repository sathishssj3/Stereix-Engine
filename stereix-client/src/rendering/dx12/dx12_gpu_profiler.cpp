#include "rendering/dx12/dx12_gpu_profiler.h"
#include "core/logger.h"

namespace vrinject {

DX12GpuProfiler::~DX12GpuProfiler() {
    Shutdown();
}

bool DX12GpuProfiler::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue) {
    Shutdown();
    if (!device || !queue) return false;

    if (FAILED(queue->GetTimestampFrequency(&m_timestampFrequency)) || m_timestampFrequency == 0) {
        return false;
    }

    D3D12_QUERY_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    heapDesc.Count = MAX_FRAMES_IN_FLIGHT * 2;
    heapDesc.NodeMask = 0;
    if (FAILED(device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&m_queryHeap)))) {
        return false;
    }

    D3D12_HEAP_PROPERTIES heapProps{};
    heapProps.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC bufDesc{};
    bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufDesc.Width = static_cast<UINT64>(MAX_FRAMES_IN_FLIGHT) * 2u * sizeof(uint64_t);
    bufDesc.Height = 1;
    bufDesc.DepthOrArraySize = 1;
    bufDesc.MipLevels = 1;
    bufDesc.Format = DXGI_FORMAT_UNKNOWN;
    bufDesc.SampleDesc.Count = 1;
    bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    bufDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

    if (FAILED(device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &bufDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&m_readbackBuffer)))) {
        m_queryHeap.Reset();
        return false;
    }
    m_readbackBuffer->SetName(L"Stereix_GpuTimestampReadback");
    return true;
}

void DX12GpuProfiler::Shutdown() {
    m_readbackBuffer.Reset();
    m_queryHeap.Reset();
    m_timestampFrequency = 0;
    for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        m_slotHasPendingQuery[i] = false;
    }
    m_smoothedPassMs.store(0.0f, std::memory_order_relaxed);
}

void DX12GpuProfiler::BeginPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameSlot) {
    if (!cmdList || !m_queryHeap || m_timestampFrequency == 0) return;
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    cmdList->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2u);
}

void DX12GpuProfiler::EndPass(ID3D12GraphicsCommandList* cmdList, uint32_t frameSlot) {
    if (!cmdList || !m_queryHeap || !m_readbackBuffer || m_timestampFrequency == 0) return;
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    const uint32_t startIdx = slot * 2u;
    cmdList->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, startIdx + 1u);
    cmdList->ResolveQueryData(
        m_queryHeap.Get(),
        D3D12_QUERY_TYPE_TIMESTAMP,
        startIdx,
        2u,
        m_readbackBuffer.Get(),
        static_cast<UINT64>(startIdx) * sizeof(uint64_t));
    m_slotHasPendingQuery[slot] = true;
}

float DX12GpuProfiler::ReadCompletedPassMs(uint32_t frameSlot) {
    if (!m_readbackBuffer || m_timestampFrequency == 0) return m_smoothedPassMs.load(std::memory_order_relaxed);
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    if (!m_slotHasPendingQuery[slot]) return m_smoothedPassMs.load(std::memory_order_relaxed);

    const SIZE_T offsetBytes = static_cast<SIZE_T>(slot * 2u) * sizeof(uint64_t);
    D3D12_RANGE readRange{ offsetBytes, offsetBytes + 2u * sizeof(uint64_t) };
    void* mapped = nullptr;
    if (SUCCEEDED(m_readbackBuffer->Map(0, &readRange, &mapped)) && mapped) {
        const auto* timestamps = reinterpret_cast<const uint64_t*>(static_cast<const uint8_t*>(mapped) + offsetBytes);
        const uint64_t t0 = timestamps[0];
        const uint64_t t1 = timestamps[1];
        D3D12_RANGE writeRange{ 0, 0 };
        m_readbackBuffer->Unmap(0, &writeRange);
        m_slotHasPendingQuery[slot] = false;

        if (t1 >= t0) {
            const float sampleMs = static_cast<float>(static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(m_timestampFrequency));
            if (sampleMs >= 0.0f && sampleMs < 250.0f) {
                const float prev = m_smoothedPassMs.load(std::memory_order_relaxed);
                const float ema = (prev <= 0.001f) ? sampleMs : (prev * 0.85f + sampleMs * 0.15f);
                m_smoothedPassMs.store(ema, std::memory_order_relaxed);
                return ema;
            }
        }
    }
    return m_smoothedPassMs.load(std::memory_order_relaxed);
}

} // namespace vrinject
