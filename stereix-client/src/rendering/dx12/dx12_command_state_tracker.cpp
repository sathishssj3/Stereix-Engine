#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include <array>
#include <atomic>
#include <unordered_set>

namespace vrinject {

namespace {

struct TrackedResourceLifetime {
    static constexpr size_t kBloomWords = 1024; // 65,536 bits
    std::array<std::atomic<uint64_t>, kBloomWords> bloom{};
    std::atomic<bool> releaseHookActive{ false };
    std::recursive_mutex mutex;
    std::unordered_set<ID3D12Resource*> liveSet;

    static void HashBits(const void* ptr, uint32_t& idxA, uint64_t& maskA, uint32_t& idxB, uint64_t& maskB) {
        uint64_t x = reinterpret_cast<uintptr_t>(ptr);
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);
        const uint32_t bitA = static_cast<uint32_t>(x & 0xFFFFu);
        const uint32_t bitB = static_cast<uint32_t>((x >> 16) & 0xFFFFu);
        idxA = bitA >> 6;
        maskA = 1ULL << (bitA & 63u);
        idxB = bitB >> 6;
        maskB = 1ULL << (bitB & 63u);
    }

    bool MightContain(const void* ptr) const {
        if (!ptr) return false;
        uint32_t idxA = 0, idxB = 0;
        uint64_t maskA = 0, maskB = 0;
        HashBits(ptr, idxA, maskA, idxB, maskB);
        const uint64_t a = bloom[idxA].load(std::memory_order_acquire);
        if ((a & maskA) == 0) return false;
        const uint64_t b = bloom[idxB].load(std::memory_order_acquire);
        return (b & maskB) != 0;
    }

    void MarkBloom(const void* ptr) {
        if (!ptr) return;
        uint32_t idxA = 0, idxB = 0;
        uint64_t maskA = 0, maskB = 0;
        HashBits(ptr, idxA, maskA, idxB, maskB);
        bloom[idxA].fetch_or(maskA, std::memory_order_release);
        bloom[idxB].fetch_or(maskB, std::memory_order_release);
    }

    void Track(ID3D12Resource* res) {
        if (!res) return;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (liveSet.size() >= 16384 && liveSet.find(res) == liveSet.end()) {
            liveSet.clear();
        }
        MarkBloom(res);
        liveSet.insert(res);
    }

    void Untrack(ID3D12Resource* res) {
        if (!res) return;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        liveSet.erase(res);
    }

    void Clear() {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        liveSet.clear();
        for (auto& w : bloom) {
            w.store(0ULL, std::memory_order_release);
        }
    }
};

TrackedResourceLifetime g_lifetime;

} // namespace

void DX12CommandStateTracker::RecordResourceBarriers(
    ID3D12GraphicsCommandList* cmdList,
    UINT numBarriers,
    const D3D12_RESOURCE_BARRIER* barriers)
{
    if (!cmdList || numBarriers == 0 || !barriers) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_pendingByCmdList.size() >= kMaxPendingCmdLists &&
        m_pendingByCmdList.find(cmdList) == m_pendingByCmdList.end()) {
        m_pendingByCmdList.clear();
    }

    auto& list = m_pendingByCmdList[cmdList];
    for (UINT i = 0; i < numBarriers; ++i) {
        const D3D12_RESOURCE_BARRIER& b = barriers[i];
        if (b.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
            if (!b.Transition.pResource) continue;

            PendingTransition pt{};
            pt.resource = b.Transition.pResource;
            pt.subresource = b.Transition.Subresource;
            pt.stateBefore = b.Transition.StateBefore;
            pt.stateAfter = b.Transition.StateAfter;
            pt.flags = b.Flags;
            pt.isAliasing = false;
            list.push_back(pt);
            ++m_recordedBarriers;
        } else if (b.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) {
            if (!b.Aliasing.pResourceBefore && !b.Aliasing.pResourceAfter) continue;

            PendingTransition pt{};
            pt.resource = b.Aliasing.pResourceBefore;
            pt.aliasingAfter = b.Aliasing.pResourceAfter;
            pt.isAliasing = true;
            list.push_back(pt);
            ++m_recordedBarriers;
        }
    }
}

