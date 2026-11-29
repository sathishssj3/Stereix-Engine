#include <gtest/gtest.h>
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"

namespace vrinject {
namespace {

D3D12_RESOURCE_BARRIER MakeTransition(
    ID3D12Resource* res,
    D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after,
    UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
    D3D12_RESOURCE_BARRIER_FLAGS flags = D3D12_RESOURCE_BARRIER_FLAG_NONE)
{
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Flags = flags;
    b.Transition.pResource = res;
    b.Transition.Subresource = subresource;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

TEST(DX12CommandStateTrackerTest, DeferredCommitFollowsExecuteOrderNotRecordOrder) {
    DX12CommandStateTracker tracker;
    auto* clA = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1001);
    auto* clB = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1002);
    auto* depthRes = reinterpret_cast<ID3D12Resource*>(0x2001);

    // Worker 1 records CL A: DEPTH_WRITE -> PIXEL_SHADER_RESOURCE
    auto bA = MakeTransition(depthRes, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    tracker.RecordResourceBarriers(clA, 1, &bA);

    // Worker 2 records CL B: PIXEL_SHADER_RESOURCE -> DEPTH_READ
    auto bB = MakeTransition(depthRes, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_READ);
    tracker.RecordResourceBarriers(clB, 1, &bB);

    // Before ExecuteCommandLists, state MUST remain unknown!
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    EXPECT_FALSE(tracker.TryGetKnownState(depthRes, 0, state));

    // Commit in order [clA, clB] -> final state is DEPTH_READ
    ID3D12CommandList* submitOrder[2] = { clA, clB };
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 2, submitOrder);

    ASSERT_TRUE(tracker.TryGetKnownState(depthRes, 0, state));
    EXPECT_EQ(state, D3D12_RESOURCE_STATE_DEPTH_READ);
}

TEST(DX12CommandStateTrackerTest, SplitBarrierMarksStateUnknownUntilEndOnly) {
    DX12CommandStateTracker tracker;
    auto* cl1 = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1010);
    auto* cl2 = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1020);
    auto* depthRes = reinterpret_cast<ID3D12Resource*>(0x2010);

    auto beginSplit = MakeTransition(
        depthRes,
        D3D12_RESOURCE_STATE_DEPTH_WRITE,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        0,
        D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY);
    tracker.RecordResourceBarriers(cl1, 1, &beginSplit);
    ID3D12CommandList* list1[1] = { cl1 };
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, list1);

    // Mid-split-barrier: MUST refuse to report a safe transitionable state!
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    EXPECT_FALSE(tracker.TryGetKnownState(depthRes, 0, state));

    // Complete END_ONLY barrier
    auto endSplit = MakeTransition(
        depthRes,
        D3D12_RESOURCE_STATE_DEPTH_WRITE,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        0,
        D3D12_RESOURCE_BARRIER_FLAG_END_ONLY);
    tracker.RecordResourceBarriers(cl2, 1, &endSplit);
    ID3D12CommandList* list2[1] = { cl2 };
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, list2);

    ASSERT_TRUE(tracker.TryGetKnownState(depthRes, 0, state));
    EXPECT_EQ(state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
}

TEST(DX12CommandStateTrackerTest, EnhancedBarriersAndResetHandledSafely) {
    DX12CommandStateTracker tracker;
    auto* cl = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1030);
    auto* res = reinterpret_cast<ID3D12Resource*>(0x2030);

    auto b = MakeTransition(res, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    tracker.RecordResourceBarriers(cl, 1, &b);
    tracker.RecordCommandListReset(cl); // Discarded before submission!

    ID3D12CommandList* lists[1] = { cl };
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    EXPECT_FALSE(tracker.TryGetKnownState(res, 0, state));

    // Commit valid state, then mark Enhanced Barriers used -> MUST become unknown
    tracker.RecordResourceBarriers(cl, 1, &b);
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    EXPECT_TRUE(tracker.TryGetKnownState(res, 0, state));

    tracker.MarkResourceEnhancedBarriersUsed(res);
    EXPECT_FALSE(tracker.TryGetKnownState(res, 0, state));
    EXPECT_EQ(tracker.QueryKnownState(res, 0, state), DX12TrackedStateStatus::EnhancedBarrierTainted);
}

