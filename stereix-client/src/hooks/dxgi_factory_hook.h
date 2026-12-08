#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace vrinject {
namespace DXGIFactoryHook {

    bool Initialize();
    void Shutdown();

    // Resolves a DXGI factory vtable slot to its verified system dxgi.dll (or Streamline interposer) implementation,
    // recovering the original on-disk PE target when an external overlay/framework has patched the in-memory vtable.
    void* ResolveSystemDxgiVtableTarget(void** vtable, size_t index);

    // Invokes the raw resolved system DXGI CreateSwapChain / CreateSwapChainForHwnd directly (falling back to pFactory
    // vtable if unavailable) so internal probe swapchains never trigger external vtable hooks.
    HRESULT InvokeRawCreateSwapChain(
        IDXGIFactory* pFactory,
        IUnknown* pDevice,
        DXGI_SWAP_CHAIN_DESC* pDesc,
        IDXGISwapChain** ppSwapChain);
    HRESULT InvokeRawCreateSwapChainForHwnd(
        IDXGIFactory2* pFactory,
        IUnknown* pDevice,
        HWND hWnd,
        const DXGI_SWAP_CHAIN_DESC1* pDesc,
        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc,
        IDXGIOutput* pRestrictToOutput,
        IDXGISwapChain1** ppSwapChain);

    // Returns the captured command queue if it matches the swapchain's device
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> GetCapturedCommandQueue();
    void SetCapturedCommandQueue(ID3D12CommandQueue* queue);
    void ClearCapturedCommandQueue();

    // Suppresses swapchain/queue capture while Stereix creates internal dummy devices/swapchains (HIGH-12)
    void BeginInternalInit();
    void EndInternalInit();
    bool IsInternalInitSuppressed();

    class ScopedCaptureSuppression {
    public:
        ScopedCaptureSuppression() { BeginInternalInit(); }
        ~ScopedCaptureSuppression() { EndInternalInit(); }
        ScopedCaptureSuppression(const ScopedCaptureSuppression&) = delete;
        ScopedCaptureSuppression& operator=(const ScopedCaptureSuppression&) = delete;
    };

}
}
