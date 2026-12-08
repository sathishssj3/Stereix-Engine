#include "hooks/dx11_hook.h"
#include "core/subsystem_context.h"
#include <system_error>
#include <dxgi1_2.h>
#include "MinHook.h"
#include <mutex>
#include <atomic>
#include <memory>
#include <string>
#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <dxgi1_2.h>

#include "core/logger.h"
#include "core/seh_shield.h"
#include "core/config_manager.h"
#include "rendering/dx11/dx11_lifecycle_manager.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/vulkan/vulkan_lifecycle_manager.h"
#include "core/diagnostic_context.h"
#include "core/subsystem_context.h"
#include "core/frame_coordinator.h"
#include "heuristics/candidate_collector.h"
#include "heuristics/depth_candidate_collector.h"
#include "heuristics/depth_lock_manager.h"
#include "heuristics/camera_lock_manager.h"
#include "hooks/dxgi_factory_hook.h"
#include "hooks/dx12_hook.h"
extern HMODULE g_hModule; // Declared in dllmain.cpp

namespace vrinject {
namespace DX11Hook {

static std::atomic<uint64_t> g_swapchainProbeEpoch{1};
static std::mutex g_swapchainProbeMutex;
static uint64_t g_appliedProbeEpoch = 0;
static IDXGISwapChain* g_probedSwapChain = nullptr;
static bool g_probedIsDX12 = false;
static int g_dx12FailCount = 0;

void InvalidateCachedSwapchain() {
    g_swapchainProbeEpoch.fetch_add(1, std::memory_order_acq_rel);
}

typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(__stdcall* Present1_t)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
typedef HRESULT(__stdcall* ResizeBuffers_t)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
typedef void(__stdcall* UpdateSubresource_t)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
typedef HRESULT(__stdcall* Map_t)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
typedef void(__stdcall* Unmap_t)(ID3D11DeviceContext*, ID3D11Resource*, UINT);
typedef void(__stdcall* OMSetRenderTargets_t)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView *const *, ID3D11DepthStencilView *);
typedef void(__stdcall* ClearDepthStencilView_t)(ID3D11DeviceContext*, ID3D11DepthStencilView *, UINT, FLOAT, UINT8);
typedef HRESULT(__stdcall* CreateTexture2D_t)(ID3D11Device*, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);

Present_t OriginalPresent = nullptr;
Present1_t OriginalPresent1 = nullptr;
ResizeBuffers_t OriginalResizeBuffers = nullptr;
UpdateSubresource_t OriginalUpdateSubresource = nullptr;
Map_t OriginalMap = nullptr;
Unmap_t OriginalUnmap = nullptr;
OMSetRenderTargets_t OriginalOMSetRenderTargets = nullptr;
ClearDepthStencilView_t OriginalClearDepthStencilView = nullptr;
CreateTexture2D_t OriginalCreateTexture2D = nullptr;

static void* g_targetPresent = nullptr;
static void* g_targetPresent1 = nullptr;
static void* g_targetResizeBuffers = nullptr;
static void* g_targetUpdateSubresource = nullptr;
static void* g_targetMap = nullptr;
static void* g_targetUnmap = nullptr;
static void* g_targetOMSetRenderTargets = nullptr;
static void* g_targetClearDepthStencilView = nullptr;
static void* g_targetCreateTexture2D = nullptr;

struct MappedBufferEntry {
    void* pData = nullptr;
    UINT byteWidth = 0;
};
static std::mutex g_mappedBuffersMutex;
static std::unordered_map<ID3D11Resource*, MappedBufferEntry> g_mappedBuffers;


void VerifyHookIntegrity() {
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
            LOG_WARN("DX11Hook: Hook integrity check FAILED for %s! Attempting to re-enable hook.", name);
            MH_QueueEnableHook(target);
            MH_ApplyQueued();
        }
    };
    
    verify(g_targetPresent, "Present");
    verify(g_targetPresent1, "Present1");
    verify(g_targetResizeBuffers, "ResizeBuffers");
}

