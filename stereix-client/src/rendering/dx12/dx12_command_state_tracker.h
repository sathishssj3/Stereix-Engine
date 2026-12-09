#pragma once
// DX12CommandStateTracker — Command-list-deferred, per-subresource, per-queue DX12 barrier tracker.
//
// Why this exists:
//   Modern DX12 engines (including Capcom RE Engine) record command lists in parallel on worker
//   threads and may submit them in a different order than recording, use BEGIN_ONLY / END_ONLY
//   split barriers, transition individual subresources, or use Enhanced Barriers (ID3D12GraphicsCommandList7).
//   Blindly assuming D3D12_RESOURCE_STATE_DEPTH_WRITE at Present causes DXGI_ERROR_DEVICE_REMOVED /
//   0x887A002B. This tracker records barriers per CL, commits them strictly on ExecuteCommandLists,
//   and returns false from TryGetKnownState() whenever a resource is unknown, mid-split-barrier,
//   or touched by Enhanced Barriers so the stereo renderer never issues an illegal barrier.

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace vrinject {

struct DX12CommandStateTrackerStats {
    uint64_t recordedBarriers = 0;
    uint64_t committedBarriers = 0;
    uint64_t splitBarriersObserved = 0;
    uint64_t enhancedBarriersObserved = 0;
    uint64_t aliasingBarriersObserved = 0;
    size_t trackedResources = 0;
};

enum class DX12TrackedStateStatus : uint32_t {
    Known = 0,
    NotTracked = 1,
    SplitBarrierInFlight = 2,
    EnhancedBarrierTainted = 3
};

class DX12CommandStateTracker {
public:
    DX12CommandStateTracker() = default;
    ~DX12CommandStateTracker() = default;

    // Called from hooked ID3D12GraphicsCommandList::ResourceBarrier
    void RecordResourceBarriers(
        ID3D12GraphicsCommandList* cmdList,
        UINT numBarriers,
        const D3D12_RESOURCE_BARRIER* barriers);

    // Called from hooked ID3D12GraphicsCommandList::Reset (discards unsubmitted recordings)
    void RecordCommandListReset(ID3D12GraphicsCommandList* cmdList);

    // Called from hooked ID3D12CommandQueue::ExecuteCommandLists (commits in GPU submission order)
    void CommitCommandLists(
        D3D12_COMMAND_LIST_TYPE queueType,
        UINT numCommandLists,
        ID3D12CommandList* const* cmdLists);

    // Called when ID3D12GraphicsCommandList7::Barrier is observed on a resource
    void MarkResourceEnhancedBarriersUsed(ID3D12Resource* resource);
    void RecordEnhancedBarrierActivity();

    // Purges state & pending transitions when a resource's COM refcount hits 0
    void OnResourceReleased(ID3D12Resource* resource);

    // Returns true ONLY when the exact legacy state of (resource, subresource) is known and safe
    // to transition (NOT mid-split-barrier, NOT enhanced-barrier-tainted).
    bool TryGetKnownState(
        ID3D12Resource* resource,
        UINT subresource,
        D3D12_RESOURCE_STATES& outState) const;

    // Diagnostic variant returning the exact reason a resource state is known or unavailable.
    DX12TrackedStateStatus QueryKnownState(
        ID3D12Resource* resource,
        UINT subresource,
        D3D12_RESOURCE_STATES& outState) const;

    // Clears all state cleanly on swapchain resize / device reset / shutdown
    void Clear();

    DX12CommandStateTrackerStats GetStats() const;

private:
    struct PendingTransition {
        ID3D12Resource* resource = nullptr;
        ID3D12Resource* aliasingAfter = nullptr;
        UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        D3D12_RESOURCE_STATES stateBefore = D3D12_RESOURCE_STATE_COMMON;
        D3D12_RESOURCE_STATES stateAfter = D3D12_RESOURCE_STATE_COMMON;
        D3D12_RESOURCE_BARRIER_FLAGS flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        bool isAliasing = false;
    };

    struct SubresourceTrack {
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        D3D12_RESOURCE_STATES pendingSplitAfter = D3D12_RESOURCE_STATE_COMMON;
        bool known = false;
        bool inSplitBarrier = false;
    };

    struct ResourceTrack {
        SubresourceTrack allSubresources{};
        std::unordered_map<UINT, SubresourceTrack> perSubresource;
        bool enhancedBarriersTainted = false;
        D3D12_COMMAND_LIST_TYPE lastQueueType = D3D12_COMMAND_LIST_TYPE_DIRECT;
    };

    void ApplyTransitionLocked(const PendingTransition& tr, D3D12_COMMAND_LIST_TYPE queueType);

    static constexpr size_t kMaxTrackedResources = 8192;
    static constexpr size_t kMaxPendingCmdLists = 2048;

    mutable std::mutex m_mutex;
    std::unordered_map<ID3D12GraphicsCommandList*, std::vector<PendingTransition>> m_pendingByCmdList;
    std::unordered_map<ID3D12Resource*, ResourceTrack> m_committedResources;

    uint64_t m_recordedBarriers = 0;
    uint64_t m_committedBarriers = 0;
    uint64_t m_splitBarriersObserved = 0;
    uint64_t m_enhancedBarriersObserved = 0;
    uint64_t m_aliasingBarriersObserved = 0;
};

// Pure rendering-layer bridge (hooks push into this; rendering reads from it — zero rendering->hooks dependency, zero singletons)
namespace DX12BarrierBridge {
struct FrameDrawTelemetry {
    uint32_t drawIndexedCount = 0;
    uint32_t depthClearCount = 0;
    bool enhancedBarriersObserved = false;
};

using DX12ResourceReleaseFn = ULONG(__stdcall*)(ID3D12Resource*);

void RecordResourceBarriers(ID3D12GraphicsCommandList* cmdList, UINT numBarriers, const D3D12_RESOURCE_BARRIER* barriers);
void RecordCommandListReset(ID3D12GraphicsCommandList* cmdList);
void CommitCommandLists(D3D12_COMMAND_LIST_TYPE queueType, UINT numCommandLists, ID3D12CommandList* const* cmdLists);
void MarkResourceEnhancedBarriersUsed(ID3D12Resource* resource);
void RecordEnhancedBarrierActivity();
void Clear();
void SetResourceReleaseHookActive(bool active);
bool IsResourceReleaseHookActive();
void TrackLiveResource(ID3D12Resource* resource);
ULONG InterceptResourceRelease(ID3D12Resource* resource, DX12ResourceReleaseFn origRelease, bool& outDestroyedTracked);
void OnResourceReleased(ID3D12Resource* resource);
bool SafeRetainTrackedResource(ID3D12Resource* resource, Microsoft::WRL::ComPtr<ID3D12Resource>& outRetained);
bool TryGetTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState);
DX12TrackedStateStatus QueryTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState);
DX12CommandStateTrackerStats GetStats();
const char* StatusName(DX12TrackedStateStatus status);
void RecordDrawIndexed();
void RecordDepthClear();
FrameDrawTelemetry ConsumeFrameDrawTelemetry();
} // namespace DX12BarrierBridge

} // namespace vrinject
