#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
#include <functional>

namespace vrinject {
namespace DX12Hook {

struct FrameResourcesDX12 {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* commandQueue = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    UINT width = 0;
    UINT height = 0;
    bool valid = false;
};

typedef std::function<void(const FrameResourcesDX12&)> OnFrameCallbackDX12;

struct FrameDrawTelemetry {
    uint32_t drawIndexedCount = 0;
    uint32_t depthClearCount = 0;
    bool enhancedBarriersObserved = false;
};

struct CbvObservationStats {
    uint64_t mapCalls = 0;
    uint64_t mapTracked = 0;
    uint64_t mapSkippedReadback = 0;
    uint64_t mapSkippedSize = 0;
    uint64_t unmapCalls = 0;
    uint64_t unmapDirect = 0;
    uint64_t unmapRange = 0;
    uint64_t unmapMissed = 0;
    uint64_t rootCbvCalls = 0;
    uint64_t rootCbvMatched = 0;
    uint64_t rootCbvUnmatched = 0;
    uint64_t rootCbvSmallRem = 0;
};

bool Initialize();
void Shutdown();
FrameResourcesDX12 GetCurrentFrame();
void SetOnFrameCallback(OnFrameCallbackDX12 callback);
void OnPresent(IDXGISwapChain* pSwapChain);

// Query command-list-deferred, per-subresource DX12 resource state observed on ExecuteCommandLists.
// Returns false when state is unknown, mid-split-barrier, or touched by Enhanced Barriers.
bool TryGetTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState);
FrameDrawTelemetry ConsumeFrameDrawTelemetry();
CbvObservationStats GetCbvObservationStats();
void ResetBarrierTracking();


} // namespace DX12Hook
} // namespace vrinject