template<typename SwapChainType, typename OriginalFunc, typename... Args>
HRESULT ProcessPresent(SwapChainType* pSwapChain, OriginalFunc originalFunc, bool& originalCalled, HRESULT& outHr, Args... args) {
    if (!vrinject::seh::IsValidMemoryPointer(pSwapChain) || !originalFunc) {
        if (originalFunc) {
            originalCalled = true;
            outHr = originalFunc(pSwapChain, args...);
            return outHr;
        }
        return DXGI_ERROR_INVALID_CALL;
    }

    // Only skip DX11 processing if Vulkan is ACTIVELY presenting frames.
    // Many DX11 games (especially UE4/UE5) load Vulkan DLLs internally for
    // shader compilation or compute, which can trigger Vulkan hooks and set
    // VulkanLifecycleManager to INITIALIZING/DISCOVERING. We must NOT treat
    // that as "Vulkan is the rendering API" — only RUNNING means Vulkan is
    // actively presenting to a swapchain.
    auto vulkanState = vrinject::vulkan::VulkanLifecycleManager::Get().GetState();
    if (vulkanState == vrinject::RenderState::RUNNING) {
        originalCalled = true;
        outHr = originalFunc(pSwapChain, args...);
        return outHr;
    }

    HRESULT hr = S_OK;
    try {
        // Execute original present first to get the true HRESULT (e.g. DEVICE_REMOVED)
        originalCalled = true;
        hr = originalFunc(pSwapChain, args...);
        outHr = hr;

        // Determine if the swapchain is truly DX12 or DX11 using shared file-scope state
        // across both Present and Present1 template instantiations (MED-02).
        IDXGISwapChain* baseSwapChain = static_cast<IDXGISwapChain*>(pSwapChain);
        bool useDX12 = false;
        {
            std::lock_guard<std::mutex> probeLock(g_swapchainProbeMutex);
            const uint64_t currentEpoch = g_swapchainProbeEpoch.load(std::memory_order_acquire);
            if (g_appliedProbeEpoch != currentEpoch) {
                g_probedSwapChain = nullptr;
                g_probedIsDX12 = false;
                g_dx12FailCount = 0;
                g_appliedProbeEpoch = currentEpoch;
            }

            if (baseSwapChain != g_probedSwapChain) {
                g_probedSwapChain = baseSwapChain;
                g_probedIsDX12 = false;
                g_dx12FailCount = 0;

                // Probe unconditionally: verify swapchain's actual buffer type (BUG-10)
                Microsoft::WRL::ComPtr<ID3D12Resource> probe;
                if (SUCCEEDED(baseSwapChain->GetBuffer(0, IID_PPV_ARGS(&probe)))) {
                    g_probedIsDX12 = true;
                    LOG_INFO("DX11Hook: Swapchain %p verified as DX12 (has ID3D12Resource buffers)", baseSwapChain);

                    // If command queue hasn't been captured via hooks yet, query it directly from the swapchain
                    if (!DXGIFactoryHook::GetCapturedCommandQueue().Get()) {
                        Microsoft::WRL::ComPtr<ID3D12CommandQueue> scQueue;
                        if (SUCCEEDED(baseSwapChain->GetDevice(IID_PPV_ARGS(&scQueue)))) {
                            DXGIFactoryHook::SetCapturedCommandQueue(scQueue.Get());
                            LOG_INFO("DX11Hook: Captured DX12 CommandQueue directly from swapchain: %p", scQueue.Get());
                        }
                    }
                } else {
                    LOG_INFO("DX11Hook: Swapchain %p verified as DX11 (buffers are not ID3D12Resource)", baseSwapChain);
                }
            }
            useDX12 = g_probedIsDX12 && (g_dx12FailCount < 60);
        }

        RenderFrameSnapshot snapshot;

        if (useDX12) {
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> capturedQueue;
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> scQueue;
            if (SUCCEEDED(baseSwapChain->GetDevice(IID_PPV_ARGS(&scQueue))) && scQueue) {
                capturedQueue = scQueue;
            } else {
                capturedQueue = DXGIFactoryHook::GetCapturedCommandQueue();
            }
            if (!capturedQueue) {
                static std::atomic<uint64_t> s_missingQueueWarns{0};
                const uint64_t warnIdx = s_missingQueueWarns.fetch_add(1, std::memory_order_relaxed);
                if (warnIdx == 0 || (warnIdx % 120ULL) == 0ULL) {
                    LOG_WARN("DX11Hook: No valid ID3D12CommandQueue available for DX12 presentation (count=%llu, waiting for ExecuteCommandLists).",
                             static_cast<unsigned long long>(warnIdx + 1));
                }
            }
            DX12Hook::OnPresent(baseSwapChain);
            snapshot = Dx12LifecycleManager::Get().ProcessPresent(
                baseSwapChain, capturedQueue.Get(), hr);
            // Self-healing: if DX12 lifecycle stays broken, auto-fallback to DX11
            if (snapshot.state == RenderState::DEGRADED || 
                snapshot.state == RenderState::DEVICE_REMOVED ||
                snapshot.state == RenderState::RECOVERY_FAILED ||
                (!snapshot.backBuffer && 
                 snapshot.state != RenderState::UNINITIALIZED &&
                 snapshot.state != RenderState::DISCOVERING &&
                 snapshot.state != RenderState::INITIALIZING &&
                 snapshot.state != RenderState::RESIZE_PENDING &&
                 snapshot.state != RenderState::REBUILDING_RESOURCES)) {
                int failCount = 0;
                {
                    std::lock_guard<std::mutex> probeLock(g_swapchainProbeMutex);
                    failCount = ++g_dx12FailCount;
                }
                if (failCount >= 60) {
                    LOG_WARN("DX11Hook: DX12 path failed %d times. Auto-falling back to DX11 for swapchain %p", 
                             failCount, baseSwapChain);
                    // Reset DX11 lifecycle to pick up this swapchain fresh
                    Dx11LifecycleManager::Get().Reset();
                }
            } else {
                std::lock_guard<std::mutex> probeLock(g_swapchainProbeMutex);
                g_dx12FailCount = 0; // Reset on success
            }
        }
        
        if (!useDX12) {
            // DX11 path — guaranteed fallback for all games
            snapshot = Dx11LifecycleManager::Get().ProcessPresent(pSwapChain, hr);
        }

        // Exception-safe RAII frame lifecycle
        seh::ResetLastHardwareFaultForCurrentThread();
        auto* frameCoord = SubsystemContext::Get().GetFrameCoordinator();
        if (frameCoord) {
            ScopedFrame frame(*frameCoord, snapshot);
        }

        // Periodically verify hook integrity to prevent external unhooking (e.g. by anti-cheats or overlays)
        static std::atomic<int> s_frameCount{0};
        if (s_frameCount.fetch_add(1, std::memory_order_relaxed) % 600 == 599) {
            VerifyHookIntegrity();
        }

    } catch (const std::system_error& e) {
        LOG_ERROR("DX11Hook: ProcessPresent system exception: %s (code: %d)", e.what(), e.code().value());
    } catch (const std::exception& e) {
        LOG_ERROR("DX11Hook: ProcessPresent exception caught: %s", e.what());
    } catch (...) {
        char faultBuf[256]{};
        seh::FormatLastHardwareFault(faultBuf, sizeof(faultBuf));
        LOG_ERROR("DX11Hook: ProcessPresent unknown exception caught (%s, inModCount=%llu).",
                  faultBuf,
                  static_cast<unsigned long long>(seh::GetVehObservedCount().load(std::memory_order_relaxed)));
    }

    return hr;
}