void DX12CommandStateTracker::RecordCommandListReset(ID3D12GraphicsCommandList* cmdList) {
    if (!cmdList) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingByCmdList.erase(cmdList);
}

void DX12CommandStateTracker::ApplyTransitionLocked(
    const PendingTransition& tr,
    D3D12_COMMAND_LIST_TYPE queueType)
{
    if (tr.isAliasing) {
        if (tr.resource != nullptr) {
            auto beforeIt = m_committedResources.find(tr.resource);
            if (beforeIt != m_committedResources.end()) {
                beforeIt->second.allSubresources.known = false;
                beforeIt->second.allSubresources.inSplitBarrier = false;
                beforeIt->second.perSubresource.clear();
            }
        }
        if (tr.aliasingAfter != nullptr) {
            auto afterIt = m_committedResources.find(tr.aliasingAfter);
            if (afterIt != m_committedResources.end()) {
                afterIt->second.allSubresources.known = false;
                afterIt->second.allSubresources.inSplitBarrier = false;
                afterIt->second.perSubresource.clear();
            }
        }
        ++m_aliasingBarriersObserved;
        ++m_committedBarriers;
        return;
    }

    if (m_committedResources.size() >= kMaxTrackedResources &&
        m_committedResources.find(tr.resource) == m_committedResources.end()) {
        m_committedResources.clear();
    }

    ResourceTrack& res = m_committedResources[tr.resource];
    res.lastQueueType = queueType;

    auto applyToSub = [&](SubresourceTrack& sub) {
        if ((tr.flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) != 0) {
            sub.inSplitBarrier = true;
            sub.pendingSplitAfter = tr.stateAfter;
            sub.state = tr.stateBefore;
            sub.known = false; // Unsafe to transition until END_ONLY completes
            ++m_splitBarriersObserved;
        } else if ((tr.flags & D3D12_RESOURCE_BARRIER_FLAG_END_ONLY) != 0) {
            sub.inSplitBarrier = false;
            sub.state = tr.stateAfter;
            sub.known = true;
            ++m_splitBarriersObserved;
        } else {
            sub.inSplitBarrier = false;
            sub.state = tr.stateAfter;
            sub.known = true;
        }
    };

    if (tr.subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        applyToSub(res.allSubresources);
        // Any previously diverged per-subresource entries converge on ALL_SUBRESOURCES transition
        res.perSubresource.clear();
    } else {
        auto& sub = res.perSubresource[tr.subresource];
        applyToSub(sub);
    }

    ++m_committedBarriers;
}

void DX12CommandStateTracker::CommitCommandLists(
    D3D12_COMMAND_LIST_TYPE queueType,
    UINT numCommandLists,
    ID3D12CommandList* const* cmdLists)
{
    if (numCommandLists == 0 || !cmdLists) return;

    std::vector<ID3D12Resource*> newlyTracked;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (UINT i = 0; i < numCommandLists; ++i) {
            auto* gfxCl = reinterpret_cast<ID3D12GraphicsCommandList*>(cmdLists[i]);
            auto it = m_pendingByCmdList.find(gfxCl);
            if (it == m_pendingByCmdList.end()) continue;

            for (const auto& tr : it->second) {
                if (!tr.isAliasing && tr.resource &&
                    m_committedResources.find(tr.resource) == m_committedResources.end()) {
                    newlyTracked.push_back(tr.resource);
                }
                ApplyTransitionLocked(tr, queueType);
            }
            // Clear after submission so re-recorded CLs start clean even if Reset wasn't intercepted
            m_pendingByCmdList.erase(it);
        }
    }

    for (ID3D12Resource* res : newlyTracked) {
        g_lifetime.Track(res);
    }
}

void DX12CommandStateTracker::MarkResourceEnhancedBarriersUsed(ID3D12Resource* resource) {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_enhancedBarriersObserved;
    if (!resource) return;
    ResourceTrack& res = m_committedResources[resource];
    res.enhancedBarriersTainted = true;
    res.allSubresources.known = false;
    res.perSubresource.clear();
}

void DX12CommandStateTracker::RecordEnhancedBarrierActivity() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_enhancedBarriersObserved;
}

