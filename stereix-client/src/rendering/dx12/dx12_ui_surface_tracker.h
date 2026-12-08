#pragma once
// DX12UiSurfaceTracker — CyberpunkVR-style DX12 Separate Transparent UI Render-Target Discovery.
//
// Why this exists:
//   Modern DX12 engines (REDengine, Capcom RE Engine, Unreal) render 2D HUD overlays onto a
//   dedicated RGBA Render Target cleared to transparent alpha (0,0,0,0) with no depth buffer bound,
//   before compositing onto the final backbuffer. Capturing that pure transparent RGBA surface
//   and submitting it on an OpenXR XrCompositionLayerQuad (with alpha blending) delivers a real,
//   floating, zero-background VR HUD — never cutting opaque rectangles out of the 3D backbuffer.
//
// Layering:
//   Lives strictly in src/rendering/dx12/ (hooks push RTV/Clear/OM events via DX12UiSurfaceBridge;
//   rendering queries the verified transparent UI surface — zero rendering->hooks dependency,
//   zero new global singletons).

#include <d3d12.h>
#include <cstdint>
#include <string>
#include <vector>

namespace vrinject {

struct DX12UiSurfaceCandidate {
    ID3D12Resource* resource = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t depthlessBinds = 0;
    uint32_t transparentClears = 0;
    uint32_t lastBindOrder = 0;
    bool isSwapchainSizedRgba8 = false;

    // Optional clean pre-UI 3D scene RT (display-ready SDR UNORM rendered strictly before the UI RT)
    ID3D12Resource* preUiSceneResource = nullptr;
    uint32_t preUiSceneWidth = 0;
    uint32_t preUiSceneHeight = 0;
    DXGI_FORMAT preUiSceneFormat = DXGI_FORMAT_UNKNOWN;
};

struct DX12UiSurfaceStats {
    uint64_t rtvRegisterCalls = 0;
    size_t rtvTrackedCount = 0;
    uint64_t transparentClearsTotal = 0;
    uint64_t depthlessBindsTotal = 0;
    size_t activeFrameCandidates = 0;
    std::string topCandidatesSummary;
};

struct DX12UiSnapshotState {
    ID3D12Resource* snapshotResource = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0;
    uint32_t height = 0;
    bool capturedThisFrame = false;
    bool clearedGameUiThisFrame = false;
    uint32_t rtToSrvHitsThisFrame = 0;
    uint32_t rtToSrvTargetCount = 0;
};

using DX12ResourceBarrierFn = void(__stdcall*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
using DX12ClearRenderTargetViewFn = void(__stdcall*)(ID3D12GraphicsCommandList*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT[4], UINT, const D3D12_RECT*);

namespace DX12UiSurfaceBridge {

// Called from hooked ID3D12Device::CreateRenderTargetView (vtable[20])
void RegisterRtvDescriptor(
    ID3D12Device* ownerDevice,
    D3D12_CPU_DESCRIPTOR_HANDLE destHandle,
    ID3D12Resource* resource,
    const D3D12_RENDER_TARGET_VIEW_DESC* pDesc);

// Called from hooked ID3D12Device::CopyDescriptors / CopyDescriptorsSimple for RTV heaps
void CopyRtvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, D3D12_CPU_DESCRIPTOR_HANDLE srcHandle);

// Called from hooked ID3D12GraphicsCommandList::ClearRenderTargetView (vtable[48])
void OnClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle, const float colorRgba[4]);

// Called from hooked OMSetRenderTargets / BeginRenderPass when NO depth-stencil view is bound
void OnDepthlessRenderTargetBound(
    UINT numRtvs,
    const D3D12_CPU_DESCRIPTOR_HANDLE* rtvHandles,
    bool singleHandleToRange,
    SIZE_T rtvIncrement);

// Called from hooked BeginRenderPass for each RT whose BeginningAccess clears alpha <= 0.01
void OnRenderPassTargetBound(D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle, bool hasDepth, bool clearedTransparent);

// Called from hooked ID3D12GraphicsCommandList::ResourceBarrier RIGHT BEFORE OriginalResourceBarrier.
// When the verified active transparent UI RT finishes rendering (RENDER_TARGET -> SHADER_RESOURCE),
// snapshots mip 0 into our owned texture and (when VR HUD separation is active) clears the game's
// UI RT to (0,0,0,0) before the game composites it onto the 3D backbuffer — giving a 100% clean,
// full-resolution, zero-duplicate-HUD 3D scene while preserving the crisp separate UI snapshot.
void OnPreResourceBarriers(
    ID3D12GraphicsCommandList* cmdList,
    UINT numBarriers,
    const D3D12_RESOURCE_BARRIER* barriers,
    DX12ResourceBarrierFn origResourceBarrier,
    DX12ClearRenderTargetViewFn origClearRtv);

// Configures mid-frame UI snapshot & optional game-composite suppression for the next frame.
void ConfigureMidFrameUiCapture(
    ID3D12Device* device,
    ID3D12Resource* activeUiResource,
    DXGI_FORMAT rtvFormat,
    bool enableSnapshot,
    bool suppressGameComposite);

// Consumes the latest mid-frame UI snapshot result at Present time.
bool ConsumeUiSnapshotState(DX12UiSnapshotState& outState);

// Returns true if res is our owned mid-frame UI snapshot texture (resting state is always SRV_BOTH).
bool IsOwnedUiSnapshotResource(ID3D12Resource* res);

// Releases owned snapshot GPU resources & private RTV heap (call after GPU fence drain on resize/shutdown).
void ReleaseOwnedGpuResources();

// Resets per-frame UI hit/activity counters when an OpenXR frame is skipped without consuming UI state.
void ResetPerFrameCounters();

// Resolves the best verified transparent UI surface for the frame just finished, excluding backbuffers.
// Returns true ONLY when a high-confidence transparent RGBA8/BGRA8 swapchain-aspect UI surface is verified.
bool ConsumeFrameUiSurface(
    ID3D12Resource* currentBackBuffer,
    uint32_t swapchainWidth,
    uint32_t swapchainHeight,
    DX12UiSurfaceCandidate& outBestSurface,
    DX12UiSurfaceStats& outStats);

// Device-scoped clear (preserves RTV map on same device across swapchain resize, clears on new device)
bool ClearIfDeviceChanged(ID3D12Device* currentDevice);
void OnResourceReleased(ID3D12Resource* resource);
void Clear();

} // namespace DX12UiSurfaceBridge

} // namespace vrinject
