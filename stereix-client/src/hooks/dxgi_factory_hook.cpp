#include "hooks/dxgi_factory_hook.h"
#include "MinHook.h"
#include "core/logger.h"
#include "rendering/vulkan/vulkan_lifecycle_manager.h"
#include "rendering/dx11/dx11_lifecycle_manager.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "hooks/dx11_hook.h"
#include "core/subsystem_context.h"
#include "heuristics/depth_lock_manager.h"
#include "heuristics/depth_candidate_collector.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include <atomic>
#include <mutex>

namespace vrinject {
namespace DXGIFactoryHook {

typedef HRESULT(__stdcall* CreateSwapChain_t)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
typedef HRESULT(__stdcall* CreateSwapChainForHwnd_t)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

CreateSwapChain_t OriginalCreateSwapChain = nullptr;
CreateSwapChainForHwnd_t OriginalCreateSwapChainForHwnd = nullptr;

Microsoft::WRL::ComPtr<ID3D12CommandQueue> g_capturedCommandQueue;
std::mutex g_mutex;
static std::atomic<int> g_suppressCaptureDepth{0};

void BeginInternalInit() {
    g_suppressCaptureDepth.fetch_add(1, std::memory_order_acq_rel);
}

void EndInternalInit() {
    int prev = g_suppressCaptureDepth.fetch_sub(1, std::memory_order_acq_rel);
    if (prev <= 0) {
        g_suppressCaptureDepth.store(0, std::memory_order_release);
    }
}

bool IsInternalInitSuppressed() {
    return g_suppressCaptureDepth.load(std::memory_order_acquire) > 0;
}

HRESULT __stdcall hkCreateSwapChain(IDXGIFactory* pFactory, IUnknown* pDevice, DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain) {
    if (IsInternalInitSuppressed()) {
        return OriginalCreateSwapChain ? OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain) : DXGI_ERROR_INVALID_CALL;
    }

    LOG_INFO("DXGIFactoryHook: CreateSwapChain called");

    if (vrinject::vulkan::VulkanLifecycleManager::Get().GetState() == vrinject::RenderState::RUNNING) {
        LOG_INFO("DXGIFactoryHook: Vulkan is actively presenting. Ignoring DXGI swapchain creation to avoid driver conflict.");
        return OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
    }

    // Extract DX12 device identity (if any) before resetting swapchain so device-scoped
    // DSV descriptors & barrier states survive same-device swapchain recreations (e.g. RE Engine).
    Microsoft::WRL::ComPtr<ID3D12Device> incomingDx12Device;
    if (pDevice) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> probeQueue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&probeQueue)) && probeQueue) {
            probeQueue->GetDevice(IID_PPV_ARGS(&incomingDx12Device));
        } else {
            pDevice->QueryInterface(IID_PPV_ARGS(&incomingDx12Device));
        }
    }

    // Release any existing swapchain references held by the engine so DXGI can destroy the previous swapchain
    vrinject::Dx12LifecycleManager::Get().ResetSwapchain();
    vrinject::Dx11LifecycleManager::Get().ResetSwapchain();
    vrinject::DX11Hook::InvalidateCachedSwapchain();
    if (vrinject::Dx12DescriptorTracker::Get().ClearIfDeviceChanged(incomingDx12Device.Get())) {
        vrinject::DX12BarrierBridge::Clear();
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: CreateSwapChain on new ID3D12Device %p — cleared stale DSV, RTV & barrier trackers.", incomingDx12Device.Get());
    } else {
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: CreateSwapChain on same ID3D12Device %p — preserved %zu tracked DSV descriptors.",
                 incomingDx12Device.Get(), vrinject::Dx12DescriptorTracker::Get().GetTrackedDescriptorCount());
    }
    auto* depthCollector = vrinject::SubsystemContext::Get().GetDepthCandidateCollector();
    if (depthCollector) {
        depthCollector->Clear();
    }
    auto* depthManager = vrinject::SubsystemContext::Get().GetDepthLockManager();
    if (depthManager) {
        depthManager->OnDeviceLost();
    }

    bool isDx12 = false;
    if (pDevice) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&queue))) {
            isDx12 = true;
            std::lock_guard<std::mutex> lock(g_mutex);
            g_capturedCommandQueue = queue;
            LOG_INFO("DXGIFactoryHook: Captured ID3D12CommandQueue via CreateSwapChain: %p", queue.Get());
        }
    }

    HRESULT hr = S_OK;
    if (!pDesc) {
        hr = OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
    } else {
        DXGI_SWAP_CHAIN_DESC modifiedDesc = *pDesc;
        LOG_INFO("DXGIFactoryHook: CreateSwapChain requested format %d", modifiedDesc.BufferDesc.Format);
        modifiedDesc.BufferUsage |= DXGI_USAGE_SHADER_INPUT;
        hr = OriginalCreateSwapChain(pFactory, pDevice, &modifiedDesc, ppSwapChain);
        if (FAILED(hr)) {
            LOG_WARN("DXGIFactoryHook: CreateSwapChain with modifiedDesc failed (0x%X), retrying with original desc", hr);
            hr = OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
        }
    }

    if (SUCCEEDED(hr) && pDevice && !isDx12) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&queue))) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_capturedCommandQueue = queue;
            LOG_INFO("DXGIFactoryHook: Captured ID3D12CommandQueue via CreateSwapChain: %p", queue.Get());
        }
    }
    LOG_INFO("DXGIFactoryHook: CreateSwapChain returned hr=0x%X", hr);
    return hr;
}