static HRESULT hkPresentInternal(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags, bool& originalCalled, HRESULT& outHr) {
    UINT effectiveSyncInterval = SyncInterval;
    auto* coordinator = SubsystemContext::Get().GetFrameCoordinator();
    if (coordinator && coordinator->IsOpenXRReady()) {
        effectiveSyncInterval = 0; // Decouple from 60 Hz monitor VSync so OpenXR runs at full 90 Hz
    }
    return ProcessPresent(pSwapChain, OriginalPresent, originalCalled, outHr, effectiveSyncInterval, Flags);
}

HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkPresentInternal(pSwapChain, SyncInterval, Flags, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX11Hook: SEH hardware exception intercepted in hkPresent! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalPresent) {
            return OriginalPresent(pSwapChain, SyncInterval, Flags);
        }
        return outHr;
    }
}

static HRESULT hkPresent1Internal(IDXGISwapChain1* pSwapChain, UINT SyncInterval, UINT PresentFlags, const DXGI_PRESENT_PARAMETERS* pPresentParameters, bool& originalCalled, HRESULT& outHr) {
    UINT effectiveSyncInterval = SyncInterval;
    auto* coordinator = SubsystemContext::Get().GetFrameCoordinator();
    if (coordinator && coordinator->IsOpenXRReady()) {
        effectiveSyncInterval = 0; // Decouple from 60 Hz monitor VSync so OpenXR runs at full 90 Hz
    }
    return ProcessPresent(pSwapChain, OriginalPresent1, originalCalled, outHr, effectiveSyncInterval, PresentFlags, pPresentParameters);
}