void DX12CommandStateTracker::OnResourceReleased(ID3D12Resource* resource) {
    if (!resource) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_committedResources.erase(resource);
    for (auto& kv : m_pendingByCmdList) {
        auto& vec = kv.second;
        for (auto it = vec.begin(); it != vec.end(); ) {
            if (it->resource == resource || it->aliasingAfter == resource) {
                it = vec.erase(it);
            } else {
                ++it;
            }
        }
    }
}

DX12TrackedStateStatus DX12CommandStateTracker::QueryKnownState(
    ID3D12Resource* resource,
    UINT subresource,
    D3D12_RESOURCE_STATES& outState) const
{
    if (!resource) return DX12TrackedStateStatus::NotTracked;

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_committedResources.find(resource);
    if (it == m_committedResources.end()) return DX12TrackedStateStatus::NotTracked;

    const ResourceTrack& res = it->second;
    if (res.enhancedBarriersTainted) return DX12TrackedStateStatus::EnhancedBarrierTainted;

    if (subresource != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
        auto subIt = res.perSubresource.find(subresource);
        if (subIt != res.perSubresource.end()) {
            if (subIt->second.inSplitBarrier) return DX12TrackedStateStatus::SplitBarrierInFlight;
            if (!subIt->second.known) return DX12TrackedStateStatus::NotTracked;
            outState = subIt->second.state;
            return DX12TrackedStateStatus::Known;
        }
    }

    if (res.allSubresources.inSplitBarrier) return DX12TrackedStateStatus::SplitBarrierInFlight;
    if (!res.allSubresources.known) return DX12TrackedStateStatus::NotTracked;
    outState = res.allSubresources.state;
    return DX12TrackedStateStatus::Known;
}

bool DX12CommandStateTracker::TryGetKnownState(
    ID3D12Resource* resource,
    UINT subresource,
    D3D12_RESOURCE_STATES& outState) const
{
    return QueryKnownState(resource, subresource, outState) == DX12TrackedStateStatus::Known;
}

void DX12CommandStateTracker::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingByCmdList.clear();
    m_committedResources.clear();
}

DX12CommandStateTrackerStats DX12CommandStateTracker::GetStats() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    DX12CommandStateTrackerStats s{};
    s.recordedBarriers = m_recordedBarriers;
    s.committedBarriers = m_committedBarriers;
    s.splitBarriersObserved = m_splitBarriersObserved;
    s.enhancedBarriersObserved = m_enhancedBarriersObserved;
    s.aliasingBarriersObserved = m_aliasingBarriersObserved;
    s.trackedResources = m_committedResources.size();
    return s;
}