TEST(DX12CommandStateTrackerTest, QueryKnownStateReportsExactDiagnosticReasons) {
    DX12CommandStateTracker tracker;
    auto* cl = reinterpret_cast<ID3D12GraphicsCommandList*>(0x1040);
    auto* res = reinterpret_cast<ID3D12Resource*>(0x2040);
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;

    EXPECT_EQ(tracker.QueryKnownState(res, 0, state), DX12TrackedStateStatus::NotTracked);

    auto beginSplit = MakeTransition(res, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_DEPTH_READ, 0, D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY);
    tracker.RecordResourceBarriers(cl, 1, &beginSplit);
    ID3D12CommandList* lists[1] = { cl };
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    EXPECT_EQ(tracker.QueryKnownState(res, 0, state), DX12TrackedStateStatus::SplitBarrierInFlight);

    auto endSplit = MakeTransition(res, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_DEPTH_READ, 0, D3D12_RESOURCE_BARRIER_FLAG_END_ONLY);
    tracker.RecordResourceBarriers(cl, 1, &endSplit);
    tracker.CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    EXPECT_EQ(tracker.QueryKnownState(res, 0, state), DX12TrackedStateStatus::Known);
    EXPECT_EQ(state, D3D12_RESOURCE_STATE_DEPTH_READ);
}

TEST(DX12DescriptorTrackerTest, PreservesDescriptorsAcrossSameDeviceSwapchainResetAndClearsOnNewDevice) {
    auto& tracker = Dx12DescriptorTracker::Get();
    tracker.Clear();

    auto* devA = reinterpret_cast<ID3D12Device*>(0x5001);
    auto* devB = reinterpret_cast<ID3D12Device*>(0x5002);
    auto* fakeRes = reinterpret_cast<ID3D12Resource*>(0x6001);
    D3D12_CPU_DESCRIPTOR_HANDLE h1{ 0x900100 };

    // Register descriptor on Device A (PopulateMetadata catches invalid fakeRes cleanly via SEH,
    // still recording the descriptor entry + device ownership)
    tracker.RegisterDescriptor(devA, h1, fakeRes, nullptr);
    EXPECT_EQ(tracker.GetOwnerDevice(), devA);
    EXPECT_EQ(tracker.GetTrackedDescriptorCount(), 1u);

    // Same-device swapchain recreation / ResizeBuffers MUST preserve tracked descriptors
    EXPECT_FALSE(tracker.ClearIfDeviceChanged(devA));
    EXPECT_EQ(tracker.GetTrackedDescriptorCount(), 1u);

    // Different ID3D12Device MUST clear stale descriptors and adopt the new device
    EXPECT_TRUE(tracker.ClearIfDeviceChanged(devB));
    EXPECT_EQ(tracker.GetTrackedDescriptorCount(), 0u);
    EXPECT_EQ(tracker.GetOwnerDevice(), devB);

    tracker.Clear();
}

TEST(DX12DescriptorTrackerTest, StatsTrackMissesAndStaleResourceDrops) {
    auto& tracker = Dx12DescriptorTracker::Get();
    tracker.Clear();

    GraphicsResourceIdentity id{};
    D3D12_CPU_DESCRIPTOR_HANDLE missingHandle{ 0x880000 };
    EXPECT_FALSE(tracker.ResolveDescriptor(missingHandle, id));

    auto stats = tracker.GetStats();
    EXPECT_EQ(stats.resolveMisses, 1u);
    EXPECT_EQ(stats.resolveHits, 0u);

    auto* dev = reinterpret_cast<ID3D12Device*>(0x5010);
    auto* invalidRes = reinterpret_cast<ID3D12Resource*>(0x6010);
    D3D12_CPU_DESCRIPTOR_HANDLE staleHandle{ 0x880100 };
    tracker.RegisterDescriptor(dev, staleHandle, invalidRes, nullptr);
    EXPECT_EQ(tracker.GetStats().registerCalls, 1u);

    // Resolving an invalid/freed resource pointer must safely drop it via SEH instead of crashing
    EXPECT_FALSE(tracker.ResolveDescriptor(staleHandle, id));
    stats = tracker.GetStats();
    EXPECT_EQ(stats.resolveStaleResourceDrops, 1u);
    EXPECT_EQ(stats.dsvCount, 0u);

    tracker.Clear();
}

