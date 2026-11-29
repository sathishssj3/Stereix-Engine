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

bool Initialize();
void Shutdown();
FrameResourcesDX12 GetCurrentFrame();
void SetOnFrameCallback(OnFrameCallbackDX12 callback);
void OnPresent(IDXGISwapChain* pSwapChain);

// Query command-list-deferred, per-subresource DX12 resource state observed on ExecuteCommandLists.
// Returns false when state is unknown, mid-split-barrier, or touched by Enhanced Barriers.
bool TryGetTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState);
FrameDrawTelemetry ConsumeFrameDrawTelemetry();
void ResetBarrierTracking();


} // namespace DX12Hook
} // namespace vrinject
