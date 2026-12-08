#include "hooks/dx12_hook.h"
#include <system_error>
#include "hooks/dxgi_factory_hook.h"
#include "core/logger.h"
#include "core/seh_shield.h"
#include "MinHook.h"
// removed openxr_manager.h
#include "rendering/backends/dx12_renderer.h"
#include "core/config_manager.h"
#include "core/diagnostic_context.h"
#include "core/subsystem_context.h"
#include "heuristics/camera_lock_manager.h"
#include "hooks/input_hook.h"
#include "core/overlay_manager.h"
#include "rendering/dx12/imgui_dx12_integration.h"
#include "rendering/comfort_guard.h"
#include "heuristics/depth_candidate_collector.h"
#include "heuristics/depth_lock_manager.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "rendering/dx12/dx12_dred_diagnostics.h"
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/vulkan/vulkan_lifecycle_manager.h"
#include "core/diagnostic_context.h"
#include "core/frame_coordinator.h"

#include <wrl/client.h>
#include <unordered_map>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "core/engine_scanners/universal_scanner.h"
#include <chrono>

extern HMODULE g_hModule;

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace vrinject {
namespace DX12Hook {

typedef void(__stdcall* ExecuteCommandLists_t)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(__stdcall* Present1_t)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
typedef void(__stdcall* DrawIndexedInstanced_t)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, INT, UINT);
typedef void(__stdcall* ExecuteIndirect_t)(ID3D12GraphicsCommandList*, ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);
typedef HRESULT(__stdcall* Map_t)(ID3D12Resource*, UINT, const D3D12_RANGE*, void**);
typedef void(__stdcall* Unmap_t)(ID3D12Resource*, UINT, const D3D12_RANGE*);
typedef void(__stdcall* SetGraphicsRootConstantBufferView_t)(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
typedef void(__stdcall* OMSetRenderTargets_t)(ID3D12GraphicsCommandList*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE*);
typedef void(__stdcall* ClearDepthStencilView_t)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CLEAR_FLAGS, FLOAT, UINT8, UINT, const D3D12_RECT*);
typedef void(__stdcall* ClearRenderTargetView_t)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT[4], UINT, const D3D12_RECT*);
typedef void(__stdcall* ResourceBarrier_t)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
typedef HRESULT(__stdcall* CommandListReset_t)(ID3D12GraphicsCommandList*, ID3D12CommandAllocator*, ID3D12PipelineState*);
#ifdef __ID3D12GraphicsCommandList4_INTERFACE_DEFINED__
typedef void(__stdcall* BeginRenderPass_t)(ID3D12GraphicsCommandList4*, UINT, const D3D12_RENDER_PASS_RENDER_TARGET_DESC*, const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC*, D3D12_RENDER_PASS_FLAGS);
#endif
#ifdef __ID3D12GraphicsCommandList7_INTERFACE_DEFINED__
typedef void(__stdcall* EnhancedBarrier_t)(ID3D12GraphicsCommandList7*, UINT32, const D3D12_BARRIER_GROUP*);
#endif

Map_t OriginalMap = nullptr;
Unmap_t OriginalUnmap = nullptr;
SetGraphicsRootConstantBufferView_t OriginalSetGraphicsRootCbv = nullptr;
DrawIndexedInstanced_t OriginalDrawIndexedInstanced = nullptr;
ExecuteIndirect_t OriginalExecuteIndirect = nullptr;
ExecuteCommandLists_t OriginalExecuteCommandLists = nullptr;
OMSetRenderTargets_t OriginalOMSetRenderTargets = nullptr;
ClearDepthStencilView_t OriginalClearDepthStencilView = nullptr;
ClearRenderTargetView_t OriginalClearRenderTargetView = nullptr;
ResourceBarrier_t OriginalResourceBarrier = nullptr;
CommandListReset_t OriginalCommandListReset = nullptr;
#ifdef __ID3D12GraphicsCommandList4_INTERFACE_DEFINED__
BeginRenderPass_t OriginalBeginRenderPass = nullptr;
#endif
#ifdef __ID3D12GraphicsCommandList7_INTERFACE_DEFINED__
EnhancedBarrier_t OriginalEnhancedBarrier = nullptr;
#endif

Present_t OriginalPresentDX12 = nullptr;
Present1_t OriginalPresent1DX12 = nullptr;

typedef HRESULT(__stdcall* ResizeBuffers_t)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
ResizeBuffers_t OriginalResizeBuffers = nullptr;

typedef HRESULT(__stdcall* ResizeBuffers1_t)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
ResizeBuffers1_t OriginalResizeBuffers1 = nullptr;

typedef void(__stdcall* CreateRenderTargetView_t)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
CreateRenderTargetView_t OriginalCreateRenderTargetView = nullptr;
static void* g_targetCreateRenderTargetView = nullptr;

