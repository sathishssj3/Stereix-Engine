#pragma once
#include <d3d12.h>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>
#include "core/graphics_types.h"

namespace vrinject {

struct DescriptorRecord {
    uint64_t generation;
    D3D12_CPU_DESCRIPTOR_HANDLE handle;
    ID3D12Resource* resource;
    // We also store the basic identity so we can quickly construct GraphicsResourceIdentity
    uint32_t width;
    uint32_t height;
    int64_t format;
    int64_t resFormat;
    uint32_t resFlags;
    uint32_t sampleCount;
    uint32_t arraySize;
    uint32_t mipLevels;
    uint64_t resourceGeneration; // Keep track of the resource epoch generation
    bool isShaderReadable;       // True if resource can be bound as SRV (no DENY_SHADER_RESOURCE and typeless/float)
};

struct BarrierDepthCacheEntry {
    bool isReadableDepth = false;
    GraphicsResourceIdentity identity{};
};

struct Dx12DescriptorTrackerStats {
    uint64_t registerCalls = 0;
    uint64_t resolveHits = 0;
    uint64_t resolveMisses = 0;
    uint64_t resolveNotReadableDrops = 0;
    uint64_t resolveStaleResourceDrops = 0;
    size_t dsvCount = 0;
    uint32_t lastDroppedWidth = 0;
    uint32_t lastDroppedHeight = 0;
    int64_t lastDroppedDsvFormat = 0;
    int64_t lastDroppedResFormat = 0;
    uint32_t lastDroppedFlags = 0;
};

class Dx12DescriptorTracker {
public:
    static Dx12DescriptorTracker& Get() {
        static Dx12DescriptorTracker instance;
        return instance;
    }

    // Called on CreateDepthStencilView
    void RegisterDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc);
    void RegisterDescriptor(ID3D12Device* ownerDevice, D3D12_CPU_DESCRIPTOR_HANDLE destHandle, ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc);

    // Called on CopyDescriptors and CopyDescriptorsSimple
    void CopyDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, D3D12_CPU_DESCRIPTOR_HANDLE srcHandle);

    // Retrieve full resource identity for OMSetRenderTargets / BeginRenderPass (shader-readable only)
    bool ResolveDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle, GraphicsResourceIdentity& outIdentity);

    // Diagnostic variant: resolves even non-shader-readable DSVs and reports readability + backing format/flags
    bool ResolveDescriptorRaw(
        D3D12_CPU_DESCRIPTOR_HANDLE handle,
        GraphicsResourceIdentity& outIdentity,
        bool& outIsShaderReadable,
        int64_t* outResFormat = nullptr,
        uint32_t* outResFlags = nullptr);

    // Fast-path DX12 barrier depth discovery for pre-existing DSV heaps or mid-session injection
    bool ObserveDepthTransitionBarrier(
        ID3D12Resource* resource,
        D3D12_RESOURCE_STATES stateBefore,
        D3D12_RESOURCE_STATES stateAfter,
        GraphicsResourceIdentity& outIdentity,
        bool& outIsSceneDepthToSrv);
    bool HasObservedReadableBarrierDepth() const;

    // Handle Resource Release to prevent stale pointers and UAF
    void OnResourceReleased(ID3D12Resource* resource);

    // Exclude internal STEREIX viewmodel/UI depth stencils from game depth discovery/drop stats
    void MarkInternalDepthResource(ID3D12Resource* resource);
    void UnmarkInternalDepthResource(ID3D12Resource* resource);

    // Invalidate descriptors mapped to a destroyed heap
    // Note: Heap destruction might be hard to hook cleanly if it's implicitly destroyed.
    // Instead, ABA issues are mostly handled by generation tracking. We can expose an invalidation by range if needed.
    void InvalidateRange(SIZE_T startPtr, SIZE_T endPtr);

    // Preserves device-scoped DSV descriptors across same-device swapchain recreations/resizes.
    // Clears ONLY when currentDevice differs from the recorded owning ID3D12Device*.
    // Returns true if descriptors were cleared due to a device change, false if preserved.
    bool ClearIfDeviceChanged(ID3D12Device* currentDevice);

    size_t GetTrackedDescriptorCount() const;
    ID3D12Device* GetOwnerDevice() const;
    Dx12DescriptorTrackerStats GetStats() const;

    void Clear();

private:
    Dx12DescriptorTracker() = default;
    ~Dx12DescriptorTracker() = default;

    // Fills in Resource metadata using ID3D12Resource::GetDesc
    void PopulateMetadata(ID3D12Resource* resource, DescriptorRecord& outRecord, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc);

    mutable std::mutex m_mutex;
    ID3D12Device* m_ownerDevice = nullptr; // Non-owning identity pointer for device-change detection
    // Map of descriptor handle (ptr) -> Record
    std::unordered_map<SIZE_T, DescriptorRecord> m_descriptors;
    
    // Map of Resource -> list of descriptor handles (for fast invalidation)
    std::unordered_map<ID3D12Resource*, std::vector<SIZE_T>> m_resourceToDescriptors;
    std::unordered_map<ID3D12Resource*, BarrierDepthCacheEntry> m_barrierDepthCache;
    std::unordered_set<ID3D12Resource*> m_internalDepthResources;
    std::unordered_set<SIZE_T> m_internalDsvHandles;
    std::atomic<bool> m_hasBarrierDepth{false};
    uint32_t m_loggedBarrierDepthDiagCount = 0;

    std::atomic<uint64_t> m_nextGeneration{1};
    std::atomic<uint64_t> m_registerCalls{0};
    std::atomic<uint64_t> m_resolveHits{0};
    std::atomic<uint64_t> m_resolveMisses{0};
    std::atomic<uint64_t> m_resolveNotReadableDrops{0};
    std::atomic<uint64_t> m_resolveStaleResourceDrops{0};
    uint32_t m_lastDroppedWidth = 0;
    uint32_t m_lastDroppedHeight = 0;
    int64_t m_lastDroppedDsvFormat = 0;
    int64_t m_lastDroppedResFormat = 0;
    uint32_t m_lastDroppedFlags = 0;
};

} // namespace vrinject