HRESULT __stdcall hkPresent1(IDXGISwapChain1* pSwapChain, UINT SyncInterval, UINT PresentFlags, const DXGI_PRESENT_PARAMETERS* pPresentParameters) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkPresent1Internal(pSwapChain, SyncInterval, PresentFlags, pPresentParameters, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX11Hook: SEH hardware exception intercepted in hkPresent1! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalPresent1) {
            return OriginalPresent1(pSwapChain, SyncInterval, PresentFlags, pPresentParameters);
        }
        return outHr;
    }
}

static bool SafeReleaseCoordinatorGraphicsResources(FrameCoordinator* frameCoord) {
    if (!frameCoord) return true;
    __try {
        frameCoord->ReleaseGraphicsResources();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void ReleaseCoordinatorGraphicsResources() {
    auto* frameCoord = SubsystemContext::Get().GetFrameCoordinator();
    if (!SafeReleaseCoordinatorGraphicsResources(frameCoord)) {
        LOG_WARN("DX11Hook: Isolated SEH fault in ReleaseCoordinatorGraphicsResources.");
    }
}

static HRESULT hkResizeBuffersInternal(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags, bool& originalCalled, HRESULT& outHr) {
    if (OriginalResizeBuffers) {
        // CRITICAL: Release ALL our references to the swapchain's backbuffer
        // before calling ResizeBuffers. DXGI requires zero outstanding references
        // or the call fails with DXGI_ERROR_INVALID_CALL, which crashes UE4 games.
        Dx11LifecycleManager::Get().ReleaseSwapchainReferences();
        Dx12LifecycleManager::Get().ReleaseSwapchainReferences();
        
        // Reset depth candidates & lock managers so stale/freed render targets are not dereferenced
        auto* depthCollector = SubsystemContext::Get().GetDepthCandidateCollector();
        if (depthCollector) depthCollector->Clear();
        auto* depthLockMgr = SubsystemContext::Get().GetDepthLockManager();
        if (depthLockMgr) depthLockMgr->OnDeviceLost();
        auto* camLockMgr = SubsystemContext::Get().GetCameraLockManager();
        if (camLockMgr) camLockMgr->Reset();

        // Release shadow copy resources in graphics backend
        auto* frameCoord = SubsystemContext::Get().GetFrameCoordinator();
        if (!SafeReleaseCoordinatorGraphicsResources(frameCoord)) {
            LOG_WARN("DX11Hook: Isolated SEH fault in ReleaseGraphicsResources during hkResizeBuffers.");
        }

        originalCalled = true;
        HRESULT hr = OriginalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        outHr = hr;
        
        // Mark lifecycle for rebuild — it will re-acquire the backbuffer on next Present
        if (SUCCEEDED(hr)) {
            Dx11LifecycleManager::Get().NotifyResizeComplete();
            Dx12LifecycleManager::Get().NotifyResizeComplete();
        }
        
        return hr;
    }
    return DXGI_ERROR_INVALID_CALL;
}

HRESULT __stdcall hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags) {
    bool originalCalled = false;
    HRESULT outHr = DXGI_ERROR_INVALID_CALL;
    __try {
        return hkResizeBuffersInternal(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags, originalCalled, outHr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("DX11Hook: SEH hardware exception intercepted in hkResizeBuffers! (originalCalled=%d)", originalCalled ? 1 : 0);
        if (!originalCalled && OriginalResizeBuffers) {
            return OriginalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        }
        return outHr;
    }
}

static std::atomic<uint32_t> s_globalTextureGeneration{1};

HRESULT __stdcall hkCreateTexture2D(ID3D11Device* pDevice, const D3D11_TEXTURE2D_DESC* pDesc, const D3D11_SUBRESOURCE_DATA* pInitialData, ID3D11Texture2D** ppTexture2D) {
    HRESULT hr = OriginalCreateTexture2D ? OriginalCreateTexture2D(pDevice, pDesc, pInitialData, ppTexture2D) : DXGI_ERROR_INVALID_CALL;
    if (SUCCEEDED(hr) && ppTexture2D && *ppTexture2D && pDesc) {
        if (pDesc->BindFlags & D3D11_BIND_DEPTH_STENCIL) {
            __try {
                auto* collector = SubsystemContext::Get().GetDepthCandidateCollector();
                if (collector) {
                    uint32_t gen = s_globalTextureGeneration.fetch_add(1, std::memory_order_relaxed);
                    collector->OnDepthSurfaceCreated(
                        *ppTexture2D, pDesc->Width, pDesc->Height, pDesc->Format, 
                        pDesc->SampleDesc.Count, pDesc->ArraySize, pDesc->MipLevels, gen);
                }
            } __except(EXCEPTION_EXECUTE_HANDLER) {
                LOG_WARN("DX11Hook: Exception caught in hkCreateTexture2D callback");
            }
        }
    }
    return hr;
}

static void EnsureDepthCandidateDiscovered(DepthCandidateCollector* collector, ID3D11Resource* pResource) {
    if (!collector || !pResource) return;
    if (collector->IsResourceRegistered(pResource)) return;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(pResource->QueryInterface(IID_PPV_ARGS(&tex)))) {
        D3D11_TEXTURE2D_DESC desc;
        tex->GetDesc(&desc);
        uint32_t gen = s_globalTextureGeneration.fetch_add(1, std::memory_order_relaxed);
        collector->OnDepthSurfaceCreated(
            pResource, desc.Width, desc.Height, desc.Format,
            desc.SampleDesc.Count, desc.ArraySize, desc.MipLevels, gen);
        LOG_INFO("DX11Hook: Auto-discovered depth surface %p (%ux%u, format %u, bind 0x%X)",
                 pResource, desc.Width, desc.Height, desc.Format, desc.BindFlags);
    }
}

void __stdcall hkOMSetRenderTargets(ID3D11DeviceContext* pContext, UINT NumViews, ID3D11RenderTargetView *const *ppRenderTargetViews, ID3D11DepthStencilView *pDepthStencilView) {
    if (pDepthStencilView) {
        __try {
            auto* collector = SubsystemContext::Get().GetDepthCandidateCollector();
            if (collector) {
                ID3D11Resource* pResource = nullptr;
                pDepthStencilView->GetResource(&pResource);
                if (pResource) {
                    EnsureDepthCandidateDiscovered(collector, pResource);
                    collector->OnOMSetRenderTargets(pResource);
                    pResource->Release(); // GetResource adds a ref
                }
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            LOG_WARN("DX11Hook: Exception caught in hkOMSetRenderTargets callback");
        }
    }
    if (OriginalOMSetRenderTargets) {
        OriginalOMSetRenderTargets(pContext, NumViews, ppRenderTargetViews, pDepthStencilView);
    }
}

void __stdcall hkClearDepthStencilView(ID3D11DeviceContext* pContext, ID3D11DepthStencilView *pDepthStencilView, UINT ClearFlags, FLOAT Depth, UINT8 Stencil) {
    if (pDepthStencilView && (ClearFlags & D3D11_CLEAR_DEPTH)) {
        __try {
            auto* collector = SubsystemContext::Get().GetDepthCandidateCollector();
            if (collector) {
                ID3D11Resource* pResource = nullptr;
                pDepthStencilView->GetResource(&pResource);
                if (pResource) {
                    EnsureDepthCandidateDiscovered(collector, pResource);
                    collector->OnClearDepthStencilView(pResource, Depth);
                    pResource->Release();
                }
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            LOG_WARN("DX11Hook: Exception caught in hkClearDepthStencilView callback");
        }
    }
    if (OriginalClearDepthStencilView) {
        OriginalClearDepthStencilView(pContext, pDepthStencilView, ClearFlags, Depth, Stencil);
    }
}

void __stdcall hkUpdateSubresource(ID3D11DeviceContext* pContext, ID3D11Resource* pDstResource, UINT DstSubresource, const D3D11_BOX* pDstBox, const void* pSrcData, UINT SrcRowPitch, UINT SrcDepthPitch) {
    if (pDstResource && pSrcData) {
        __try {
            D3D11_RESOURCE_DIMENSION dim;
            pDstResource->GetType(&dim);
            if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
                ID3D11Buffer* pBuffer = static_cast<ID3D11Buffer*>(pDstResource);
                D3D11_BUFFER_DESC desc;
                pBuffer->GetDesc(&desc);
                if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
                    if (desc.ByteWidth >= sizeof(vrinject::Matrix4x4)) {
                        auto* collector = SubsystemContext::Get().GetCandidateCollector();
                        if (collector) {
                            collector->OnConstantBufferUpdate(pBuffer, pSrcData, desc.ByteWidth);
                        }
                    }
                }
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            LOG_WARN("DX11Hook: Exception caught in hkUpdateSubresource callback");
        }
    }
    if (OriginalUpdateSubresource) {
        OriginalUpdateSubresource(pContext, pDstResource, DstSubresource, pDstBox, pSrcData, SrcRowPitch, SrcDepthPitch);
    }
}

static void RecordMappedConstantBuffer(ID3D11Resource* pResource, void* pData) {
    D3D11_RESOURCE_DIMENSION dim;
    pResource->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        auto* pBuf = static_cast<ID3D11Buffer*>(pResource);
        D3D11_BUFFER_DESC desc;
        pBuf->GetDesc(&desc);
        if (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) {
            std::lock_guard<std::mutex> lock(g_mappedBuffersMutex);
            constexpr size_t MAX_MAPPED_BUFFERS = 4096;
            if (g_mappedBuffers.size() >= MAX_MAPPED_BUFFERS) {
                g_mappedBuffers.clear();
            }
            g_mappedBuffers[pResource] = { pData, desc.ByteWidth };
        }
    }
}

HRESULT __stdcall hkMap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource, D3D11_MAP MapType, UINT MapFlags, D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    HRESULT hr = OriginalMap ? OriginalMap(pContext, pResource, Subresource, MapType, MapFlags, pMappedResource) : DXGI_ERROR_INVALID_CALL;

    if (SUCCEEDED(hr) && pMappedResource && pMappedResource->pData && pResource) {
        __try {
            RecordMappedConstantBuffer(pResource, pMappedResource->pData);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    return hr;
}

static bool PopMappedBufferEntry(ID3D11Resource* pResource, MappedBufferEntry& outEntry) {
    std::lock_guard<std::mutex> lock(g_mappedBuffersMutex);
    auto it = g_mappedBuffers.find(pResource);
    if (it != g_mappedBuffers.end()) {
        outEntry = it->second;
        g_mappedBuffers.erase(it);
        return true;
    }
    return false;
}

void __stdcall hkUnmap(ID3D11DeviceContext* pContext, ID3D11Resource* pResource, UINT Subresource) {
    if (pResource) {
        MappedBufferEntry entry{};
        if (PopMappedBufferEntry(pResource, entry) && entry.pData && entry.byteWidth >= sizeof(Matrix4x4)) {
            __try {
                auto* collector = SubsystemContext::Get().GetCandidateCollector();
                if (collector) {
                    collector->OnConstantBufferUpdate(static_cast<ID3D11Buffer*>(pResource), entry.pData, entry.byteWidth);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    if (OriginalUnmap) {
        OriginalUnmap(pContext, pResource, Subresource);
    }
}

bool Initialize() {
    // BUG-01/02: HookManager owns MinHook lifecycle (no redundant MH_Initialize here).

    // Initialize Path and Config
    char dllPath[MAX_PATH] = {};
    if (GetModuleFileNameA(g_hModule, dllPath, MAX_PATH)) {
        std::string baseDir = std::string(dllPath);
        baseDir = baseDir.substr(0, baseDir.find_last_of("\\/"));
        auto config = SubsystemContext::Get().GetConfig();
        if (config) {
            config->Load(baseDir);
        }
    }

    // Create dummy window and swapchain to get vtables (suppress DXGIFactoryHook capture, HIGH-12)
    DXGIFactoryHook::ScopedCaptureSuppression suppressCapture;
    WNDCLASSEXA wc = { sizeof(WNDCLASSEXA), CS_HREDRAW | CS_VREDRAW, DefWindowProcA, 0, 0, GetModuleHandle(nullptr), NULL, NULL, NULL, NULL, "VRInjectDummy", NULL };
    RegisterClassExA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "Dummy", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 100;
    sd.BufferDesc.Height = 100;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    ID3D11Device* pDevice = nullptr;
    ID3D11DeviceContext* pContext = nullptr;
    IDXGISwapChain* pSwapChain = nullptr;
    D3D_FEATURE_LEVEL featureLevel;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &featureLevel, &pContext);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &pSwapChain, &pDevice, &featureLevel, &pContext);
    }
    
    if (FAILED(hr)) {
        DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return false;
    }

    void** pSwapChainVtable = *reinterpret_cast<void***>(pSwapChain);

    void* presentAddress = pSwapChainVtable[8];
    void* resizeBuffersAddress = pSwapChainVtable[13];
    
    void** pDeviceVtable = *reinterpret_cast<void***>(pDevice);
    void* createTexture2DAddress = pDeviceVtable[5];
    
    void** pContextVtable = *reinterpret_cast<void***>(pContext);
    void* mapAddress = pContextVtable[14];
    void* unmapAddress = pContextVtable[15];
    void* omSetRenderTargetsAddress = pContextVtable[33];
    void* clearDepthStencilViewAddress = pContextVtable[53];
    void* updateSubresourceAddress = pContextVtable[114];
    
    void* present1Address = nullptr;
    IDXGISwapChain1* pSwapChain1 = nullptr;
    if (SUCCEEDED(pSwapChain->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&pSwapChain1))) {
        void** pSwapChain1Vtable = *reinterpret_cast<void***>(pSwapChain1);
        present1Address = pSwapChain1Vtable[22];
        pSwapChain1->Release();
    }

    pSwapChain->Release();
    pContext->Release();
    pDevice->Release();
    DestroyWindow(hwnd);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);

    auto IsValidHookTarget = [](void* addr) -> bool {
        if (!addr) return false;
        HMODULE hMod = nullptr;
        if (!GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(addr), &hMod) || !hMod) {
            LOG_WARN("DX11Hook: Hook target %p has no owning module — likely a proxy vtable, skipping.", addr);
            return false;
        }
        char modName[MAX_PATH] = {};
        GetModuleFileNameA(hMod, modName, MAX_PATH);
        std::string path(modName);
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
                    LOG_INFO("DX11Hook: Verified legitimate NVIDIA Streamline interposer at '%s'. Allowing hook target.", modName);
                    return true;
                }
            }
            LOG_WARN("DX11Hook: Found 'sl.interposer.dll' at '%s' but failed validation against application directory — skipping.", modName);
            return false;
        }

        if (filenameLower != "d3d11.dll" &&
            filenameLower != "dxgi.dll" &&
            filenameLower != "d3d12.dll" &&
            filenameLower != "d3d12core.dll") {
            LOG_WARN("DX11Hook: Hook target %p is in '%s', not a known D3D/DXGI system DLL — skipping.", addr, modName);
            return false;
        }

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
                            LOG_INFO("DX11Hook: Verified Microsoft Agility SDK '%s' at '%s'. Allowing hook target.", filename.c_str(), modName);
                            return true;
                        }
                    }
                }
                LOG_WARN("DX11Hook: Hook target %p resides in '%s', which is outside Windows system directory '%s' — skipping.", addr, modName, sysDir);
                return false;
            }
        }
        return true;
    };

    bool hookedAny = false;

    if (IsValidHookTarget(presentAddress)) {
        if (MH_CreateHook(presentAddress, (void*)hkPresent, (void**)&OriginalPresent) == MH_OK) {
            g_targetPresent = presentAddress;
            hookedAny = true;
        }
    }

    if (IsValidHookTarget(present1Address)) {
        if (MH_CreateHook(present1Address, (void*)hkPresent1, (void**)&OriginalPresent1) == MH_OK) {
            g_targetPresent1 = present1Address;
            hookedAny = true;
        }
    }

    if (IsValidHookTarget(resizeBuffersAddress)) {
        if (MH_CreateHook(resizeBuffersAddress, (void*)hkResizeBuffers, (void**)&OriginalResizeBuffers) == MH_OK) {
            g_targetResizeBuffers = resizeBuffersAddress;
        }
    }

    if (IsValidHookTarget(updateSubresourceAddress)) {
        if (MH_CreateHook(updateSubresourceAddress, (void*)hkUpdateSubresource, (void**)&OriginalUpdateSubresource) == MH_OK) {
            g_targetUpdateSubresource = updateSubresourceAddress;
        }
    }
    
    if (IsValidHookTarget(mapAddress)) {
        if (MH_CreateHook(mapAddress, (void*)hkMap, (void**)&OriginalMap) == MH_OK) {
            g_targetMap = mapAddress;
        }
    }

    if (IsValidHookTarget(unmapAddress)) {
        if (MH_CreateHook(unmapAddress, (void*)hkUnmap, (void**)&OriginalUnmap) == MH_OK) {
            g_targetUnmap = unmapAddress;
        }
    }
    
    if (IsValidHookTarget(omSetRenderTargetsAddress)) {
        if (MH_CreateHook(omSetRenderTargetsAddress, (void*)hkOMSetRenderTargets, (void**)&OriginalOMSetRenderTargets) == MH_OK) {
            g_targetOMSetRenderTargets = omSetRenderTargetsAddress;
        }
    }

    if (IsValidHookTarget(clearDepthStencilViewAddress)) {
        if (MH_CreateHook(clearDepthStencilViewAddress, (void*)hkClearDepthStencilView, (void**)&OriginalClearDepthStencilView) == MH_OK) {
            g_targetClearDepthStencilView = clearDepthStencilViewAddress;
        }
    }

    if (IsValidHookTarget(createTexture2DAddress)) {
        if (MH_CreateHook(createTexture2DAddress, (void*)hkCreateTexture2D, (void**)&OriginalCreateTexture2D) == MH_OK) {
            g_targetCreateTexture2D = createTexture2DAddress;
        }
    }

    return hookedAny;
}

void Shutdown() {
    Dx11LifecycleManager::Get().Shutdown();

    auto removeHook = [](void*& target) {
        if (target) {
            MH_DisableHook(target);
            MH_RemoveHook(target);
            target = nullptr;
        }
    };
    removeHook(g_targetPresent);
    removeHook(g_targetPresent1);
    removeHook(g_targetResizeBuffers);
    removeHook(g_targetUpdateSubresource);
    removeHook(g_targetMap);
    removeHook(g_targetUnmap);
    {
        std::lock_guard<std::mutex> lock(g_mappedBuffersMutex);
        g_mappedBuffers.clear();
    }
    removeHook(g_targetOMSetRenderTargets);
    removeHook(g_targetClearDepthStencilView);
    removeHook(g_targetCreateTexture2D);
}

} // namespace DX11Hook
} // namespace vrinject
