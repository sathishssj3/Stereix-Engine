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
#include "heuristics/camera_lock_manager.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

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

namespace {
void ReleasePreviousSwapchainState(IUnknown* pDevice, const char* hookName) {
    // Extract DX12 device identity (if any) before resetting swapchain so device-scoped
    // DSV descriptors & barrier states survive same-device swapchain recreations.
    Microsoft::WRL::ComPtr<ID3D12Device> incomingDx12Device;
    if (pDevice) {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> probeQueue;
        if (SUCCEEDED(pDevice->QueryInterface(__uuidof(ID3D12CommandQueue), (void**)&probeQueue)) && probeQueue) {
            probeQueue->GetDevice(IID_PPV_ARGS(&incomingDx12Device));
        } else {
            pDevice->QueryInterface(IID_PPV_ARGS(&incomingDx12Device));
        }
    }

    // Drain GPU work and release all coordinator/backend backbuffer ComPtrs and command allocators
    // BEFORE DXGI recreates or destroys the previous swapchain (avoids E_ACCESSDENIED 0x80070005).
    vrinject::DX11Hook::ReleaseCoordinatorGraphicsResources();
    vrinject::Dx12LifecycleManager::Get().ResetSwapchain();
    vrinject::Dx11LifecycleManager::Get().ResetSwapchain();
    vrinject::DX11Hook::InvalidateCachedSwapchain();

    if (vrinject::Dx12DescriptorTracker::Get().ClearIfDeviceChanged(incomingDx12Device.Get())) {
        vrinject::DX12BarrierBridge::Clear();
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: %s on new ID3D12Device %p — cleared stale DSV, RTV & barrier trackers.",
                 hookName, incomingDx12Device.Get());
    } else {
        vrinject::DX12UiSurfaceBridge::ClearIfDeviceChanged(incomingDx12Device.Get());
        LOG_INFO("DXGIFactoryHook: %s on same ID3D12Device %p — preserved %zu tracked DSV descriptors.",
                 hookName, incomingDx12Device.Get(),
                 vrinject::Dx12DescriptorTracker::Get().GetTrackedDescriptorCount());
    }
    if (auto* depthCollector = vrinject::SubsystemContext::Get().GetDepthCandidateCollector()) {
        depthCollector->Clear();
    }
    if (auto* depthManager = vrinject::SubsystemContext::Get().GetDepthLockManager()) {
        depthManager->OnDeviceLost();
    }
    if (auto* camLock = vrinject::SubsystemContext::Get().GetCameraLockManager()) {
        camLock->Reset();
    }
}
} // namespace