// Lightweight headless ID3D12Resource mock for testing CyberpunkVR-style DX12 transparent UI RT discovery
class FakeUiTextureResource final : public ID3D12Resource {
public:
    explicit FakeUiTextureResource(UINT64 w, UINT h, DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) {
        m_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        m_desc.Width = w;
        m_desc.Height = h;
        m_desc.DepthOrArraySize = 1;
        m_desc.MipLevels = 1;
        m_desc.Format = fmt;
        m_desc.SampleDesc.Count = 1;
        m_desc.SampleDesc.Quality = 0;
        m_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        m_desc.Flags = flags;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Map(UINT, const D3D12_RANGE*, void**) override { return E_NOTIMPL; }
    void STDMETHODCALLTYPE Unmap(UINT, const D3D12_RANGE*) override {}
    D3D12_RESOURCE_DESC STDMETHODCALLTYPE GetDesc() override { return m_desc; }
    D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE GetGPUVirtualAddress() override { return 0; }
    HRESULT STDMETHODCALLTYPE WriteToSubresource(UINT, const D3D12_BOX*, const void*, UINT, UINT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ReadFromSubresource(void*, UINT, UINT, UINT, const D3D12_BOX*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetHeapProperties(D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS*) override { return E_NOTIMPL; }

private:
    D3D12_RESOURCE_DESC m_desc{};
};

TEST(DX12UiSurfaceTrackerTest, PromotesVerifiedTransparentRgba8UiRtAndExcludesBackBuffer) {
    DX12UiSurfaceBridge::Clear();
    DX12BarrierBridge::Clear();

    auto* dev = reinterpret_cast<ID3D12Device*>(0x7001);
    auto* cl = reinterpret_cast<ID3D12GraphicsCommandList*>(0x7002);
    FakeUiTextureResource backBuffer(1920, 1080, DXGI_FORMAT_R8G8B8A8_UNORM);
    FakeUiTextureResource uiRt(1920, 1080, DXGI_FORMAT_R8G8B8A8_UNORM);
    FakeUiTextureResource hdrPostRt(1920, 1080, DXGI_FORMAT_R16G16B16A16_FLOAT);

    D3D12_CPU_DESCRIPTOR_HANDLE hBack{ 0xA00100 };
    D3D12_CPU_DESCRIPTOR_HANDLE hUi{ 0xA00120 };
    D3D12_CPU_DESCRIPTOR_HANDLE hUiCopy{ 0xA00220 };
    D3D12_CPU_DESCRIPTOR_HANDLE hHdr{ 0xA00140 };

    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hBack, &backBuffer, nullptr);
    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hUi, &uiRt, nullptr);
    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hHdr, &hdrPostRt, nullptr);
    DX12UiSurfaceBridge::CopyRtvDescriptor(hUiCopy, hUi);