HRESULT __stdcall hkCreateSwapChainForHwnd(IDXGIFactory2* pFactory, IUnknown* pDevice, HWND hWnd, const DXGI_SWAP_CHAIN_DESC1* pDesc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc, IDXGIOutput* pRestrictToOutput, IDXGISwapChain1** ppSwapChain) {
    if (IsInternalInitSuppressed()) {
        return OriginalCreateSwapChainForHwnd ? OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain) : DXGI_ERROR_INVALID_CALL;
    }

    LOG_INFO("DXGIFactoryHook: CreateSwapChainForHwnd called");

    if (vrinject::vulkan::VulkanLifecycleManager::Get().GetState() == vrinject::RenderState::RUNNING) {
        LOG_INFO("DXGIFactoryHook: Vulkan is actively presenting. Ignoring DXGI swapchain creation to avoid driver conflict.");
        return OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
    }

    // Extract DX12 device identity (if any) before resetting swapchain so device-scoped
    // DSV descriptors & barrier states survive same-device swapchain recreations (e.g. RE Engine).
    Microsoft::WRL::ComPtr<ID3D12Device> incomingDx12Device;
    if (pDevice) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> probeQueue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&probeQueue)) && probeQueue) {
            probeQueue->GetDevice(IID_PPV_ARGS(&incomingDx12Device));
        } else {
            pDevice->QueryInterface(IID_PPV_ARGS(&incomingDx12Device));
        }
    }

    // Release any existing swapchain references held by the engine so DXGI can destroy the previous swapchain
    vrinject::Dx12LifecycleManager::Get().ResetSwapchain();
    vrinject::Dx11LifecycleManager::Get().ResetSwapchain();
    vrinject::DX11Hook::InvalidateCachedSwapchain();
    if (vrinject::Dx12DescriptorTracker::Get().ClearIfDeviceChanged(incomingDx12Device.Get())) {
        vrinject::DX12BarrierBridge::Clear();
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: CreateSwapChain on new ID3D12Device %p — cleared stale DSV, RTV & barrier trackers.", incomingDx12Device.Get());
    } else {
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: CreateSwapChain on same ID3D12Device %p — preserved %zu tracked DSV descriptors.",
                 incomingDx12Device.Get(), vrinject::Dx12DescriptorTracker::Get().GetTrackedDescriptorCount());
    }
    auto* depthCollector = vrinject::SubsystemContext::Get().GetDepthCandidateCollector();
    if (depthCollector) {
        depthCollector->Clear();
    }
    auto* depthManager = vrinject::SubsystemContext::Get().GetDepthLockManager();
    if (depthManager) {
        depthManager->OnDeviceLost();
    }

    bool isDx12 = false;
    if (pDevice) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&queue))) {
            isDx12 = true;
            std::lock_guard<std::mutex> lock(g_mutex);
            g_capturedCommandQueue = queue;
            LOG_INFO("DXGIFactoryHook: Captured ID3D12CommandQueue via CreateSwapChainForHwnd: %p", queue.Get());
        }
    }

    HRESULT hr = S_OK;
    if (!pDesc) {
        hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
    } else {
        DXGI_SWAP_CHAIN_DESC1 modifiedDesc = *pDesc;
        LOG_INFO("DXGIFactoryHook: CreateSwapChainForHwnd requested format %d", modifiedDesc.Format);
        modifiedDesc.BufferUsage |= DXGI_USAGE_SHADER_INPUT;
        hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, &modifiedDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        if (FAILED(hr)) {
            LOG_WARN("DXGIFactoryHook: CreateSwapChainForHwnd with modifiedDesc failed (0x%X), retrying with original desc", hr);
            hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        }
    }

    if (SUCCEEDED(hr) && pDevice && !isDx12) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&queue))) {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_capturedCommandQueue = queue;
            LOG_INFO("DXGIFactoryHook: Captured ID3D12CommandQueue via CreateSwapChainForHwnd: %p", queue.Get());
        }
    }
    LOG_INFO("DXGIFactoryHook: CreateSwapChainForHwnd returned hr=0x%X", hr);
    return hr;
}