HRESULT __stdcall hkCreateSwapChain(IDXGIFactory* pFactory, IUnknown* pDevice, DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain) {
    if (IsInternalInitSuppressed()) {
        return OriginalCreateSwapChain ? OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain) : DXGI_ERROR_INVALID_CALL;
    }

    LOG_INFO("DXGIFactoryHook: CreateSwapChain called");

    if (vrinject::vulkan::VulkanLifecycleManager::Get().GetState() == vrinject::RenderState::RUNNING) {
        LOG_INFO("DXGIFactoryHook: Vulkan is actively presenting. Ignoring DXGI swapchain creation to avoid driver conflict.");
        return OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
    }

    ReleasePreviousSwapchainState(pDevice, "CreateSwapChain");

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
    bool blockAltEnter = true;
    uint32_t overrideW = 0u;
    uint32_t overrideH = 0u;
    if (const auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
        const auto& c = cfgMgr->GetConfig();
        blockAltEnter = c.blockAltEnterFullscreen;
        if (c.vrRenderWidth >= 640u && c.vrRenderHeight >= 640u) {
            overrideW = (std::min)(4096u, (c.vrRenderWidth / 8u) * 8u);
            overrideH = (std::min)(4096u, (c.vrRenderHeight / 8u) * 8u);
        }
    }

    if (!pDesc) {
        hr = OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
    } else {
        DXGI_SWAP_CHAIN_DESC modifiedDesc = *pDesc;
        LOG_INFO("DXGIFactoryHook: CreateSwapChain requested format %d (%ux%u)",
                 modifiedDesc.BufferDesc.Format, modifiedDesc.BufferDesc.Width, modifiedDesc.BufferDesc.Height);
        modifiedDesc.BufferUsage |= DXGI_USAGE_SHADER_INPUT;
        if (overrideW >= 640u && overrideH >= 640u) {
            LOG_INFO("[DXGI-OVERRIDE] CreateSwapChain forcing VR render size %ux%u -> %ux%u",
                     modifiedDesc.BufferDesc.Width, modifiedDesc.BufferDesc.Height, overrideW, overrideH);
            modifiedDesc.BufferDesc.Width = overrideW;
            modifiedDesc.BufferDesc.Height = overrideH;
        }
        hr = OriginalCreateSwapChain(pFactory, pDevice, &modifiedDesc, ppSwapChain);
        if (FAILED(hr)) {
            LOG_WARN("DXGIFactoryHook: CreateSwapChain with modifiedDesc failed (0x%X), retrying with original desc", hr);
            hr = OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
        }
    }

    if (SUCCEEDED(hr) && pFactory && blockAltEnter) {
        HWND assocHwnd = pDesc ? pDesc->OutputWindow : nullptr;
        if (!assocHwnd && ppSwapChain && *ppSwapChain) {
            DXGI_SWAP_CHAIN_DESC createdDesc{};
            if (SUCCEEDED((*ppSwapChain)->GetDesc(&createdDesc))) {
                assocHwnd = createdDesc.OutputWindow;
            }
        }
        if (assocHwnd) {
            pFactory->MakeWindowAssociation(assocHwnd, DXGI_MWA_NO_ALT_ENTER);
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

    ReleasePreviousSwapchainState(pDevice, "CreateSwapChainForHwnd");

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
    bool blockAltEnter = true;
    uint32_t overrideW = 0u;
    uint32_t overrideH = 0u;
    if (const auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
        const auto& c = cfgMgr->GetConfig();
        blockAltEnter = c.blockAltEnterFullscreen;
        if (c.vrRenderWidth >= 640u && c.vrRenderHeight >= 640u) {
            overrideW = (std::min)(4096u, (c.vrRenderWidth / 8u) * 8u);
            overrideH = (std::min)(4096u, (c.vrRenderHeight / 8u) * 8u);
        }
    }

    if (!pDesc) {
        hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
    } else {
        DXGI_SWAP_CHAIN_DESC1 modifiedDesc = *pDesc;
        LOG_INFO("DXGIFactoryHook: CreateSwapChainForHwnd requested format %d (%ux%u)",
                 modifiedDesc.Format, modifiedDesc.Width, modifiedDesc.Height);
        modifiedDesc.BufferUsage |= DXGI_USAGE_SHADER_INPUT;
        if (overrideW >= 640u && overrideH >= 640u) {
            LOG_INFO("[DXGI-OVERRIDE] CreateSwapChainForHwnd forcing VR render size %ux%u -> %ux%u",
                     modifiedDesc.Width, modifiedDesc.Height, overrideW, overrideH);
            modifiedDesc.Width = overrideW;
            modifiedDesc.Height = overrideH;
        }
        hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, &modifiedDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        if (FAILED(hr)) {
            LOG_WARN("DXGIFactoryHook: CreateSwapChainForHwnd with modifiedDesc failed (0x%X), retrying with original desc", hr);
            hr = OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        }
    }

    if (SUCCEEDED(hr) && pFactory && hWnd && blockAltEnter) {
        pFactory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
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
static CreateSwapChain_t g_rawCreateSwapChain = nullptr;
static CreateSwapChainForHwnd_t g_rawCreateSwapChainForHwnd = nullptr;
static HMODULE g_rawFactoryModule = nullptr;

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool IsReadableMemoryRange(const void* ptr, size_t size) {
    if (!ptr || size == 0) return false;
    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    if (addr + size < addr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const DWORD readableMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                               PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & readableMask) == 0) return false;
    const auto regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return (addr + size) <= regionEnd;
}

bool IsSystemDxgiModule(HMODULE hMod, std::string* outModulePath) {
    if (!hMod) return false;
    char modPath[MAX_PATH] = {};
    if (GetModuleFileNameA(hMod, modPath, MAX_PATH) == 0) return false;
    if (outModulePath) *outModulePath = modPath;

    char sysDir[MAX_PATH] = {};
    if (GetSystemDirectoryA(sysDir, MAX_PATH) == 0) return false;

    std::string expected = ToLowerAscii(std::string(sysDir));
    if (!expected.empty() && expected.back() != '\\' && expected.back() != '/') {
        expected.push_back('\\');
    }
    expected += "dxgi.dll";
    return ToLowerAscii(std::string(modPath)) == expected;
}

bool IsTrustedDxgiHookTarget(void* addr, std::string* outModulePath) {
    if (!addr) return false;
    HMODULE hMod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr),
            &hMod) || !hMod) {
        if (outModulePath) *outModulePath = "<unknown>";
        return false;
    }

    std::string modPath;
    if (IsSystemDxgiModule(hMod, &modPath)) {
        if (outModulePath) *outModulePath = modPath;
        return true;
    }
    if (outModulePath) *outModulePath = modPath;

    if (modPath.empty()) {
        char buf[MAX_PATH] = {};
        if (GetModuleFileNameA(hMod, buf, MAX_PATH)) {
            modPath = buf;
            if (outModulePath) *outModulePath = modPath;
        }
    }

    const size_t lastSlash = modPath.find_last_of("\\/");
    const std::string filenameLower = ToLowerAscii((lastSlash == std::string::npos) ? modPath : modPath.substr(lastSlash + 1));
    if (filenameLower == "sl.interposer.dll") {
        char exePath[MAX_PATH] = {};
        if (GetModuleFileNameA(nullptr, exePath, MAX_PATH)) {
            std::string exeDir(exePath);
            const size_t exeSlash = exeDir.find_last_of("\\/");
            if (exeSlash != std::string::npos) {
                exeDir = exeDir.substr(0, exeSlash + 1);
            }
            if (ToLowerAscii(modPath).rfind(ToLowerAscii(exeDir), 0) == 0 &&
                GetProcAddress(hMod, "slInit") != nullptr) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

void* ResolveSystemDxgiVtableTarget(void** vtable, size_t index) {
    if (!vtable || !IsReadableMemoryRange(&vtable[index], sizeof(void*))) {
        return nullptr;
    }

    void* fnPtr = vtable[index];
    if (!fnPtr) {
        return nullptr;
    }

    std::string targetModPath;
    if (IsTrustedDxgiHookTarget(fnPtr, &targetModPath)) {
        return fnPtr;
    }

    HMODULE hSlotMod = nullptr;
    std::string slotModPath;
    if (GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&vtable[index]),
            &hSlotMod) &&
        IsSystemDxgiModule(hSlotMod, &slotModPath)) {
        const uintptr_t slotRva = reinterpret_cast<uintptr_t>(&vtable[index]) - reinterpret_cast<uintptr_t>(hSlotMod);
        std::ifstream file(slotModPath, std::ios::binary);
        if (file.is_open()) {
            IMAGE_DOS_HEADER dos{};
            file.read(reinterpret_cast<char*>(&dos), sizeof(dos));
            if (file.good() && dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0) {
                file.seekg(dos.e_lfanew, std::ios::beg);
                IMAGE_NT_HEADERS64 nt{};
                file.read(reinterpret_cast<char*>(&nt), sizeof(nt));
                if (file.good() &&
                    nt.Signature == IMAGE_NT_SIGNATURE &&
                    nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                    nt.FileHeader.NumberOfSections > 0 &&
                    nt.FileHeader.NumberOfSections <= 64) {
                    const std::streamoff secTableOff =
                        static_cast<std::streamoff>(dos.e_lfanew) +
                        FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) +
                        nt.FileHeader.SizeOfOptionalHeader;
                    file.seekg(secTableOff, std::ios::beg);
                    std::vector<IMAGE_SECTION_HEADER> sections(nt.FileHeader.NumberOfSections);
                    file.read(reinterpret_cast<char*>(sections.data()),
                              static_cast<std::streamsize>(sections.size() * sizeof(IMAGE_SECTION_HEADER)));
                    if (file.good()) {
                        for (const auto& sec : sections) {
                            if (slotRva >= sec.VirtualAddress &&
                                slotRva + sizeof(uint64_t) <= static_cast<uintptr_t>(sec.VirtualAddress) + sec.SizeOfRawData) {
                                const uint64_t fileOff = static_cast<uint64_t>(sec.PointerToRawData) + (slotRva - sec.VirtualAddress);
                                file.seekg(static_cast<std::streamoff>(fileOff), std::ios::beg);
                                uint64_t origVa = 0;
                                file.read(reinterpret_cast<char*>(&origVa), sizeof(origVa));
                                if (file.good() &&
                                    origVa >= nt.OptionalHeader.ImageBase &&
                                    origVa < nt.OptionalHeader.ImageBase + nt.OptionalHeader.SizeOfImage) {
                                    const uintptr_t fnRva = static_cast<uintptr_t>(origVa - nt.OptionalHeader.ImageBase);
                                    bool fnInExecSection = false;
                                    for (const auto& execSec : sections) {
                                        const DWORD execSpan = (std::max)(execSec.Misc.VirtualSize, execSec.SizeOfRawData);
                                        if (fnRva >= execSec.VirtualAddress &&
                                            fnRva < static_cast<uintptr_t>(execSec.VirtualAddress) + execSpan &&
                                            (execSec.Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE)) != 0) {
                                            fnInExecSection = true;
                                            break;
                                        }
                                    }
                                    if (fnInExecSection) {
                                        void* resolved = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(hSlotMod) + fnRva);
                                        if (IsTrustedDxgiHookTarget(resolved, nullptr)) {
                                            LOG_INFO("DXGIFactoryHook: vtable[%zu] pointed to external module '%s'; resolved original system dxgi.dll target %p (RVA 0x%zx).",
                                                     index, targetModPath.c_str(), resolved, static_cast<size_t>(fnRva));
                                            return resolved;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    LOG_WARN("DXGIFactoryHook: Refusing untrusted vtable[%zu] target %p in '%s'.", index, fnPtr, targetModPath.c_str());
    return nullptr;
}

HRESULT InvokeRawCreateSwapChain(
    IDXGIFactory* pFactory,
    IUnknown* pDevice,
    DXGI_SWAP_CHAIN_DESC* pDesc,
    IDXGISwapChain** ppSwapChain)
{
    if (!pFactory) return DXGI_ERROR_INVALID_CALL;
    void** factoryVtable = *reinterpret_cast<void***>(pFactory);
    HMODULE factoryMod = nullptr;
    if (g_rawFactoryModule && factoryVtable &&
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(factoryVtable),
            &factoryMod) &&
        factoryMod == g_rawFactoryModule) {
        if (OriginalCreateSwapChain) {
            return OriginalCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
        }
        if (g_rawCreateSwapChain) {
            return g_rawCreateSwapChain(pFactory, pDevice, pDesc, ppSwapChain);
        }
    }
    return pFactory->CreateSwapChain(pDevice, pDesc, ppSwapChain);
}

HRESULT InvokeRawCreateSwapChainForHwnd(
    IDXGIFactory2* pFactory,
    IUnknown* pDevice,
    HWND hWnd,
    const DXGI_SWAP_CHAIN_DESC1* pDesc,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc,
    IDXGIOutput* pRestrictToOutput,
    IDXGISwapChain1** ppSwapChain)
{
    if (!pFactory) return DXGI_ERROR_INVALID_CALL;
    void** factoryVtable = *reinterpret_cast<void***>(pFactory);
    HMODULE factoryMod = nullptr;
    if (g_rawFactoryModule && factoryVtable &&
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(factoryVtable),
            &factoryMod) &&
        factoryMod == g_rawFactoryModule) {
        if (OriginalCreateSwapChainForHwnd) {
            return OriginalCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        }
        if (g_rawCreateSwapChainForHwnd) {
            return g_rawCreateSwapChainForHwnd(pFactory, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
        }
    }
    return pFactory->CreateSwapChainForHwnd(pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
}

bool Initialize() {
    IDXGIFactory2* pFactory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void**)&pFactory))) {
        LOG_ERROR("DXGIFactoryHook: Failed to create IDXGIFactory2");
        return false;
    }

    void** vtable = *reinterpret_cast<void***>(pFactory);
    void* createSwapChainAddress = ResolveSystemDxgiVtableTarget(vtable, 10); // IDXGIFactory::CreateSwapChain
    void* createSwapChainForHwndAddress = ResolveSystemDxgiVtableTarget(vtable, 15); // IDXGIFactory2::CreateSwapChainForHwnd

    pFactory->Release();

    g_rawCreateSwapChain = reinterpret_cast<CreateSwapChain_t>(createSwapChainAddress);
    g_rawCreateSwapChainForHwnd = reinterpret_cast<CreateSwapChainForHwnd_t>(createSwapChainForHwndAddress);
    g_rawFactoryModule = nullptr;
    void* moduleProbeAddr = createSwapChainForHwndAddress ? createSwapChainForHwndAddress : createSwapChainAddress;
    if (moduleProbeAddr) {
        HMODULE sysDxgiMod = nullptr;
        if (GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(moduleProbeAddr),
                &sysDxgiMod) &&
            IsSystemDxgiModule(sysDxgiMod, nullptr)) {
            g_rawFactoryModule = sysDxgiMod;
        }
    }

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
    g_rawCreateSwapChain = nullptr;
    g_rawCreateSwapChainForHwnd = nullptr;
    g_rawFactoryModule = nullptr;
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