    // Record known barrier state for both uiRt and hdrPostRt
    D3D12_RESOURCE_BARRIER barriers[2] = {
        MakeTransition(&uiRt, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        MakeTransition(&hdrPostRt, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
    };
    DX12BarrierBridge::RecordResourceBarriers(cl, 2, barriers);
    ID3D12CommandList* lists[1] = { cl };
    DX12BarrierBridge::CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);

    // Clear backBuffer opaque (alpha=1), clear uiRt transparent (alpha=0) via copied handle, bind depthless
    const float opaqueClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    const float transparentClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    DX12UiSurfaceBridge::OnClearRenderTargetView(hBack, opaqueClear);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUiCopy, transparentClear);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hHdr, transparentClear);

    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hBack, false, 32);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hHdr, false, 32);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUiCopy, false, 32);

    DX12UiSurfaceCandidate best{};
    DX12UiSurfaceStats stats{};
    ASSERT_TRUE(DX12UiSurfaceBridge::ConsumeFrameUiSurface(&backBuffer, 1920, 1080, best, stats));
    EXPECT_EQ(best.resource, &uiRt);
    EXPECT_EQ(best.width, 1920u);
    EXPECT_EQ(best.height, 1080u);
    EXPECT_TRUE(best.isSwapchainSizedRgba8);
    EXPECT_EQ(best.transparentClears, 1u);
    EXPECT_EQ(best.depthlessBinds, 1u);
    EXPECT_FALSE(stats.topCandidatesSummary.empty());

    // Backbuffer itself must NEVER be promoted even if cleared transparent
    DX12UiSurfaceBridge::OnClearRenderTargetView(hBack, transparentClear);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hBack, false, 32);
    EXPECT_FALSE(DX12UiSurfaceBridge::ConsumeFrameUiSurface(&backBuffer, 1920, 1080, best, stats));

    // Aspect-matched dedicated 1280x720 R8G8B8A8_UNORM_SRGB UI RT (RE Engine pattern) MUST promote on 1920x1080 swapchain,
    // AND companion pre-UI 1280x720 R10G10B10A2_UNORM 3D scene RT rendered before it MUST be identified!
    FakeUiTextureResource preUiScene720(1280, 720, DXGI_FORMAT_R10G10B10A2_UNORM);
    FakeUiTextureResource uiRt720(1280, 720, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    D3D12_CPU_DESCRIPTOR_HANDLE hPreUi720{ 0xA002F0 };
    D3D12_CPU_DESCRIPTOR_HANDLE hUi720{ 0xA00300 };
    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hPreUi720, &preUiScene720, nullptr);
    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hUi720, &uiRt720, nullptr);
    D3D12_RESOURCE_BARRIER b720[2] = {
        MakeTransition(&preUiScene720, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        MakeTransition(&uiRt720, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
    };
    DX12BarrierBridge::RecordResourceBarriers(cl, 2, b720);
    DX12BarrierBridge::CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    // Pre-UI scene rendered first (opaque, no transparent clear), then UI RT cleared transparent and drawn depthless
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hPreUi720, false, 32);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUi720, transparentClear);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUi720, false, 32);
    ASSERT_TRUE(DX12UiSurfaceBridge::ConsumeFrameUiSurface(&backBuffer, 1920, 1080, best, stats));
    EXPECT_EQ(best.resource, &uiRt720);
    EXPECT_EQ(best.width, 1280u);
    EXPECT_EQ(best.height, 720u);
    EXPECT_EQ(best.preUiSceneResource, &preUiScene720);
    EXPECT_EQ(best.preUiSceneFormat, DXGI_FORMAT_R10G10B10A2_UNORM);

    // DLSS/FSR split: native 1920x1080 BGRA8_UNORM (f87) UI RT paired with scaled 1280x720 R10G10B10A2_UNORM (f24) Pre-UI scene RT
    FakeUiTextureResource uiRt1080Bgra(1920, 1080, DXGI_FORMAT_B8G8R8A8_UNORM);
    D3D12_CPU_DESCRIPTOR_HANDLE hUi1080Bgra{ 0xA00340 };
    DX12UiSurfaceBridge::RegisterRtvDescriptor(dev, hUi1080Bgra, &uiRt1080Bgra, nullptr);
    D3D12_RESOURCE_BARRIER b1080 = MakeTransition(&uiRt1080Bgra, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    DX12BarrierBridge::RecordResourceBarriers(cl, 1, &b1080);
    DX12BarrierBridge::CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hPreUi720, false, 32);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUi1080Bgra, transparentClear);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUi1080Bgra, false, 32);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUi720, transparentClear);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUi720, false, 32);
    ASSERT_TRUE(DX12UiSurfaceBridge::ConsumeFrameUiSurface(&backBuffer, 1920, 1080, best, stats));
    EXPECT_EQ(best.resource, &uiRt1080Bgra);
    EXPECT_EQ(best.width, 1920u);
    EXPECT_EQ(best.height, 1080u);
    EXPECT_EQ(best.preUiSceneResource, &preUiScene720);
    EXPECT_EQ(best.preUiSceneWidth, 1280u);
    EXPECT_EQ(best.preUiSceneHeight, 720u);

    // Multi-bind primary UI RT (e.g. RE Engine 1280x720/f29 with dBnd=8) MUST ALWAYS beat
    // an intermittent single-bind auxiliary/overlay RT (1920x1080/f87 with dBnd=1) so Settings never flickers!
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hPreUi720, false, 32);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUi1080Bgra, transparentClear);
    DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUi1080Bgra, false, 32);
    DX12UiSurfaceBridge::OnClearRenderTargetView(hUi720, transparentClear);
    for (int i = 0; i < 8; ++i) {
        DX12UiSurfaceBridge::OnDepthlessRenderTargetBound(1, &hUi720, false, 32);
    }
    ASSERT_TRUE(DX12UiSurfaceBridge::ConsumeFrameUiSurface(&backBuffer, 1920, 1080, best, stats));
    EXPECT_EQ(best.resource, &uiRt720);
    EXPECT_EQ(best.width, 1280u);
    EXPECT_EQ(best.height, 720u);
    EXPECT_EQ(best.depthlessBinds, 8u);

    // Snapshot state starts cleanly uncaptured and IsOwnedUiSnapshotResource rejects foreign pointers
    DX12UiSnapshotState snap{};
    EXPECT_FALSE(DX12UiSurfaceBridge::ConsumeUiSnapshotState(snap));
    EXPECT_FALSE(DX12UiSurfaceBridge::IsOwnedUiSnapshotResource(&uiRt720));

    DX12UiSurfaceBridge::Clear();
    DX12BarrierBridge::Clear();
}

} // namespace
} // namespace vrinject