static void* g_targetCreateSwapChain = nullptr;
static void* g_targetCreateSwapChainForHwnd = nullptr;

bool Initialize() {
    IDXGIFactory2* pFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void**)&pFactory))) {
        LOG_ERROR("DXGIFactoryHook: Failed to create IDXGIFactory2");
        return false;
    }

    void** vtable = *reinterpret_cast<void***>(pFactory);
    void* createSwapChainAddress = vtable[10]; // IDXGIFactory::CreateSwapChain
    void* createSwapChainForHwndAddress = vtable[15]; // IDXGIFactory2::CreateSwapChainForHwnd

    pFactory->Release();

    bool hookedAny = false;

    if (createSwapChainAddress && MH_CreateHook(createSwapChainAddress, (void*)hkCreateSwapChain, (void**)&OriginalCreateSwapChain) == MH_OK) {
        g_targetCreateSwapChain = createSwapChainAddress;
        hookedAny = true;
        LOG_INFO("DXGIFactoryHook: CreateSwapChain hook created (deferred enable until HookManager::Commit)");
    } else {
        LOG_WARN("DXGIFactoryHook: Failed to hook CreateSwapChain (continuing to CreateSwapChainForHwnd)");
    }

    if (createSwapChainForHwndAddress && MH_CreateHook(createSwapChainForHwndAddress, (void*)hkCreateSwapChainForHwnd, (void**)&OriginalCreateSwapChainForHwnd) == MH_OK) {
        g_targetCreateSwapChainForHwnd = createSwapChainForHwndAddress;
        hookedAny = true;
        LOG_INFO("DXGIFactoryHook: CreateSwapChainForHwnd hook created (deferred enable until HookManager::Commit)");
    } else {
        LOG_WARN("DXGIFactoryHook: Failed to hook CreateSwapChainForHwnd");
    }

    if (!hookedAny) {
        LOG_ERROR("DXGIFactoryHook: Failed to hook both CreateSwapChain and CreateSwapChainForHwnd");
        return false;
    }

    LOG_INFO("DXGIFactoryHook: Initialized successfully");
    return true;
}

void Shutdown() {
    if (g_targetCreateSwapChain) {
        MH_DisableHook(g_targetCreateSwapChain);
        MH_RemoveHook(g_targetCreateSwapChain);
        g_targetCreateSwapChain = nullptr;
        OriginalCreateSwapChain = nullptr;
    }
    if (g_targetCreateSwapChainForHwnd) {
        MH_DisableHook(g_targetCreateSwapChainForHwnd);
        MH_RemoveHook(g_targetCreateSwapChainForHwnd);
        g_targetCreateSwapChainForHwnd = nullptr;
        OriginalCreateSwapChainForHwnd = nullptr;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_capturedCommandQueue.Reset();
}

void ClearCapturedCommandQueue() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_capturedCommandQueue.Reset();
}

Microsoft::WRL::ComPtr<ID3D12CommandQueue> GetCapturedCommandQueue() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_capturedCommandQueue;
}

void SetCapturedCommandQueue(ID3D12CommandQueue* queue) {
    if (!queue) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_capturedCommandQueue.Get() != queue) {
        ID3D12CommandQueue* oldQueue = g_capturedCommandQueue.Get();
        g_capturedCommandQueue = queue;
        if (!oldQueue) {
            LOG_INFO("DXGIFactoryHook: Captured ID3D12CommandQueue set to %p", queue);
        } else {
            LOG_DEBUG("DXGIFactoryHook: Captured ID3D12CommandQueue updated from %p to %p", oldQueue, queue);
        }
    }
}

}
}