typedef void(__stdcall* CreateDepthStencilView_t)(ID3D12Device*, ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
CreateDepthStencilView_t OriginalCreateDepthStencilView = nullptr;
static void* g_targetCreateDepthStencilView = nullptr;

typedef void(__stdcall* CopyDescriptors_t)(ID3D12Device*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE);
CopyDescriptors_t OriginalCopyDescriptors = nullptr;
static void* g_targetCopyDescriptors = nullptr;

typedef void(__stdcall* CopyDescriptorsSimple_t)(ID3D12Device*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);
CopyDescriptorsSimple_t OriginalCopyDescriptorsSimple = nullptr;
static void* g_targetCopyDescriptorsSimple = nullptr;

constexpr size_t kMaxResourceReleaseHooks = 4;
typedef ULONG(__stdcall* ResourceRelease_t)(ID3D12Resource*);
ResourceRelease_t OriginalResourceRelease[kMaxResourceReleaseHooks] = {};
static void* g_targetResourceRelease[kMaxResourceReleaseHooks] = {};
static void* g_collectedReleaseTargetsDX12[kMaxResourceReleaseHooks] = {};
static size_t g_collectedReleaseTargetCountDX12 = 0;
static std::atomic<bool> g_dx12HooksActive{false};
static std::atomic<bool> g_dx12MapScanSuspended{false};

struct MappedUploadEntry {
    void* cpuPtr = nullptr;
    uint64_t gpuVA = 0;
    size_t width = 0;
};
std::unordered_map<ID3D12Resource*, MappedUploadEntry> g_dx12MappedResources;
std::recursive_mutex g_dx12MapMutex;

static std::atomic<uint64_t> g_statMapCalls{0};
static std::atomic<uint64_t> g_statMapTracked{0};
static std::atomic<uint64_t> g_statMapSkippedReadback{0};
static std::atomic<uint64_t> g_statMapSkippedSize{0};
static std::atomic<uint64_t> g_statUnmapCalls{0};
static std::atomic<uint64_t> g_statUnmapDirect{0};
static std::atomic<uint64_t> g_statUnmapRange{0};
static std::atomic<uint64_t> g_statUnmapMissed{0};
static std::atomic<uint64_t> g_statRootCbvCalls{0};
static std::atomic<uint64_t> g_statRootCbvMatched{0};
static std::atomic<uint64_t> g_statRootCbvUnmatched{0};
static std::atomic<uint64_t> g_statRootCbvSmallRem{0};

static void EraseMappedResourceEntry(ID3D12Resource* res) {
    if (!res) return;
    std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
    g_dx12MappedResources.erase(res);
}

static void NotifyExternalTrackersOnResourceDestroyed(ID3D12Resource* res) {
    if (!res) {
        return;
    }
    EraseMappedResourceEntry(res);
    Dx12DescriptorTracker::Get().OnResourceReleased(res);
    DX12UiSurfaceBridge::OnResourceReleased(res);
    auto& ctx = SubsystemContext::Get();
    if (auto collector = ctx.GetDepthCandidateCollector()) {
        collector->OnDepthSurfaceReleased(static_cast<void*>(res));
    }
    if (auto lockMgr = ctx.GetDepthLockManager()) {
        lockMgr->OnDepthSurfaceReleased(static_cast<void*>(res));
    }
}

template <size_t Index>
ULONG __stdcall hkResourceRelease(ID3D12Resource* pResource) {
    ResourceRelease_t original = OriginalResourceRelease[Index];
    if (!original) {
        return 0;
    }
    if (!g_dx12HooksActive.load(std::memory_order_acquire) || !pResource) {
        return original(pResource);
    }
    bool destroyedTracked = false;
    ULONG refCount = DX12BarrierBridge::InterceptResourceRelease(
        pResource,
        reinterpret_cast<DX12BarrierBridge::DX12ResourceReleaseFn>(original),
        destroyedTracked);
    if (destroyedTracked) {
        NotifyExternalTrackersOnResourceDestroyed(pResource);
    }
    return refCount;
}

static void* GetResourceReleaseHookTrampoline(size_t index) {
    switch (index) {
        case 0: return reinterpret_cast<void*>(&hkResourceRelease<0>);
        case 1: return reinterpret_cast<void*>(&hkResourceRelease<1>);
        case 2: return reinterpret_cast<void*>(&hkResourceRelease<2>);
        case 3: return reinterpret_cast<void*>(&hkResourceRelease<3>);
        default: return nullptr;
    }
}


static void* g_targetExecuteCommandLists = nullptr;
static void* g_targetDrawIndexedInstanced = nullptr;
static void* g_targetExecuteIndirect = nullptr;
static void* g_targetOMSetRenderTargets = nullptr;
static void* g_targetClearDepthStencilView = nullptr;
static void* g_targetClearRenderTargetView = nullptr;
static void* g_targetResourceBarrier = nullptr;
static void* g_targetCommandListReset = nullptr;
static void* g_targetBeginRenderPass = nullptr;
static void* g_targetEnhancedBarrier = nullptr;
static void* g_targetPresentDX12 = nullptr;
static void* g_targetPresent1DX12 = nullptr;
static void* g_targetResizeBuffers = nullptr;
static void* g_targetResizeBuffers1 = nullptr;
static void* g_targetMapDX12 = nullptr;
static void* g_targetUnmapDX12 = nullptr;
static void* g_targetSetGraphicsRootCbv = nullptr;
static std::atomic<SIZE_T> g_rtvDescriptorIncrement{ 0 };

// extern OpenXRManager g_openxrManager;
extern bool g_openxrInitialized;
void OnPresent(IDXGISwapChain* pSwapChain);

static bool TryExtractUploadBufferInfo(ID3D12Resource* pResource, uint64_t& outGpuVA, size_t& outWidth) {
    __try {
        D3D12_RESOURCE_DESC desc = pResource->GetDesc();
        // Support up to 64 MB persistently mapped upload ring heaps (RE Engine / UE5),
        // while excluding READBACK staging buffers that never carry GPU CBV transforms.
        if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
            if (desc.Width < 64ULL || desc.Width > 64ULL * 1024ULL * 1024ULL) {
                g_statMapSkippedSize.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            D3D12_HEAP_PROPERTIES heapProps{};
            if (SUCCEEDED(pResource->GetHeapProperties(&heapProps, nullptr))) {
                if (heapProps.Type == D3D12_HEAP_TYPE_READBACK) {
                    g_statMapSkippedReadback.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
            }
            outGpuVA = pResource->GetGPUVirtualAddress();
            outWidth = static_cast<size_t>(desc.Width);
            return outGpuVA != 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

static void SafeProcessCbvSlice(engine_scanners::UniversalScanner* scanner, void* cpuPtr, size_t width, uint64_t gpuVA) {
    if (!scanner || !cpuPtr || width < 48) return;
    __try {
        scanner->ProcessConstantBuffer(cpuPtr, width, gpuVA);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

HRESULT __stdcall hkMap(ID3D12Resource* pResource, UINT Subresource, const D3D12_RANGE* pReadRange, void** ppData) {
    HRESULT hr = OriginalMap ? OriginalMap(pResource, Subresource, pReadRange, ppData) : E_FAIL;
    if (g_dx12MapScanSuspended.load(std::memory_order_relaxed)) {
        return hr;
    }
    if (SUCCEEDED(hr) && Subresource == 0 && ppData && *ppData && pResource != nullptr) {
        g_statMapCalls.fetch_add(1, std::memory_order_relaxed);
        uint64_t gpuVA = 0;
        size_t width = 0;
        if (TryExtractUploadBufferInfo(pResource, gpuVA, width)) {
            g_statMapTracked.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
            if (g_dx12MappedResources.size() >= 2048) {
                g_dx12MappedResources.erase(g_dx12MappedResources.begin());
            }
            g_dx12MappedResources[pResource] = { *ppData, gpuVA, width };
        }
    }
    return hr;
}

static bool PopMappedResourceEntry(ID3D12Resource* pResource, MappedUploadEntry& outEntry) {
    std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
    auto it = g_dx12MappedResources.find(pResource);
    if (it != g_dx12MappedResources.end()) {
        outEntry = it->second;
        g_dx12MappedResources.erase(it);
        return true;
    }
    return false;
}

void __stdcall hkUnmap(ID3D12Resource* pResource, UINT Subresource, const D3D12_RANGE* pWrittenRange) {
    if (!g_dx12MapScanSuspended.load(std::memory_order_relaxed) && Subresource == 0 && pResource != nullptr) {
        g_statUnmapCalls.fetch_add(1, std::memory_order_relaxed);
        MappedUploadEntry entry{};
        if (PopMappedResourceEntry(pResource, entry) && entry.cpuPtr && entry.width >= 64) {
            if (auto* scanner = SubsystemContext::Get().GetUniversalScanner()) {
                if (entry.width <= 16384) {
                    g_statUnmapDirect.fetch_add(1, std::memory_order_relaxed);
                    SafeProcessCbvSlice(scanner, entry.cpuPtr, entry.width, entry.gpuVA);
                } else if (pWrittenRange && pWrittenRange->End > pWrittenRange->Begin && pWrittenRange->Begin < entry.width) {
                    const size_t beginOff = pWrittenRange->Begin;
                    const size_t maxRem = entry.width - beginOff;
                    const size_t span = (std::min)(maxRem, (std::min)(pWrittenRange->End - beginOff, static_cast<size_t>(16384)));
                    if (span >= 48) {
                        g_statUnmapRange.fetch_add(1, std::memory_order_relaxed);
                        SafeProcessCbvSlice(scanner, static_cast<uint8_t*>(entry.cpuPtr) + beginOff, span, entry.gpuVA + beginOff);
                    }
                }
            }
        } else {
            g_statUnmapMissed.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (OriginalUnmap) {
        OriginalUnmap(pResource, Subresource, pWrittenRange);
    }
}

void __stdcall hkSetGraphicsRootConstantBufferView(ID3D12GraphicsCommandList* pCommandList, UINT RootParameterIndex, D3D12_GPU_VIRTUAL_ADDRESS BufferLocation) {
    // Phase B1 note: Descriptor-table, CopyBufferRegion, and ExecuteBundle hooks stay intentionally
    // disabled until heap/worker contention analysis proves safe against BUG-14 device removals.
    if (BufferLocation != 0) {
        g_statRootCbvCalls.fetch_add(1, std::memory_order_relaxed);
        if (auto* scanner = SubsystemContext::Get().GetUniversalScanner()) {
            const bool hasLock = scanner->HasLockedCamera();
            if (!hasLock || scanner->IsLockedRange(BufferLocation, 48)) {
                void* matchedCpu = nullptr;
                size_t matchedSize = 0;
                uint64_t matchedVA = 0;
                bool matchedTrackedEntry = false;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
                    for (const auto& kv : g_dx12MappedResources) {
                        const auto& e = kv.second;
                        if (BufferLocation >= e.gpuVA && BufferLocation < (e.gpuVA + e.width)) {
                            matchedTrackedEntry = true;
                            const size_t offset = static_cast<size_t>(BufferLocation - e.gpuVA);
                            const size_t rem = e.width - offset;
                            // Suballocate slices cleanly from large upload ring heaps without rejecting rem > 16 KB
                            if (rem >= 48) {
                                matchedCpu = static_cast<uint8_t*>(e.cpuPtr) + offset;
                                matchedSize = (std::min)(rem, static_cast<size_t>(4096));
                                matchedVA = BufferLocation;
                            } else {
                                g_statRootCbvSmallRem.fetch_add(1, std::memory_order_relaxed);
                            }
                            break;
                        }
                    }
                }
                if (matchedCpu) {
                    g_statRootCbvMatched.fetch_add(1, std::memory_order_relaxed);
                    scanner->RecordBoundConstantBuffer(matchedCpu, matchedSize, matchedVA);
                } else if (!matchedTrackedEntry) {
                    g_statRootCbvUnmatched.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    }
    if (OriginalSetGraphicsRootCbv) {
        OriginalSetGraphicsRootCbv(pCommandList, RootParameterIndex, BufferLocation);
    }
}
extern bool g_openxrInitialized;
IDXGISwapChain* g_mainSwapChain = nullptr;

void VerifyHookIntegrityDX12() {
    auto verify = [](void* target, const char* name) {
        if (!target) return;
        
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(target, &mbi, sizeof(mbi)) == 0 || 
            !(mbi.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_READONLY | PAGE_READWRITE))) {
            return; // Not readable memory
        }

        uint8_t* code = reinterpret_cast<uint8_t*>(target);
        // MinHook detours start with relative JMP (0xE9), short JMP (0xEB), 
        // absolute JMP (0xFF 0x25 or 0xFF 0x15), or 64-bit absolute JMP (0x48 0xB8 ... 0xFF 0xE0).
        bool intact = (code[0] == 0xE9 || code[0] == 0xEB || 
                       (code[0] == 0xFF && (code[1] == 0x25 || code[1] == 0x15)) ||
                       (code[0] == 0x48 && code[1] == 0xB8 && code[10] == 0xFF && code[11] == 0xE0));
        if (!intact) {
            LOG_WARN("DX12Hook: Hook integrity check FAILED for %s! Attempting to re-enable hook.", name);
            MH_QueueEnableHook(target);
            MH_ApplyQueued();
        }
    };
    
    verify(g_targetExecuteCommandLists, "ExecuteCommandLists");
    verify(g_targetDrawIndexedInstanced, "DrawIndexedInstanced");
    verify(g_targetExecuteIndirect, "ExecuteIndirect");
    verify(g_targetOMSetRenderTargets, "OMSetRenderTargets");
    verify(g_targetClearDepthStencilView, "ClearDepthStencilView");
    verify(g_targetClearRenderTargetView, "ClearRenderTargetView");
    verify(g_targetResourceBarrier, "ResourceBarrier");
    verify(g_targetCommandListReset, "CommandListReset");
    verify(g_targetBeginRenderPass, "BeginRenderPass");
    verify(g_targetEnhancedBarrier, "EnhancedBarrier");
    verify(g_targetPresentDX12, "PresentDX12");
    verify(g_targetPresent1DX12, "Present1DX12");
    verify(g_targetResizeBuffers, "ResizeBuffers");
    verify(g_targetResizeBuffers1, "ResizeBuffers1");
    verify(g_targetMapDX12, "Map");
    verify(g_targetUnmapDX12, "Unmap");
    verify(g_targetCreateRenderTargetView, "CreateRenderTargetView");
    verify(g_targetCreateDepthStencilView, "CreateDepthStencilView");
    verify(g_targetCopyDescriptors, "CopyDescriptors");
    verify(g_targetCopyDescriptorsSimple, "CopyDescriptorsSimple");
    for (size_t i = 0; i < kMaxResourceReleaseHooks; ++i) {
        if (g_targetResourceRelease[i]) {
            verify(g_targetResourceRelease[i], "ResourceRelease");
        }
    }
}

static void OnPresentFrameTick(IDXGISwapChain* pSwapChain) {
    if (g_mainSwapChain == nullptr && pSwapChain != nullptr) {
        g_mainSwapChain = pSwapChain;
    }

    auto* scanner = SubsystemContext::Get().GetUniversalScanner();
    if (scanner) {
        scanner->BeginFrame();
    }

    static std::atomic<int> s_presentFrameCount{0};
    const int fIdx = s_presentFrameCount.fetch_add(1, std::memory_order_relaxed);
    if (fIdx == 60 || (fIdx % 180) == 179) {
        size_t mappedEntries = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
            mappedEntries = g_dx12MappedResources.size();
        }
        const auto cbvStats = GetCbvObservationStats();
        LOG_INFO("[DX12-CBV-PATH] frame=%d mappedRes=%zu map(calls=%llu,tracked=%llu,rbSkip=%llu,szSkip=%llu) unmap(calls=%llu,dir=%llu,rng=%llu,miss=%llu) rootCbv(calls=%llu,match=%llu,unmatch=%llu,small=%llu)",
                 fIdx, mappedEntries,
                 static_cast<unsigned long long>(cbvStats.mapCalls),
                 static_cast<unsigned long long>(cbvStats.mapTracked),
                 static_cast<unsigned long long>(cbvStats.mapSkippedReadback),
                 static_cast<unsigned long long>(cbvStats.mapSkippedSize),
                 static_cast<unsigned long long>(cbvStats.unmapCalls),
                 static_cast<unsigned long long>(cbvStats.unmapDirect),
                 static_cast<unsigned long long>(cbvStats.unmapRange),
                 static_cast<unsigned long long>(cbvStats.unmapMissed),
                 static_cast<unsigned long long>(cbvStats.rootCbvCalls),
                 static_cast<unsigned long long>(cbvStats.rootCbvMatched),
                 static_cast<unsigned long long>(cbvStats.rootCbvUnmatched),
                 static_cast<unsigned long long>(cbvStats.rootCbvSmallRem));

        if (fIdx >= 600 && !g_dx12MapScanSuspended.load(std::memory_order_relaxed)) {
            const uint64_t totalSlices = cbvStats.unmapDirect + cbvStats.unmapRange;
            const bool hasCbvLock = (scanner && scanner->HasLockedCamera());
            if (cbvStats.rootCbvCalls == 0 && totalSlices >= 500 && !hasCbvLock) {
                g_dx12MapScanSuspended.store(true, std::memory_order_release);
                {
                    std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
                    g_dx12MappedResources.clear();
                }
                LOG_INFO("[DX12-CBV-PATH] Auto-suspending Map/Unmap CPU scan (frame=%d, rootCbv=0, slices=%llu, hasLock=0) to preserve frame rate.",
                         fIdx, static_cast<unsigned long long>(totalSlices));
            }
        }
    }
    if (fIdx % 600 == 599) {
        VerifyHookIntegrityDX12();
    }
}

void OnPresent(IDXGISwapChain* pSwapChain) {
    OnPresentFrameTick(pSwapChain);
}

template<typename SwapChainType, typename OriginalFunc, typename... Args>
HRESULT ProcessPresentDX12(SwapChainType* pSwapChain, OriginalFunc originalFunc, bool& originalCalled, HRESULT& outHr, Args... args) {
    if (!vrinject::seh::IsValidMemoryPointer(pSwapChain) || !originalFunc) {
        if (originalFunc) {
            originalCalled = true;
            outHr = originalFunc(pSwapChain, args...);
            return outHr;
        }
        return DXGI_ERROR_INVALID_CALL;
    }

    // Only bypass DX12 if Vulkan is actively presenting (RUNNING), NOT INITIALIZING/DISCOVERING (HIGH-05)
    if (vrinject::vulkan::VulkanLifecycleManager::Get().GetState() == vrinject::RenderState::RUNNING) {
        originalCalled = true;
        outHr = originalFunc(pSwapChain, args...);
        return outHr;
    }

    HRESULT hr = S_OK;
    try {
        // In DX12, we need the command queue to provide to the lifecycle manager.
        // Get it from the swapchain.
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> localQueue;
        ID3D12CommandQueue* pQueue = nullptr;
        if (SUCCEEDED(pSwapChain->GetDevice(__uuidof(ID3D12CommandQueue), (void**)&localQueue)) && localQueue) {
            pQueue = localQueue.Get();
        } else {
            // Fallback to captured command queue if GetDevice doesn't directly return the queue
            localQueue = DXGIFactoryHook::GetCapturedCommandQueue();
            pQueue = localQueue.Get();
            if (!pQueue) {
                Microsoft::WRL::ComPtr<ID3D12Device> localDevice;
                if (SUCCEEDED(pSwapChain->GetDevice(__uuidof(ID3D12Device), (void**)&localDevice))) {
                    LOG_WARN("DX12Hook: SwapChain->GetDevice returned Device instead of CommandQueue! We need a queue.");
                }
            }
        }
        
        if (g_mainSwapChain == nullptr) {
            g_mainSwapChain = pSwapChain;
        }

        // Execute original present first
        originalCalled = true;
        hr = originalFunc(pSwapChain, args...);
        outHr = hr;

        OnPresentFrameTick(pSwapChain);

        // Advance lifecycle state machine and get immutable snapshot
        RenderFrameSnapshot snapshot = Dx12LifecycleManager::Get().ProcessPresent(pSwapChain, pQueue, hr);

        // Exception-safe RAII frame lifecycle (null-guarded, HIGH-05)
        seh::ResetLastHardwareFaultForCurrentThread();
        if (auto* frameCoord = SubsystemContext::Get().GetFrameCoordinator()) {
            ScopedFrame frame(*frameCoord, snapshot);
        }

    } catch (const std::system_error& e) {
        LOG_ERROR("DX12Hook: ProcessPresent system exception: %s (code: %d)", e.what(), e.code().value());
    } catch (const std::exception& e) {
        LOG_ERROR("DX12Hook: ProcessPresent exception caught: %s", e.what());
    } catch (...) {
        char faultBuf[256]{};
        seh::FormatLastHardwareFault(faultBuf, sizeof(faultBuf));
        LOG_ERROR("DX12Hook: ProcessPresent unknown exception caught (%s, inModCount=%llu).",
                  faultBuf,
                  static_cast<unsigned long long>(seh::GetVehObservedCount().load(std::memory_order_relaxed)));
    }

    return hr;
}

static HRESULT hkPresentDX12Internal(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags, bool& originalCalled, HRESULT& outHr) {
    UINT effectiveSyncInterval = SyncInterval;
    auto* coordinator = SubsystemContext::Get().GetFrameCoordinator();
    if (coordinator && coordinator->IsOpenXRReady()) {
        effectiveSyncInterval = 0; // Decouple from 60 Hz monitor VSync so OpenXR runs at full 90 Hz
    }
    return ProcessPresentDX12(pSwapChain, OriginalPresentDX12, originalCalled, outHr, effectiveSyncInterval, Flags);
}

HRESULT __stdcall hkPresentDX12(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkPresentDX12Internal(pSwapChain, SyncInterval, Flags, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX12Hook: SEH hardware exception caught in hkPresentDX12! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalPresentDX12) {
            return OriginalPresentDX12(pSwapChain, SyncInterval, Flags);
        }
        return outHr;
    }
}

static HRESULT hkPresent1DX12Internal(IDXGISwapChain1* pSwapChain, UINT SyncInterval, UINT PresentFlags, const DXGI_PRESENT_PARAMETERS* pPresentParameters, bool& originalCalled, HRESULT& outHr) {
    UINT effectiveSyncInterval = SyncInterval;
    auto* coordinator = SubsystemContext::Get().GetFrameCoordinator();
    if (coordinator && coordinator->IsOpenXRReady()) {
        effectiveSyncInterval = 0; // Decouple from 60 Hz monitor VSync so OpenXR runs at full 90 Hz
    }
    return ProcessPresentDX12(pSwapChain, OriginalPresent1DX12, originalCalled, outHr, effectiveSyncInterval, PresentFlags, pPresentParameters);
}

HRESULT __stdcall hkPresent1DX12(IDXGISwapChain1* pSwapChain, UINT SyncInterval, UINT PresentFlags, const DXGI_PRESENT_PARAMETERS* pPresentParameters) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkPresent1DX12Internal(pSwapChain, SyncInterval, PresentFlags, pPresentParameters, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX12Hook: SEH hardware exception caught in hkPresent1DX12! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalPresent1DX12) {
            return OriginalPresent1DX12(pSwapChain, SyncInterval, PresentFlags, pPresentParameters);
        }
        return outHr;
    }
}

static void ClearDX12StateBeforeResize(IDXGISwapChain* pSwapChain) {
    // BUG-13 / HIGH-08: Release ALL DX12 swapchain & render-target references before ResizeBuffers/ResizeBuffers1.
    // Preserve device-scoped DSV descriptor and barrier trackers when the ID3D12Device* is unchanged
    // so existing DSV heaps remain resolvable after swapchain resize.
    Microsoft::WRL::ComPtr<ID3D12Device> resizeDevice;
    if (pSwapChain && vrinject::seh::IsValidMemoryPointer(pSwapChain)) {
        if (FAILED(pSwapChain->GetDevice(IID_PPV_ARGS(&resizeDevice)))) {
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> resizeQueue;
            if (SUCCEEDED(pSwapChain->GetDevice(IID_PPV_ARGS(&resizeQueue))) && resizeQueue) {
                resizeQueue->GetDevice(IID_PPV_ARGS(&resizeDevice));
            }
        }
    }
    Dx12LifecycleManager::Get().ReleaseSwapchainReferences();
    if (Dx12DescriptorTracker::Get().ClearIfDeviceChanged(resizeDevice.Get())) {
        DX12BarrierBridge::Clear();
        {
            std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
            g_dx12MappedResources.clear();
        }
        if (auto* scanner = SubsystemContext::Get().GetUniversalScanner()) {
            scanner->Reset();
        }
    }
    DX12UiSurfaceBridge::ClearIfDeviceChanged(resizeDevice.Get());
    if (auto* depthCollector = SubsystemContext::Get().GetDepthCandidateCollector()) {
        depthCollector->Clear();
    }
    if (auto* depthLockMgr = SubsystemContext::Get().GetDepthLockManager()) {
        depthLockMgr->OnDeviceLost();
    }
    if (auto* camLockMgr = SubsystemContext::Get().GetCameraLockManager()) {
        camLockMgr->Reset();
    }
    if (auto* frameCoord = SubsystemContext::Get().GetFrameCoordinator()) {
        frameCoord->ReleaseGraphicsResources();
    }
}

static HRESULT hkResizeBuffersInternal(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags, bool& originalCalled, HRESULT& outHr) {
    LOG_INFO("DX12Hook: hkResizeBuffers requested format %d (%ux%u)", NewFormat, Width, Height);
    ClearDX12StateBeforeResize(pSwapChain);
    if (!OriginalResizeBuffers) return DXGI_ERROR_INVALID_CALL;
    originalCalled = true;
    HRESULT hr = OriginalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
    outHr = hr;
    if (SUCCEEDED(hr)) {
        Dx12LifecycleManager::Get().NotifyResizeComplete();
    }
    return hr;
}

HRESULT __stdcall hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkResizeBuffersInternal(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX12Hook: SEH hardware exception caught in hkResizeBuffers! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalResizeBuffers) {
            return OriginalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        }
        return outHr;
    }
}

static HRESULT hkResizeBuffers1Internal(IDXGISwapChain3* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags, const UINT* pCreationNodeMask, IUnknown* const* ppPresentQueue, bool& originalCalled, HRESULT& outHr) {
    LOG_INFO("DX12Hook: hkResizeBuffers1 requested format %d (%ux%u)", NewFormat, Width, Height);
    ClearDX12StateBeforeResize(pSwapChain);
    if (!OriginalResizeBuffers1) return DXGI_ERROR_INVALID_CALL;
    originalCalled = true;
    HRESULT hr = OriginalResizeBuffers1(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags, pCreationNodeMask, ppPresentQueue);
    outHr = hr;
    if (SUCCEEDED(hr)) {
        Dx12LifecycleManager::Get().NotifyResizeComplete();
    }
    return hr;
}

HRESULT __stdcall hkResizeBuffers1(IDXGISwapChain3* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags, const UINT* pCreationNodeMask, IUnknown* const* ppPresentQueue) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkResizeBuffers1Internal(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags, pCreationNodeMask, ppPresentQueue, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX12Hook: SEH hardware exception caught in hkResizeBuffers1! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalResizeBuffers1) {
            return OriginalResizeBuffers1(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags, pCreationNodeMask, ppPresentQueue);
        }
        return outHr;
    }
}

void __stdcall hkCreateRenderTargetView(ID3D12Device* pDevice, ID3D12Resource* pResource, const D3D12_RENDER_TARGET_VIEW_DESC* pDesc, D3D12_CPU_DESCRIPTOR_HANDLE DestDescriptor) {
    if (pDevice && g_rtvDescriptorIncrement.load(std::memory_order_relaxed) == 0) {
        __try {
            g_rtvDescriptorIncrement.store(
                pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV),
                std::memory_order_relaxed);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (pResource) {
        DX12BarrierBridge::TrackLiveResource(pResource);
    }
    if (pResource && DestDescriptor.ptr != 0) {
        DX12UiSurfaceBridge::RegisterRtvDescriptor(pDevice, DestDescriptor, pResource, pDesc);
    }
    if (OriginalCreateRenderTargetView) {
        OriginalCreateRenderTargetView(pDevice, pResource, pDesc, DestDescriptor);
    }
}

void __stdcall hkCreateDepthStencilView(ID3D12Device* pDevice, ID3D12Resource* pResource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc, D3D12_CPU_DESCRIPTOR_HANDLE DestDescriptor) {
    if (pResource) {
        DX12BarrierBridge::TrackLiveResource(pResource);
    }
    Dx12DescriptorTracker::Get().RegisterDescriptor(pDevice, DestDescriptor, pResource, pDesc);
    if (OriginalCreateDepthStencilView) {
        OriginalCreateDepthStencilView(pDevice, pResource, pDesc, DestDescriptor);
    }
}

static void TrackCopiedDescriptorRanges(
    ID3D12Device* pDevice,
    UINT NumDestDescriptorRanges,
    const D3D12_CPU_DESCRIPTOR_HANDLE* pDestDescriptorRangeStarts,
    const UINT* pDestDescriptorRangeSizes,
    UINT NumSrcDescriptorRanges,
    const D3D12_CPU_DESCRIPTOR_HANDLE* pSrcDescriptorRangeStarts,
    const UINT* pSrcDescriptorRangeSizes,
    D3D12_DESCRIPTOR_HEAP_TYPE heapType)
{
    if (!pDevice || !pDestDescriptorRangeStarts || !pSrcDescriptorRangeStarts) return;
    if (NumDestDescriptorRanges == 0 || NumSrcDescriptorRanges == 0) return;

    const SIZE_T increment = pDevice->GetDescriptorHandleIncrementSize(heapType);
    UINT dstRange = 0, dstOffset = 0;
    UINT srcRange = 0, srcOffset = 0;

    while (dstRange < NumDestDescriptorRanges && srcRange < NumSrcDescriptorRanges) {
        const UINT dstLen = pDestDescriptorRangeSizes ? pDestDescriptorRangeSizes[dstRange] : 1;
        const UINT srcLen = pSrcDescriptorRangeSizes ? pSrcDescriptorRangeSizes[srcRange] : 1;
        if (dstOffset >= dstLen) { dstRange++; dstOffset = 0; continue; }
        if (srcOffset >= srcLen) { srcRange++; srcOffset = 0; continue; }

        D3D12_CPU_DESCRIPTOR_HANDLE dst = pDestDescriptorRangeStarts[dstRange];
        dst.ptr += static_cast<SIZE_T>(dstOffset) * increment;
        D3D12_CPU_DESCRIPTOR_HANDLE src = pSrcDescriptorRangeStarts[srcRange];
        src.ptr += static_cast<SIZE_T>(srcOffset) * increment;
        if (heapType == D3D12_DESCRIPTOR_HEAP_TYPE_DSV) {
            Dx12DescriptorTracker::Get().CopyDescriptor(dst, src);
        } else if (heapType == D3D12_DESCRIPTOR_HEAP_TYPE_RTV) {
            DX12UiSurfaceBridge::CopyRtvDescriptor(dst, src);
        }

        dstOffset++;
        srcOffset++;
    }
}

void __stdcall hkCopyDescriptors(ID3D12Device* pDevice, UINT NumDestDescriptorRanges, const D3D12_CPU_DESCRIPTOR_HANDLE* pDestDescriptorRangeStarts, const UINT* pDestDescriptorRangeSizes, UINT NumSrcDescriptorRanges, const D3D12_CPU_DESCRIPTOR_HANDLE* pSrcDescriptorRangeStarts, const UINT* pSrcDescriptorRangeSizes, D3D12_DESCRIPTOR_HEAP_TYPE DescriptorHeapsType) {
    if ((DescriptorHeapsType == D3D12_DESCRIPTOR_HEAP_TYPE_DSV || DescriptorHeapsType == D3D12_DESCRIPTOR_HEAP_TYPE_RTV) && pDevice) {
        __try {
            TrackCopiedDescriptorRanges(
                pDevice,
                NumDestDescriptorRanges, pDestDescriptorRangeStarts, pDestDescriptorRangeSizes,
                NumSrcDescriptorRanges, pSrcDescriptorRangeStarts, pSrcDescriptorRangeSizes,
                DescriptorHeapsType);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalCopyDescriptors) {
        OriginalCopyDescriptors(pDevice, NumDestDescriptorRanges, pDestDescriptorRangeStarts, pDestDescriptorRangeSizes, NumSrcDescriptorRanges, pSrcDescriptorRangeStarts, pSrcDescriptorRangeSizes, DescriptorHeapsType);
    }
}

void __stdcall hkCopyDescriptorsSimple(ID3D12Device* pDevice, UINT NumDescriptors, D3D12_CPU_DESCRIPTOR_HANDLE DestDescriptorRangeStart, D3D12_CPU_DESCRIPTOR_HANDLE SrcDescriptorRangeStart, D3D12_DESCRIPTOR_HEAP_TYPE DescriptorHeapsType) {
    if (pDevice && NumDescriptors > 0 &&
        (DescriptorHeapsType == D3D12_DESCRIPTOR_HEAP_TYPE_DSV || DescriptorHeapsType == D3D12_DESCRIPTOR_HEAP_TYPE_RTV)) {
        __try {
            SIZE_T increment = pDevice->GetDescriptorHandleIncrementSize(DescriptorHeapsType);
            for (UINT i = 0; i < NumDescriptors; ++i) {
                D3D12_CPU_DESCRIPTOR_HANDLE dst = DestDescriptorRangeStart;
                dst.ptr += i * increment;
                D3D12_CPU_DESCRIPTOR_HANDLE src = SrcDescriptorRangeStart;
                src.ptr += i * increment;
                if (DescriptorHeapsType == D3D12_DESCRIPTOR_HEAP_TYPE_DSV) {
                    Dx12DescriptorTracker::Get().CopyDescriptor(dst, src);
                } else {
                    DX12UiSurfaceBridge::CopyRtvDescriptor(dst, src);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalCopyDescriptorsSimple) {
        OriginalCopyDescriptorsSimple(pDevice, NumDescriptors, DestDescriptorRangeStart, SrcDescriptorRangeStart, DescriptorHeapsType);
    }
}

static void hkExecuteCommandListsInternal(ID3D12CommandQueue* pCommandQueue, UINT NumCommandLists, ID3D12CommandList* const* ppCommandLists, bool& originalCalled) {
    D3D12_COMMAND_LIST_TYPE queueType = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (pCommandQueue && vrinject::seh::IsValidMemoryPointer(pCommandQueue)) {
        D3D12_COMMAND_QUEUE_DESC desc = pCommandQueue->GetDesc();
        queueType = desc.Type;
        if (!DXGIFactoryHook::GetCapturedCommandQueue().Get() && desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            DXGIFactoryHook::SetCapturedCommandQueue(pCommandQueue);
        }
    }
    if (NumCommandLists > 0 && ppCommandLists) {
        if (auto* scanner = SubsystemContext::Get().GetUniversalScanner()) {
            scanner->ProcessPendingBoundConstantBuffers();
        }
        DX12BarrierBridge::CommitCommandLists(queueType, NumCommandLists, ppCommandLists);
    }
    if (OriginalExecuteCommandLists) {
        originalCalled = true;
        OriginalExecuteCommandLists(pCommandQueue, NumCommandLists, ppCommandLists);
    }
}

void __stdcall hkExecuteCommandLists(ID3D12CommandQueue* pCommandQueue, UINT NumCommandLists, ID3D12CommandList* const* ppCommandLists) {
    bool originalCalled = false;
    __try {
        hkExecuteCommandListsInternal(pCommandQueue, NumCommandLists, ppCommandLists, originalCalled);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX12Hook: SEH hardware exception caught in hkExecuteCommandLists! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalExecuteCommandLists) {
            OriginalExecuteCommandLists(pCommandQueue, NumCommandLists, ppCommandLists);
        }
    }
}

static bool ShouldAllowDsvCandidate(const GraphicsResourceIdentity& identity) {
    if (!Dx12DescriptorTracker::Get().HasObservedReadableBarrierDepth()) {
        return true;
    }
    D3D12_RESOURCE_STATES st{};
    auto* res = reinterpret_cast<ID3D12Resource*>(identity.nativeHandle);
    return res && DX12BarrierBridge::QueryTrackedResourceState(res, 0, st) == DX12TrackedStateStatus::Known;
}

void __stdcall hkResourceBarrier(ID3D12GraphicsCommandList* pCommandList, UINT NumBarriers, const D3D12_RESOURCE_BARRIER* pBarriers) {
    if (pCommandList && NumBarriers > 0 && pBarriers) {
        __try {
            DX12UiSurfaceBridge::OnPreResourceBarriers(
                pCommandList, NumBarriers, pBarriers,
                OriginalResourceBarrier, OriginalClearRenderTargetView);
            DX12BarrierBridge::RecordResourceBarriers(pCommandList, NumBarriers, pBarriers);
            if (auto* collector = SubsystemContext::Get().GetDepthCandidateCollector()) {
                for (UINT i = 0; i < NumBarriers; ++i) {
                    const D3D12_RESOURCE_BARRIER& b = pBarriers[i];
                    if (b.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && b.Transition.pResource &&
                        ((b.Transition.StateBefore | b.Transition.StateAfter) &
                         (D3D12_RESOURCE_STATE_DEPTH_WRITE | D3D12_RESOURCE_STATE_DEPTH_READ)) != 0) {
                        GraphicsResourceIdentity depthId{};
                        bool isDepthToSrv = false;
                        if (Dx12DescriptorTracker::Get().ObserveDepthTransitionBarrier(
                                b.Transition.pResource, b.Transition.StateBefore, b.Transition.StateAfter,
                                depthId, isDepthToSrv)) {
                            DX12BarrierBridge::TrackLiveResource(b.Transition.pResource);
                            collector->OnOMSetRenderTargets(depthId);
                            if (isDepthToSrv) {
                                collector->OnOMSetRenderTargets(depthId);
                            }
                        }
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalResourceBarrier) {
        OriginalResourceBarrier(pCommandList, NumBarriers, pBarriers);
    }
}

HRESULT __stdcall hkCommandListReset(ID3D12GraphicsCommandList* pCommandList, ID3D12CommandAllocator* pAllocator, ID3D12PipelineState* pInitialState) {
    if (pCommandList) {
        __try {
            DX12BarrierBridge::RecordCommandListReset(pCommandList);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return OriginalCommandListReset ? OriginalCommandListReset(pCommandList, pAllocator, pInitialState) : E_FAIL;
}

#ifdef __ID3D12GraphicsCommandList7_INTERFACE_DEFINED__
void __stdcall hkEnhancedBarrier(ID3D12GraphicsCommandList7* pCommandList, UINT32 NumBarrierGroups, const D3D12_BARRIER_GROUP* pBarrierGroups) {
    DX12BarrierBridge::RecordEnhancedBarrierActivity();
    if (NumBarrierGroups > 0 && pBarrierGroups) {
        __try {
            for (UINT32 g = 0; g < NumBarrierGroups; ++g) {
                if (pBarrierGroups[g].Type == D3D12_BARRIER_TYPE_TEXTURE && pBarrierGroups[g].pTextureBarriers) {
                    for (UINT32 t = 0; t < pBarrierGroups[g].NumBarriers; ++t) {
                        DX12BarrierBridge::MarkResourceEnhancedBarriersUsed(pBarrierGroups[g].pTextureBarriers[t].pResource);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalEnhancedBarrier) {
        OriginalEnhancedBarrier(pCommandList, NumBarrierGroups, pBarrierGroups);
    }
}
#endif

void __stdcall hkDrawIndexedInstanced(ID3D12GraphicsCommandList* pCommandList, UINT IndexCountPerInstance, UINT InstanceCount, UINT StartIndexLocation, INT BaseVertexLocation, UINT StartInstanceLocation) {
    if (IndexCountPerInstance >= 3u && InstanceCount >= 1u) {
        DX12BarrierBridge::RecordDrawIndexed();
    }
    if (OriginalDrawIndexedInstanced) {
        OriginalDrawIndexedInstanced(pCommandList, IndexCountPerInstance, InstanceCount, StartIndexLocation, BaseVertexLocation, StartInstanceLocation);
    }
}

void __stdcall hkExecuteIndirect(ID3D12GraphicsCommandList* pCommandList, ID3D12CommandSignature* pCommandSignature, UINT MaxCommandCount, ID3D12Resource* pArgumentBuffer, UINT64 ArgumentBufferOffset, ID3D12Resource* pCountBuffer, UINT64 CountBufferOffset) {
    if (MaxCommandCount >= 1u) {
        DX12BarrierBridge::RecordDrawIndexed();
    }
    if (OriginalExecuteIndirect) {
        OriginalExecuteIndirect(pCommandList, pCommandSignature, MaxCommandCount, pArgumentBuffer, ArgumentBufferOffset, pCountBuffer, CountBufferOffset);
    }
}

#ifdef __ID3D12GraphicsCommandList4_INTERFACE_DEFINED__
void __stdcall hkBeginRenderPass(ID3D12GraphicsCommandList4* pCommandList, UINT NumRenderTargets, const D3D12_RENDER_PASS_RENDER_TARGET_DESC* pRenderTargets, const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC* pDepthStencil, D3D12_RENDER_PASS_FLAGS Flags) {
    const bool hasDepth = (pDepthStencil && pDepthStencil->cpuDescriptor.ptr != 0);
    if (hasDepth) {
        __try {
            GraphicsResourceIdentity identity;
            if (Dx12DescriptorTracker::Get().ResolveDescriptor(pDepthStencil->cpuDescriptor, identity) &&
                ShouldAllowDsvCandidate(identity)) {
                if (auto* collector = SubsystemContext::Get().GetDepthCandidateCollector()) {
                    collector->OnOMSetRenderTargets(identity);
                    if (pDepthStencil->DepthBeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR) {
                        DX12BarrierBridge::RecordDepthClear();
                        collector->OnClearDepthStencilView(identity, pDepthStencil->DepthBeginningAccess.Clear.ClearValue.DepthStencil.Depth);
                    }
                }
            } else if (pDepthStencil->DepthBeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR) {
                DX12BarrierBridge::RecordDepthClear();
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (NumRenderTargets > 0 && pRenderTargets) {
        __try {
            const UINT count = (NumRenderTargets < 4u) ? NumRenderTargets : 4u;
            for (UINT i = 0; i < count; ++i) {
                const auto& rt = pRenderTargets[i];
                if (rt.cpuDescriptor.ptr == 0) continue;
                const bool clearedTransparent =
                    (rt.BeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR) &&
                    (rt.BeginningAccess.Clear.ClearValue.Color[3] <= 0.01f);
                if (!hasDepth || clearedTransparent) {
                    DX12UiSurfaceBridge::OnRenderPassTargetBound(rt.cpuDescriptor, hasDepth, clearedTransparent);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalBeginRenderPass) {
        OriginalBeginRenderPass(pCommandList, NumRenderTargets, pRenderTargets, pDepthStencil, Flags);
    }
}
#endif

void __stdcall hkOMSetRenderTargets(ID3D12GraphicsCommandList* pCommandList, UINT NumRenderTargetDescriptors, const D3D12_CPU_DESCRIPTOR_HANDLE* pRenderTargetDescriptors, BOOL RTsSingleHandleToDescriptorRange, const D3D12_CPU_DESCRIPTOR_HANDLE* pDepthStencilDescriptor) {
    if (pDepthStencilDescriptor && pDepthStencilDescriptor->ptr != 0) {
        GraphicsResourceIdentity identity;
        if (Dx12DescriptorTracker::Get().ResolveDescriptor(*pDepthStencilDescriptor, identity) &&
            ShouldAllowDsvCandidate(identity)) {
            if (auto* collector = SubsystemContext::Get().GetDepthCandidateCollector()) {
                collector->OnOMSetRenderTargets(identity);
            }
        }
    } else if (NumRenderTargetDescriptors > 0 && pRenderTargetDescriptors) {
        __try {
            DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(
                NumRenderTargetDescriptors,
                pRenderTargetDescriptors,
                RTsSingleHandleToDescriptorRange != FALSE,
                g_rtvDescriptorIncrement.load(std::memory_order_relaxed));
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalOMSetRenderTargets) {
        OriginalOMSetRenderTargets(pCommandList, NumRenderTargetDescriptors, pRenderTargetDescriptors, RTsSingleHandleToDescriptorRange, pDepthStencilDescriptor);
    }
}

void __stdcall hkClearDepthStencilView(ID3D12GraphicsCommandList* pCommandList, D3D12_CPU_DESCRIPTOR_HANDLE DepthStencilView, D3D12_CLEAR_FLAGS ClearFlags, FLOAT Depth, UINT8 Stencil, UINT NumRects, const D3D12_RECT* pRects) {
    DX12BarrierBridge::RecordDepthClear();
    if (DepthStencilView.ptr != 0) {
        GraphicsResourceIdentity identity;
        if (Dx12DescriptorTracker::Get().ResolveDescriptor(DepthStencilView, identity) &&
            ShouldAllowDsvCandidate(identity)) {
            if (auto* collector = SubsystemContext::Get().GetDepthCandidateCollector()) {
                collector->OnClearDepthStencilView(identity, Depth);
            }
        }
    }
    if (OriginalClearDepthStencilView) {
        OriginalClearDepthStencilView(pCommandList, DepthStencilView, ClearFlags, Depth, Stencil, NumRects, pRects);
    }
}

void __stdcall hkClearRenderTargetView(ID3D12GraphicsCommandList* pCommandList, D3D12_CPU_DESCRIPTOR_HANDLE RenderTargetView, const FLOAT ColorRGBA[4], UINT NumRects, const D3D12_RECT* pRects) {
    if (RenderTargetView.ptr != 0 && ColorRGBA) {
        __try {
            DX12UiSurfaceBridge::OnClearRenderTargetView(RenderTargetView, ColorRGBA);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (OriginalClearRenderTargetView) {
        OriginalClearRenderTargetView(pCommandList, RenderTargetView, ColorRGBA, NumRects, pRects);
    }
}


bool Initialize() {
    LOG_INFO("DX12Hook: Initialize started");
    // BUG-01/02: HookManager owns MinHook lifecycle (no redundant MH_Initialize here).
    if (const auto* cfg = SubsystemContext::Get().GetConfig()) {
        DX12DredDiagnostics::EnableDredIfConfigured(cfg->GetConfig().enableDredDiagnostics);
    }

    // Create dummy window and swapchain to get vtables (suppress DXGIFactoryHook dummy queue capture, HIGH-12)
    DXGIFactoryHook::ScopedCaptureSuppression suppressCapture;
    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_HREDRAW | CS_VREDRAW, DefWindowProcA, 0, 0, GetModuleHandle(nullptr), NULL, NULL, NULL, NULL, "VRInjectDummyDX12", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "Dummy", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);

    ID3D12Device* pDevice = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&pDevice))) {
        LOG_ERROR("DX12Hook: D3D12CreateDevice failed");
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    ID3D12CommandQueue* pCommandQueue = nullptr;
    if (FAILED(pDevice->CreateCommandQueue(&queueDesc, __uuidof(ID3D12CommandQueue), (void**)&pCommandQueue)) || !pCommandQueue) {
        LOG_ERROR("DX12Hook: CreateCommandQueue failed");
        pDevice->Release();
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    IDXGIFactory4* dxgiFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory))) || !dxgiFactory) {
        LOG_ERROR("DX12Hook: CreateDXGIFactory1 failed");
        pCommandQueue->Release();
        pDevice->Release();
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC sd0 = {};
    sd0.BufferCount = 2;
    sd0.BufferDesc.Width = 100;
    sd0.BufferDesc.Height = 100;
    sd0.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd0.BufferDesc.RefreshRate.Numerator = 60;
    sd0.BufferDesc.RefreshRate.Denominator = 1;
    sd0.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd0.OutputWindow = hwnd;
    sd0.SampleDesc.Count = 1;
    sd0.Windowed = TRUE;
    sd0.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    IDXGISwapChain* pSwapChain = nullptr;
    if (FAILED(DXGIFactoryHook::InvokeRawCreateSwapChain(dxgiFactory, pCommandQueue, &sd0, &pSwapChain))) {
        LOG_ERROR("DX12Hook: CreateSwapChain failed");
        dxgiFactory->Release();
        pCommandQueue->Release();
        pDevice->Release();
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }
    if (!pSwapChain) {
        dxgiFactory->Release();
        pCommandQueue->Release();
        pDevice->Release();
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }
    IDXGISwapChain* pSwapChain0 = pSwapChain;

    HWND hwnd2 = CreateWindowExA(0, wc.lpszClassName, "Dummy2", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.BufferCount = 2;
    sd.Width = 100;
    sd.Height = 100;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.SampleDesc.Count = 1;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    IDXGISwapChain1* pSwapChain1 = nullptr;
    if (FAILED(DXGIFactoryHook::InvokeRawCreateSwapChainForHwnd(dxgiFactory, pCommandQueue, hwnd2, &sd, nullptr, nullptr, &pSwapChain1)) || !pSwapChain1) {
        LOG_ERROR("DX12Hook: CreateSwapChainForHwnd failed");
        pSwapChain0->Release();
        dxgiFactory->Release();
        pCommandQueue->Release();
        pDevice->Release();
        // FIX #16: Destroy hwnd2 on this error path too.
        DestroyWindow(hwnd2);
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }


    void** pSwapChain0Vtable = *reinterpret_cast<void***>(pSwapChain0);
    void** pSwapChain1Vtable = *reinterpret_cast<void***>(pSwapChain1);
    void** pCommandQueueVtable = *reinterpret_cast<void***>(pCommandQueue);

    // Create a committed resource to get the ID3D12Resource vtable
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC resDesc = {};
    resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resDesc.Width = 256;
    resDesc.Height = 1;
    resDesc.DepthOrArraySize = 1;
    resDesc.MipLevels = 1;
    resDesc.Format = DXGI_FORMAT_UNKNOWN;
    resDesc.SampleDesc.Count = 1;
    resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* pDummyResource = nullptr;
    if (FAILED(pDevice->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&pDummyResource))) {
        pDummyResource = nullptr;
    }

    void* present0Address = pSwapChain0Vtable[8];
    void* resizeBuffersAddress = pSwapChain0Vtable[13];
    void* present1Address = pSwapChain1Vtable[8];
    void* present1ExAddress = pSwapChain1Vtable[22];
    void* resizeBuffers1Address = nullptr;
    
    // Check if IDXGISwapChain3 is supported
    IDXGISwapChain3* pSwapChain3 = nullptr;
    if (pSwapChain1 && SUCCEEDED(pSwapChain1->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&pSwapChain3))) {
        void** pSwapChain3Vtable = *reinterpret_cast<void***>(pSwapChain3);
        resizeBuffers1Address = pSwapChain3Vtable[39];
        pSwapChain3->Release();
    }
    void* executeCommandListsAddress = pCommandQueueVtable[10];
    
    g_collectedReleaseTargetCountDX12 = 0;
    for (size_t i = 0; i < kMaxResourceReleaseHooks; ++i) {
        g_collectedReleaseTargetsDX12[i] = nullptr;
    }
    auto collectReleaseTarget = [](ID3D12Resource* res) {
        if (!res || g_collectedReleaseTargetCountDX12 >= kMaxResourceReleaseHooks) {
            return;
        }
        void** vtable = *reinterpret_cast<void***>(res);
        if (!vtable) {
            return;
        }
        void* releaseFn = vtable[2];
        if (!releaseFn) {
            return;
        }
        for (size_t i = 0; i < g_collectedReleaseTargetCountDX12; ++i) {
            if (g_collectedReleaseTargetsDX12[i] == releaseFn) {
                return;
            }
        }
        g_collectedReleaseTargetsDX12[g_collectedReleaseTargetCountDX12++] = releaseFn;
    };

    ID3D12Resource* pDummyBackBuffer = nullptr;
    if (SUCCEEDED(pSwapChain0->GetBuffer(0, IID_PPV_ARGS(&pDummyBackBuffer))) && pDummyBackBuffer) {
        collectReleaseTarget(pDummyBackBuffer);
        pDummyBackBuffer->Release();
    }

    pSwapChain0->Release();
    pSwapChain1->Release();
    dxgiFactory->Release();
    void* mapAddress = nullptr;
    void* unmapAddress = nullptr;
    if (pDummyResource) {
        void** pResourceVtable = *reinterpret_cast<void***>(pDummyResource);
        mapAddress = pResourceVtable[8];
        unmapAddress = pResourceVtable[9];
        collectReleaseTarget(pDummyResource);
        pDummyResource->Release();
    }
    if (pDevice) {
        D3D12_HEAP_DESC heapDesc = {};
        heapDesc.SizeInBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        heapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        heapDesc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        heapDesc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;

        D3D12_RESOURCE_DESC probeBufferDesc = {};
        probeBufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        probeBufferDesc.Alignment = 0;
        probeBufferDesc.Width = 256;
        probeBufferDesc.Height = 1;
        probeBufferDesc.DepthOrArraySize = 1;
        probeBufferDesc.MipLevels = 1;
        probeBufferDesc.Format = DXGI_FORMAT_UNKNOWN;
        probeBufferDesc.SampleDesc = {1, 0};
        probeBufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        probeBufferDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

        ID3D12Heap* pDummyHeap = nullptr;
        if (SUCCEEDED(pDevice->CreateHeap(&heapDesc, IID_PPV_ARGS(&pDummyHeap))) && pDummyHeap) {
            ID3D12Resource* pPlacedRes = nullptr;
            if (SUCCEEDED(pDevice->CreatePlacedResource(
                    pDummyHeap, 0, &probeBufferDesc, D3D12_RESOURCE_STATE_COMMON,
                    nullptr, IID_PPV_ARGS(&pPlacedRes))) && pPlacedRes) {
                collectReleaseTarget(pPlacedRes);
                pPlacedRes->Release();
            }
            pDummyHeap->Release();
        }

        D3D12_RESOURCE_DESC reservedDesc = probeBufferDesc;
        reservedDesc.Width = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        ID3D12Resource* pReservedRes = nullptr;
        if (SUCCEEDED(pDevice->CreateReservedResource(
                &reservedDesc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&pReservedRes))) && pReservedRes) {
            collectReleaseTarget(pReservedRes);
            pReservedRes->Release();
        }
    }

    // Extract Command List VTable for Reset, DrawIndexedInstanced, ExecuteIndirect, ResourceBarrier, OMSetRenderTargets, ClearDepthStencilView, ClearRenderTargetView, BeginRenderPass
    void* commandListResetAddress = nullptr;
    void* drawIndexedInstancedAddress = nullptr;
    void* setGraphicsRootCbvAddress = nullptr;
    void* executeIndirectAddress = nullptr;
    void* resourceBarrierAddress = nullptr;
    void* omSetRenderTargetsAddress = nullptr;
    void* clearDepthStencilViewAddress = nullptr;
    void* clearRenderTargetViewAddress = nullptr;
    void* beginRenderPassAddress = nullptr;
    void* enhancedBarrierAddress = nullptr;
    ID3D12CommandAllocator* pAllocator = nullptr;
    if (SUCCEEDED(pDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&pAllocator))) {
        ID3D12GraphicsCommandList* pCommandList = nullptr;
        if (SUCCEEDED(pDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, pAllocator, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&pCommandList))) {
            void** pCommandListVtable = *reinterpret_cast<void***>(pCommandList);
            commandListResetAddress = pCommandListVtable[10];      // Reset
            drawIndexedInstancedAddress = pCommandListVtable[13];  // DrawIndexedInstanced
            resourceBarrierAddress = pCommandListVtable[26];       // ResourceBarrier
            setGraphicsRootCbvAddress = pCommandListVtable[38];    // SetGraphicsRootConstantBufferView (d3d12.h verified)
            omSetRenderTargetsAddress = pCommandListVtable[46];    // OMSetRenderTargets
            clearDepthStencilViewAddress = pCommandListVtable[47]; // ClearDepthStencilView
            clearRenderTargetViewAddress = pCommandListVtable[48]; // ClearRenderTargetView (verified in Windows SDK d3d12.h)
            executeIndirectAddress = pCommandListVtable[59];       // ExecuteIndirect
#ifdef __ID3D12GraphicsCommandList4_INTERFACE_DEFINED__
            ID3D12GraphicsCommandList4* pCommandList4 = nullptr;
            if (SUCCEEDED(pCommandList->QueryInterface(__uuidof(ID3D12GraphicsCommandList4), (void**)&pCommandList4)) && pCommandList4) {
                void** pCl4Vtable = *reinterpret_cast<void***>(pCommandList4);
                beginRenderPassAddress = pCl4Vtable[68]; // BeginRenderPass (verified in Windows SDK d3d12.h)
                pCommandList4->Release();
                LOG_INFO("DX12Hook: ID3D12GraphicsCommandList4 BeginRenderPass detected on system runtime.");
            }
#endif
#ifdef __ID3D12GraphicsCommandList7_INTERFACE_DEFINED__
            ID3D12GraphicsCommandList7* pCommandList7 = nullptr;
            if (SUCCEEDED(pCommandList->QueryInterface(__uuidof(ID3D12GraphicsCommandList7), (void**)&pCommandList7)) && pCommandList7) {
                void** pCl7Vtable = *reinterpret_cast<void***>(pCommandList7);
                enhancedBarrierAddress = pCl7Vtable[80]; // Barrier
                pCommandList7->Release();
                LOG_INFO("DX12Hook: ID3D12GraphicsCommandList7 Enhanced Barriers detected on system runtime.");
            }
#endif
            pCommandList->Release();
        }
        pAllocator->Release();
    }

    void** pDeviceVtable = *reinterpret_cast<void***>(pDevice);
    void* createRenderTargetViewAddress = pDeviceVtable[20]; // CreateRenderTargetView (verified in Windows SDK d3d12.h)
    void* createDepthStencilViewAddress = pDeviceVtable[21];
    void* copyDescriptorsAddress = pDeviceVtable[23];
    void* copyDescriptorsSimpleAddress = pDeviceVtable[24];
    g_rtvDescriptorIncrement.store(
        pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV),
        std::memory_order_relaxed);

    pCommandQueue->Release();
    pDevice->Release();
    DestroyWindow(hwnd);
    DestroyWindow(hwnd2);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);

    // FIX #5: Validate hook target addresses are within a known D3D/DXGI module before hooking.
    // This prevents hooking a VTable proxy installed by another overlay or anti-cheat.
    auto IsValidHookTarget = [](void* addr) -> bool {
        if (!addr) return false;
        HMODULE hMod = nullptr;
        // GetModuleHandleExA with GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS gives us the
        // owning module of any address, without incrementing the reference count.
        if (!GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(addr), &hMod) || !hMod) {
            LOG_WARN("DX12Hook: Hook target %p has no owning module — likely a proxy vtable, skipping.", addr);
            return false;
        }
        char modName[MAX_PATH] = {};
        GetModuleFileNameA(hMod, modName, MAX_PATH);
        // Only allow hooks into known Microsoft D3D/DXGI system DLLs, or legitimate vendor interposers.
        std::string path(modName);
        // Extract filename from path
        size_t lastSlash = path.find_last_of("\\/");
        std::string filename = (lastSlash == std::string::npos) ? path : path.substr(lastSlash + 1);
        auto toLower = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
        std::string filenameLower = toLower(filename);
        std::string pathLower = toLower(path);

        // Legitimate vendor interposers (e.g. NVIDIA Streamline framework used by Ghost of Tsushima, Spider-Man, etc.)
        if (filenameLower == "sl.interposer.dll") {
            char exePath[MAX_PATH] = {};
            if (GetModuleFileNameA(NULL, exePath, MAX_PATH)) {
                std::string exeDir(exePath);
                size_t exeSlash = exeDir.find_last_of("\\/");
                if (exeSlash != std::string::npos) {
                    exeDir = exeDir.substr(0, exeSlash + 1);
                }
                std::string exeDirLower = toLower(exeDir);
                if (pathLower.rfind(exeDirLower, 0) == 0 && GetProcAddress(hMod, "slInit") != nullptr) {
                    LOG_INFO("DX12Hook: Verified legitimate NVIDIA Streamline interposer at '%s'. Allowing hook target.", modName);
                    return true;
                }
            }
            LOG_WARN("DX12Hook: Found 'sl.interposer.dll' at '%s' but failed validation against application directory — skipping.", modName);
            return false;
        }
        
        // Exact matches for known system DLLs (case-insensitive)
        if (filenameLower != "d3d12.dll" &&
            filenameLower != "d3d12core.dll" &&
            filenameLower != "dxgi.dll" &&
            filenameLower != "d3d11.dll") {
            LOG_WARN("DX12Hook: Hook target %p is in '%s', not a known D3D/DXGI system DLL — skipping.", addr, modName);
            return false;
        }

        // Hardening: Verify the DLL resides strictly in the Windows system directory to block local proxy DLL hijacks
        char sysDir[MAX_PATH] = {};
        if (GetSystemDirectoryA(sysDir, MAX_PATH)) {
            std::string sysPathLower = toLower(sysDir);
            if (pathLower.rfind(sysPathLower, 0) != 0) {
                // Check if this is Microsoft Agility SDK D3D12Core.dll located within the game directory
                if (filenameLower == "d3d12core.dll") {
                    char exePath[MAX_PATH] = {};
                    if (GetModuleFileNameA(NULL, exePath, MAX_PATH)) {
                        std::string exeDir(exePath);
                        size_t exeSlash = exeDir.find_last_of("\\/");
                        if (exeSlash != std::string::npos) {
                            exeDir = exeDir.substr(0, exeSlash + 1);
                        }
                        std::string exeDirLower = toLower(exeDir);
                        if (pathLower.rfind(exeDirLower, 0) == 0 &&
                            (GetProcAddress(hMod, "D3D12SDKVersion") != nullptr || GetProcAddress(hMod, "D3D12GetInterface") != nullptr)) {
                            LOG_INFO("DX12Hook: Verified Microsoft Agility SDK '%s' at '%s'. Allowing hook target.", filename.c_str(), modName);
                            return true;
                        }
                    }
                }
                LOG_WARN("DX12Hook: Hook target %p resides in '%s', which is outside Windows system directory '%s' — skipping.", addr, modName, sysDir);
                return false;
            }
        }
        return true;
    };

    if (IsValidHookTarget(executeCommandListsAddress) &&
        MH_CreateHook(executeCommandListsAddress, (void*)hkExecuteCommandLists, (void**)&OriginalExecuteCommandLists) == MH_OK) {
        g_targetExecuteCommandLists = executeCommandListsAddress;
    } else {
        LOG_ERROR("MH_CreateHook failed for DX12 ExecuteCommandLists");
    }

    if (IsValidHookTarget(createRenderTargetViewAddress) &&
        MH_CreateHook(createRenderTargetViewAddress, (void*)hkCreateRenderTargetView, (void**)&OriginalCreateRenderTargetView) == MH_OK) {
        g_targetCreateRenderTargetView = createRenderTargetViewAddress;
    }
    if (IsValidHookTarget(createDepthStencilViewAddress) &&
        MH_CreateHook(createDepthStencilViewAddress, (void*)hkCreateDepthStencilView, (void**)&OriginalCreateDepthStencilView) == MH_OK) {
        g_targetCreateDepthStencilView = createDepthStencilViewAddress;
    }
    if (IsValidHookTarget(copyDescriptorsAddress) &&
        MH_CreateHook(copyDescriptorsAddress, (void*)hkCopyDescriptors, (void**)&OriginalCopyDescriptors) == MH_OK) {
        g_targetCopyDescriptors = copyDescriptorsAddress;
    }
    if (IsValidHookTarget(copyDescriptorsSimpleAddress) &&
        MH_CreateHook(copyDescriptorsSimpleAddress, (void*)hkCopyDescriptorsSimple, (void**)&OriginalCopyDescriptorsSimple) == MH_OK) {
        g_targetCopyDescriptorsSimple = copyDescriptorsSimpleAddress;
    }

    if (IsValidHookTarget(drawIndexedInstancedAddress) &&
        MH_CreateHook(drawIndexedInstancedAddress, (void*)hkDrawIndexedInstanced, (void**)&OriginalDrawIndexedInstanced) == MH_OK) {
        g_targetDrawIndexedInstanced = drawIndexedInstancedAddress;
    } else {
        LOG_ERROR("DX12Hook: MH_CreateHook failed for DrawIndexedInstanced");
    }

    if (executeIndirectAddress && IsValidHookTarget(executeIndirectAddress) &&
        MH_CreateHook(executeIndirectAddress, (void*)hkExecuteIndirect, (void**)&OriginalExecuteIndirect) == MH_OK) {
        g_targetExecuteIndirect = executeIndirectAddress;
    }

#ifdef __ID3D12GraphicsCommandList4_INTERFACE_DEFINED__
    if (beginRenderPassAddress && IsValidHookTarget(beginRenderPassAddress) &&
        MH_CreateHook(beginRenderPassAddress, (void*)hkBeginRenderPass, (void**)&OriginalBeginRenderPass) == MH_OK) {
        g_targetBeginRenderPass = beginRenderPassAddress;
    }
#endif

    if (IsValidHookTarget(omSetRenderTargetsAddress) &&
        MH_CreateHook(omSetRenderTargetsAddress, (void*)hkOMSetRenderTargets, (void**)&OriginalOMSetRenderTargets) == MH_OK) {
        g_targetOMSetRenderTargets = omSetRenderTargetsAddress;
    } else {
        LOG_ERROR("DX12Hook: MH_CreateHook failed for OMSetRenderTargets");
    }

    if (IsValidHookTarget(clearDepthStencilViewAddress) &&
        MH_CreateHook(clearDepthStencilViewAddress, (void*)hkClearDepthStencilView, (void**)&OriginalClearDepthStencilView) == MH_OK) {
        g_targetClearDepthStencilView = clearDepthStencilViewAddress;
    } else {
        LOG_ERROR("DX12Hook: MH_CreateHook failed for ClearDepthStencilView");
    }

    if (clearRenderTargetViewAddress && IsValidHookTarget(clearRenderTargetViewAddress) &&
        MH_CreateHook(clearRenderTargetViewAddress, (void*)hkClearRenderTargetView, (void**)&OriginalClearRenderTargetView) == MH_OK) {
        g_targetClearRenderTargetView = clearRenderTargetViewAddress;
    } else {
        LOG_WARN("DX12Hook: MH_CreateHook skipped/failed for ClearRenderTargetView");
    }

    if (IsValidHookTarget(resourceBarrierAddress) &&
        MH_CreateHook(resourceBarrierAddress, (void*)hkResourceBarrier, (void**)&OriginalResourceBarrier) == MH_OK) {
        g_targetResourceBarrier = resourceBarrierAddress;
    } else {
        LOG_WARN("DX12Hook: MH_CreateHook skipped/failed for ResourceBarrier");
    }

    if (IsValidHookTarget(commandListResetAddress) &&
        MH_CreateHook(commandListResetAddress, (void*)hkCommandListReset, (void**)&OriginalCommandListReset) == MH_OK) {
        g_targetCommandListReset = commandListResetAddress;
    }

#ifdef __ID3D12GraphicsCommandList7_INTERFACE_DEFINED__
    if (enhancedBarrierAddress && IsValidHookTarget(enhancedBarrierAddress) &&
        MH_CreateHook(enhancedBarrierAddress, (void*)hkEnhancedBarrier, (void**)&OriginalEnhancedBarrier) == MH_OK) {
        g_targetEnhancedBarrier = enhancedBarrierAddress;
    }
#endif

    if (IsValidHookTarget(present0Address) &&
        MH_CreateHook(present0Address, (void*)hkPresentDX12, (void**)&OriginalPresentDX12) == MH_OK) {
        g_targetPresentDX12 = present0Address;
    } else {
        // DX11 hook already owns Present — it will forward DX12 swapchains to OnPresent()
        LOG_DEBUG("DX12Hook: Present already hooked (DX11 hook owns it), DX12 will rely on DX11 forwarding.");
    }

    if (IsValidHookTarget(present1ExAddress) &&
        MH_CreateHook(present1ExAddress, (void*)hkPresent1DX12, (void**)&OriginalPresent1DX12) == MH_OK) {
        g_targetPresent1DX12 = present1ExAddress;
    } else {
        LOG_DEBUG("DX12Hook: Present1 already hooked (DX11 hook owns it).");
    }

    if (IsValidHookTarget(resizeBuffersAddress) &&
        MH_CreateHook(resizeBuffersAddress, (void*)hkResizeBuffers, (void**)&OriginalResizeBuffers) == MH_OK) {
        g_targetResizeBuffers = resizeBuffersAddress;
    } else {
        LOG_DEBUG("DX12Hook: ResizeBuffers already hooked (DX11 hook owns it).");
    }

    if (IsValidHookTarget(resizeBuffers1Address) &&
        MH_CreateHook(resizeBuffers1Address, (void*)hkResizeBuffers1, (void**)&OriginalResizeBuffers1) == MH_OK) {
        g_targetResizeBuffers1 = resizeBuffers1Address;
    }

    if (setGraphicsRootCbvAddress && IsValidHookTarget(setGraphicsRootCbvAddress) &&
        MH_CreateHook(setGraphicsRootCbvAddress, (void*)hkSetGraphicsRootConstantBufferView, (void**)&OriginalSetGraphicsRootCbv) == MH_OK) {
        g_targetSetGraphicsRootCbv = setGraphicsRootCbvAddress;
    }

    g_dx12MapScanSuspended.store(false, std::memory_order_release);
    if (mapAddress && IsValidHookTarget(mapAddress) &&
        MH_CreateHook(mapAddress, (void*)hkMap, (void**)&OriginalMap) == MH_OK) {
        g_targetMapDX12 = mapAddress;
    }

    if (unmapAddress && IsValidHookTarget(unmapAddress) &&
        MH_CreateHook(unmapAddress, (void*)hkUnmap, (void**)&OriginalUnmap) == MH_OK) {
        g_targetUnmapDX12 = unmapAddress;
    }

    size_t installedReleaseHooks = 0;
    for (size_t i = 0; i < g_collectedReleaseTargetCountDX12 && i < kMaxResourceReleaseHooks; ++i) {
        void* target = g_collectedReleaseTargetsDX12[i];
        void* detour = GetResourceReleaseHookTrampoline(i);
        if (!target || !IsValidHookTarget(target) || !detour) {
            continue;
        }
        if (MH_CreateHook(target, detour, reinterpret_cast<void**>(&OriginalResourceRelease[i])) == MH_OK) {
            g_targetResourceRelease[i] = target;
            ++installedReleaseHooks;
        } else {
            LOG_WARN("DX12Hook: Failed to create Resource::Release hook slot %zu", i);
        }
    }
    const bool releaseHooksReady = (installedReleaseHooks > 0);
    g_dx12HooksActive.store(true, std::memory_order_release);
    DX12BarrierBridge::SetResourceReleaseHookActive(releaseHooksReady);
    if (releaseHooksReady) {
        LOG_INFO("DX12Hook: Armed %zu unique ID3D12Resource::Release lifetime hook(s)", installedReleaseHooks);
    }

    LOG_DEBUG("DX12Hook: Dummy Initialize success (Map/Unmap/RootCBV CBV scanner armed), waiting for DynamicHook");
    return true;
}

void Shutdown() {
    auto removeHook = [](void*& target) {
        if (target) {
            MH_DisableHook(target);
            MH_RemoveHook(target);
            target = nullptr;
        }
    };
    removeHook(g_targetExecuteCommandLists);
    removeHook(g_targetCreateRenderTargetView);
    removeHook(g_targetCreateDepthStencilView);
    removeHook(g_targetCopyDescriptors);
    removeHook(g_targetCopyDescriptorsSimple);
    removeHook(g_targetDrawIndexedInstanced);
    removeHook(g_targetExecuteIndirect);
    removeHook(g_targetOMSetRenderTargets);
    removeHook(g_targetClearDepthStencilView);
    removeHook(g_targetClearRenderTargetView);
    removeHook(g_targetResourceBarrier);
    removeHook(g_targetCommandListReset);
    removeHook(g_targetBeginRenderPass);
    removeHook(g_targetEnhancedBarrier);
    removeHook(g_targetPresentDX12);
    removeHook(g_targetPresent1DX12);
    removeHook(g_targetResizeBuffers);
    removeHook(g_targetResizeBuffers1);
    removeHook(g_targetSetGraphicsRootCbv);
    removeHook(g_targetMapDX12);
    g_dx12HooksActive.store(false, std::memory_order_release);
    g_dx12MapScanSuspended.store(false, std::memory_order_release);
    DX12BarrierBridge::SetResourceReleaseHookActive(false);

    removeHook(g_targetUnmapDX12);
    for (size_t i = 0; i < kMaxResourceReleaseHooks; ++i) {
        removeHook(g_targetResourceRelease[i]);
        OriginalResourceRelease[i] = nullptr;
        g_collectedReleaseTargetsDX12[i] = nullptr;
    }
    g_collectedReleaseTargetCountDX12 = 0;

    DX12BarrierBridge::Clear();
    DX12UiSurfaceBridge::Clear();

    {
        std::lock_guard<std::recursive_mutex> lock(g_dx12MapMutex);
        g_dx12MappedResources.clear();
    }
    g_mainSwapChain = nullptr;

    ImGuiDX12Integration::GetInstance().Shutdown();
    Dx12LifecycleManager::Get().Shutdown();
}

FrameResourcesDX12 GetCurrentFrame() {
    FrameResourcesDX12 fr;
    RenderState state = Dx12LifecycleManager::Get().GetState();
    if (state == RenderState::RUNNING) {
        fr.valid = true;
    }
    return fr;
}

void SetOnFrameCallback(OnFrameCallbackDX12 callback) {
    // Deprecated: FrameCoordinator manages callbacks now
}

bool TryGetTrackedResourceState(ID3D12Resource* resource, UINT subresource, D3D12_RESOURCE_STATES& outState) {
    return DX12BarrierBridge::TryGetTrackedResourceState(resource, subresource, outState);
}

FrameDrawTelemetry ConsumeFrameDrawTelemetry() {
    auto b = DX12BarrierBridge::ConsumeFrameDrawTelemetry();
    FrameDrawTelemetry t{};
    t.drawIndexedCount = b.drawIndexedCount;
    t.depthClearCount = b.depthClearCount;
    t.enhancedBarriersObserved = b.enhancedBarriersObserved;
    return t;
}

CbvObservationStats GetCbvObservationStats() {
    CbvObservationStats s{};
    s.mapCalls = g_statMapCalls.load(std::memory_order_relaxed);
    s.mapTracked = g_statMapTracked.load(std::memory_order_relaxed);
    s.mapSkippedReadback = g_statMapSkippedReadback.load(std::memory_order_relaxed);
    s.mapSkippedSize = g_statMapSkippedSize.load(std::memory_order_relaxed);
    s.unmapCalls = g_statUnmapCalls.load(std::memory_order_relaxed);
    s.unmapDirect = g_statUnmapDirect.load(std::memory_order_relaxed);
    s.unmapRange = g_statUnmapRange.load(std::memory_order_relaxed);
    s.unmapMissed = g_statUnmapMissed.load(std::memory_order_relaxed);
    s.rootCbvCalls = g_statRootCbvCalls.load(std::memory_order_relaxed);
    s.rootCbvMatched = g_statRootCbvMatched.load(std::memory_order_relaxed);
    s.rootCbvUnmatched = g_statRootCbvUnmatched.load(std::memory_order_relaxed);
    s.rootCbvSmallRem = g_statRootCbvSmallRem.load(std::memory_order_relaxed);
    return s;
}

void ResetBarrierTracking() {
    DX12BarrierBridge::Clear();
}

} // namespace DX12Hook
} // namespace vrinject