namespace DX12BarrierBridge {
namespace {
DX12CommandStateTracker g_sharedTracker;
std::atomic<uint32_t> g_drawIndexedCount{0};
std::atomic<uint32_t> g_depthClearCount{0};
std::atomic<bool> g_enhancedBarriersObserved{false};
} // namespace

void RecordResourceBarriers(ID3D12GraphicsCommandList* cmdList, UINT numBarriers, const D3D12_RESOURCE_BARRIER* barriers) {
    g_sharedTracker.RecordResourceBarriers(cmdList, numBarriers, barriers);
}

void RecordCommandListReset(ID3D12GraphicsCommandList* cmdList) {
    g_sharedTracker.RecordCommandListReset(cmdList);
}

void CommitCommandLists(D3D12_COMMAND_LIST_TYPE queueType, UINT numCommandLists, ID3D12CommandList* const* cmdLists) {
    g_sharedTracker.CommitCommandLists(queueType, numCommandLists, cmdLists);
}

void MarkResourceEnhancedBarriersUsed(ID3D12Resource* resource) {
    g_enhancedBarriersObserved.store(true, std::memory_order_relaxed);
    g_sharedTracker.MarkResourceEnhancedBarriersUsed(resource);
}

void RecordEnhancedBarrierActivity() {
    g_enhancedBarriersObserved.store(true, std::memory_order_relaxed);
    g_sharedTracker.RecordEnhancedBarrierActivity();
}

void Clear() {
    g_sharedTracker.Clear();
    g_lifetime.Clear();
    g_drawIndexedCount.store(0u, std::memory_order_relaxed);
    g_depthClearCount.store(0u, std::memory_order_relaxed);
    g_enhancedBarriersObserved.store(false, std::memory_order_relaxed);
}

void SetResourceReleaseHookActive(bool active) {
    g_lifetime.releaseHookActive.store(active, std::memory_order_release);
}

bool IsResourceReleaseHookActive() {
    return g_lifetime.releaseHookActive.load(std::memory_order_acquire);
}

void TrackLiveResource(ID3D12Resource* resource) {
    g_lifetime.Track(resource);
}

ULONG InterceptResourceRelease(ID3D12Resource* resource, DX12ResourceReleaseFn origRelease, bool& outDestroyedTracked) {
    outDestroyedTracked = false;
    if (!origRelease) return 0u;
    if (!resource || !g_lifetime.MightContain(resource)) {
        return origRelease(resource);
    }

    std::unique_lock<std::recursive_mutex> lock(g_lifetime.mutex);
    if (g_lifetime.liveSet.find(resource) == g_lifetime.liveSet.end()) {
        lock.unlock();
        return origRelease(resource);
    }

    const ULONG ref = origRelease(resource);
    if (ref == 0u) {
        g_lifetime.liveSet.erase(resource);
        outDestroyedTracked = true;
    }
    lock.unlock();

    if (outDestroyedTracked) {
        g_sharedTracker.OnResourceReleased(resource);
    }
    return ref;
}

void OnResourceReleased(ID3D12Resource* resource) {
    if (!resource) return;
    g_lifetime.Untrack(resource);
    g_sharedTracker.OnResourceReleased(resource);
}

bool SafeRetainTrackedResource(ID3D12Resource* resource, Microsoft::WRL::ComPtr<ID3D12Resource>& outRetained) {
    outRetained.Reset();
    if (!resource) return false;

    std::unique_lock<std::recursive_mutex> lock(g_lifetime.mutex, std::defer_lock);
    if (g_lifetime.releaseHookActive.load(std::memory_order_acquire)) {
        lock.lock();
        if (g_lifetime.liveSet.find(resource) == g_lifetime.liveSet.end()) {
            return false;
        }
    }

    D3D12_RESOURCE_DESC desc{};
    if (!dx12_seh::SafeGetResourceDesc(resource, desc)) {
        if (lock.owns_lock()) {
            g_lifetime.liveSet.erase(resource);
            lock.unlock();
            g_sharedTracker.OnResourceReleased(resource);
        }
        return false;
    }

    if (!dx12_seh::SafeAddRefResource(resource)) {
        if (lock.owns_lock()) {
            g_lifetime.liveSet.erase(resource);
            lock.unlock();
        }
        g_sharedTracker.OnResourceReleased(resource);
        return false;
    }
    outRetained.Attach(resource);
    return true;
}

bool TryGetTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState) {
    return g_sharedTracker.TryGetKnownState(resource, subresource, outState);
}

DX12TrackedStateStatus QueryTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState) {
    return g_sharedTracker.QueryKnownState(resource, subresource, outState);
}

DX12CommandStateTrackerStats GetStats() {
    return g_sharedTracker.GetStats();
}

const char* StatusName(DX12TrackedStateStatus status) {
    switch (status) {
        case DX12TrackedStateStatus::Known:                  return "Known";
        case DX12TrackedStateStatus::SplitBarrierInFlight:   return "SplitBarrierInFlight";
        case DX12TrackedStateStatus::EnhancedBarrierTainted: return "EnhancedBarrierTainted";
        case DX12TrackedStateStatus::NotTracked:
        default:                                             return "NotTracked";
    }
}

void RecordDrawIndexed() {
    g_drawIndexedCount.fetch_add(1u, std::memory_order_relaxed);
}

void RecordDepthClear() {
    g_depthClearCount.fetch_add(1u, std::memory_order_relaxed);
}

FrameDrawTelemetry ConsumeFrameDrawTelemetry() {
    FrameDrawTelemetry t{};
    t.drawIndexedCount = g_drawIndexedCount.exchange(0u, std::memory_order_relaxed);
    t.depthClearCount = g_depthClearCount.exchange(0u, std::memory_order_relaxed);
    t.enhancedBarriersObserved = g_enhancedBarriersObserved.load(std::memory_order_relaxed);
    return t;
}
} // namespace DX12BarrierBridge

} // namespace vrinject
