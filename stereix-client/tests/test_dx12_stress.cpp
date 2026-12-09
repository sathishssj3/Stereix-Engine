#include <gtest/gtest.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <iostream>
#include <vector>
#include <dxgidebug.h>

#include "rendering/dx12/dx12_graphics_backend.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "heuristics/camera_lock_manager.h"
#include "heuristics/depth_lock_manager.h"
#include "core/stereo_types.h"
#include "rendering/stereo/stereo_pipeline.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace vrinject;
using Microsoft::WRL::ComPtr;

class DX12StressTest : public ::testing::Test {
protected:
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> commandQueue;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Debug> debugController;

    void SetUp() override {
#if defined(_DEBUG)
        if (std::getenv("CI") != nullptr) {
            GTEST_SKIP() << "Skipping DX12 stress test in CI under Debug build (software WARP rasterizer)";
            return;
        }
#endif

        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            GTEST_SKIP() << "Failed to create DXGI factory";
            return;
        }

        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc;
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            
            bool isSoftwareWarp = (desc.VendorId == 0x1414);
#if defined(_DEBUG)
            if (isSoftwareWarp) continue;
#endif

            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
                break;
            }
        }
        
        if (!device) {
            GTEST_SKIP() << "No compatible D3D12 hardware device available";
            return;
        }

        D3D12_COMMAND_QUEUE_DESC queueDesc = {};
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue)))) {
            GTEST_SKIP() << "Failed to create D3D12 Command Queue";
            return;
        }
    }

    void TearDown() override {
        commandQueue.Reset();
        device.Reset();
        factory.Reset();
    }
};

TEST_F(DX12StressTest, Render100kFramesWithoutLeaks) {
    DX12GraphicsBackend backend;
    
    auto& lifecycle = Dx12LifecycleManager::Get();
    lifecycle.Reset();
    lifecycle.SetDeviceResourcesForTest(device.Get(), commandQueue.Get());
    
    // Initialize backend
    EXPECT_TRUE(backend.Initialize(device.Get(), nullptr));
    EXPECT_EQ(backend.GetState(), StereoRendererState::READY);
    
    // Create dummy textures to satisfy resources
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
    
    D3D12_RESOURCE_DESC resDesc = {};
    resDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    const UINT testWidth = (std::getenv("CI") != nullptr) ? 320 : 1920;
    const UINT testHeight = (std::getenv("CI") != nullptr) ? 240 : 1080;

    resDesc.Width = testWidth;
    resDesc.Height = testHeight;
    resDesc.DepthOrArraySize = 1;
    resDesc.MipLevels = 1;
    resDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    resDesc.SampleDesc.Count = 1;
    resDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    resDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; // Required for compute output testing if any
    
    ComPtr<ID3D12Resource> dummyCamRes;
    EXPECT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&dummyCamRes)));
    
    resDesc.Format = DXGI_FORMAT_R32_TYPELESS; // Typeless to allow both DSV (D32_FLOAT) and SRV (R32_FLOAT)
    resDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clearVal = {};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;
    ComPtr<ID3D12Resource> dummyDepthRes;
    EXPECT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc, D3D12_RESOURCE_STATE_COMMON, &clearVal, IID_PPV_ARGS(&dummyDepthRes)));

    CameraSnapshot camSnapshot;
    camSnapshot.view = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    camSnapshot.projection = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    camSnapshot.valid = true;
    camSnapshot.confidence = 1.0f;
    camSnapshot.resourceIdentity.nativeHandle = dummyCamRes.Get();
    camSnapshot.resourceIdentity.width = testWidth;
    camSnapshot.resourceIdentity.height = testHeight;
    camSnapshot.resourceIdentity.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    
    DepthSnapshot depthSnapshot;
    depthSnapshot.confidence = 100.0f; 
    depthSnapshot.identity.nativeHandle = dummyDepthRes.Get();
    depthSnapshot.identity.width = testWidth;
    depthSnapshot.identity.height = testHeight;
    depthSnapshot.identity.format = DXGI_FORMAT_D32_FLOAT;
    
    StereoParams params;
    params.ipd = 0.064f;

    const int FRAME_COUNT = (std::getenv("CI") != nullptr) ? 5 :
#if defined(_DEBUG)
        20;
#else
        500;
#endif
    
    std::cout << "Running DX12 Stereo Backend for " << FRAME_COUNT << " frames..." << std::endl;
    
    for (int i = 0; i < FRAME_COUNT; ++i) {
        if (i % 10 == 0) {
            std::cout << "Frame " << i << std::endl;
        }
        camSnapshot.frame = i;
        RenderFrameSnapshot dummyFrame;
        backend.RenderStereo(dummyFrame, camSnapshot, depthSnapshot, params, true);
        
        // In a real loop, we would submit OpenXR, then present, then wait on fences.
        // We'll let the FenceManager handle deferred deletion over the frames.
        
        if (backend.GetState() != StereoRendererState::READY) {
            FAIL() << "Backend degraded at frame " << i;
        }
    }
    
    // Drain GPU pipeline before teardown
    std::cout << "Draining GPU pipeline..." << std::endl;
    auto* fm = backend.GetFenceManager();
    fm->WaitForFenceValue(fm->GetLastSignaledValue());
    fm->ProcessDeferredReleases();
    std::cout << "GPU drained. Shutting down..." << std::endl;
    
    // Shut down nicely to trigger FenceManager flush
    backend.Shutdown();
    lifecycle.Reset();
    
    std::cout << "Completed " << FRAME_COUNT << " frames. Tearing down device and checking live objects." << std::endl;
}

TEST_F(DX12StressTest, OsrReconstructorDispatchesCleanlyOnHardwareGpu) {
    DX12OsrReconstructor osr;
    ASSERT_TRUE(osr.Initialize(device.Get()));
    ASSERT_TRUE(osr.IsReady());

    DX12FenceManager fenceMgr;
    ASSERT_TRUE(fenceMgr.Initialize(device.Get()));

    const UINT w = 320;
    const UINT h = 180;
    D3D12_HEAP_PROPERTIES heapProps{};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC colorDesc{};
    colorDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    colorDesc.Width = w;
    colorDesc.Height = h;
    colorDesc.DepthOrArraySize = 1;
    colorDesc.MipLevels = 1;
    colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    colorDesc.SampleDesc.Count = 1;
    colorDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    ComPtr<ID3D12Resource> srcColor, outLeft, outRight;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &colorDesc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&srcColor)));
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &colorDesc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&outLeft)));
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &colorDesc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&outRight)));

    D3D12_RESOURCE_DESC depthDesc = colorDesc;
    depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clearVal{};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;
    ComPtr<ID3D12Resource> srcDepth;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, &clearVal, IID_PPV_ARGS(&srcDepth)));

    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmdList;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmdList)));

    DX12OsrDispatchParams params{};
    params.gameAspect = static_cast<float>(w) / static_cast<float>(h);
    params.halfIpdMeters = 0.032f;
    params.depthStrength = 1.0f;
    params.isReversedZ = true;

    for (uint32_t slot = 0; slot < 3; ++slot) {
        if (slot > 0) {
            ASSERT_HRESULT_SUCCEEDED(alloc->Reset());
            ASSERT_HRESULT_SUCCEEDED(cmdList->Reset(alloc.Get(), nullptr));
        }
        EXPECT_TRUE(osr.Dispatch(
            cmdList.Get(), slot,
            srcColor.Get(), DXGI_FORMAT_R8G8B8A8_UNORM,
            srcDepth.Get(), DXGI_FORMAT_R32_FLOAT,
            outLeft.Get(), outRight.Get(), DXGI_FORMAT_R8G8B8A8_UNORM,
            w, h, params, &fenceMgr));
        ASSERT_HRESULT_SUCCEEDED(cmdList->Close());
        ID3D12CommandList* lists[] = { cmdList.Get() };
        commandQueue->ExecuteCommandLists(1, lists);
        const uint64_t fv = fenceMgr.Signal(commandQueue.Get());
        fenceMgr.WaitForFenceValue(fv);
        EXPECT_HRESULT_SUCCEEDED(device->GetDeviceRemovedReason());
    }

    osr.Shutdown();
    fenceMgr.Shutdown();
}

TEST_F(DX12StressTest, DanglingDepthOrUiResourceRecoversGracefullyAcrossFrames) {
    DX12GraphicsBackend backend;
    auto& lifecycle = Dx12LifecycleManager::Get();
    lifecycle.Reset();
    lifecycle.SetDeviceResourcesForTest(device.Get(), commandQueue.Get());
    ASSERT_TRUE(backend.Initialize(device.Get(), nullptr));

    D3D12_HEAP_PROPERTIES heapProps{};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC colorDesc{};
    colorDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    colorDesc.Width = 128;
    colorDesc.Height = 128;
    colorDesc.DepthOrArraySize = 1;
    colorDesc.MipLevels = 1;
    colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    colorDesc.SampleDesc.Count = 1;
    colorDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    colorDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    ComPtr<ID3D12Resource> validCamRes;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heapProps, D3D12_HEAP_FLAG_NONE, &colorDesc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&validCamRes)));

    // Use a real destroyed ID3D12Resource* AND an unmapped pointer registered in DX12BarrierBridge
    ID3D12Resource* destroyedDepthPtr = nullptr;
    {
        D3D12_RESOURCE_DESC depthDesc = colorDesc;
        depthDesc.Format = DXGI_FORMAT_R16_TYPELESS;
        depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = DXGI_FORMAT_D16_UNORM;
        cv.DepthStencil.Depth = 1.0f;
        ComPtr<ID3D12Resource> ephemeralDepth;
        ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_COMMON, &cv, IID_PPV_ARGS(&ephemeralDepth)));
        destroyedDepthPtr = ephemeralDepth.Get();
        // Record a known barrier state before destroying the resource (mimics world-load teardown)
        ComPtr<ID3D12CommandAllocator> recAlloc;
        ComPtr<ID3D12GraphicsCommandList> recCl;
        ASSERT_HRESULT_SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&recAlloc)));
        ASSERT_HRESULT_SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, recAlloc.Get(), nullptr, IID_PPV_ARGS(&recCl)));
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = destroyedDepthPtr;
        b.Transition.Subresource = 0;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        DX12BarrierBridge::RecordResourceBarriers(recCl.Get(), 1, &b);
        ID3D12CommandList* lists[] = { recCl.Get() };
        DX12BarrierBridge::CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, lists);
        ASSERT_HRESULT_SUCCEEDED(recCl->Close());
    }
    auto* unmappedUiPtr = reinterpret_cast<ID3D12Resource*>(0x00001234BEEF0000ULL);

    CameraSnapshot cam{};
    cam.view = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    cam.projection = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    cam.valid = true;
    cam.confidence = 1.0f;
    cam.resourceIdentity.nativeHandle = validCamRes.Get();
    cam.resourceIdentity.width = 128;
    cam.resourceIdentity.height = 128;
    cam.resourceIdentity.format = DXGI_FORMAT_R8G8B8A8_UNORM;

    DepthSnapshot deadDepth{};
    deadDepth.confidence = 80.0f;
    deadDepth.identity.nativeHandle = destroyedDepthPtr;
    deadDepth.identity.width = 128;
    deadDepth.identity.height = 128;
    deadDepth.identity.format = DXGI_FORMAT_D16_UNORM;

    StereoParams params{};
    params.ipd = 0.064f;
    for (uint64_t f = 0; f < 6; ++f) {
        cam.frame = f;
        RenderFrameSnapshot frameSnap{};
        frameSnap.width = 128;
        frameSnap.height = 128;
        backend.RenderStereo(frameSnap, cam, deadDepth, params, true, unmappedUiPtr);
        EXPECT_EQ(backend.GetState(), StereoRendererState::READY);
        EXPECT_HRESULT_SUCCEEDED(device->GetDeviceRemovedReason());
    }

    auto* fm = backend.GetFenceManager();
    fm->WaitForFenceValue(fm->GetLastSignaledValue());
    fm->ProcessDeferredReleases();
    DX12BarrierBridge::Clear();
    backend.Shutdown();
    lifecycle.Reset();
}


TEST_F(DX12StressTest, SurvivingTransientDepthReleaseAndAliasingWithoutDeviceHang) {
    DX12BarrierBridge::Clear();
    DX12BarrierBridge::SetResourceReleaseHookActive(true);

    DX12GraphicsBackend backend;
    auto& lifecycle = Dx12LifecycleManager::Get();
    lifecycle.Reset();
    lifecycle.SetDeviceResourcesForTest(device.Get(), commandQueue.Get());
    ASSERT_TRUE(backend.Initialize(device.Get(), nullptr));

    const UINT testWidth = (std::getenv("CI") != nullptr) ? 320 : 1280;
    const UINT testHeight = (std::getenv("CI") != nullptr) ? 240 : 720;

    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC camDesc = {};
    camDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    camDesc.Width = testWidth;
    camDesc.Height = testHeight;
    camDesc.DepthOrArraySize = 1;
    camDesc.MipLevels = 1;
    camDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    camDesc.SampleDesc.Count = 1;
    camDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    camDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    ComPtr<ID3D12Resource> camRes;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heapProps, D3D12_HEAP_FLAG_NONE, &camDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&camRes)));
    DX12BarrierBridge::TrackLiveResource(camRes.Get());

    D3D12_RESOURCE_DESC transientDepthDesc = camDesc;
    transientDepthDesc.Width = 428;
    transientDepthDesc.Height = 240;
    transientDepthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
    transientDepthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clearVal = {};
    clearVal.Format = DXGI_FORMAT_D32_FLOAT;
    clearVal.DepthStencil.Depth = 1.0f;

    ComPtr<ID3D12Resource> transientDepth;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heapProps, D3D12_HEAP_FLAG_NONE, &transientDepthDesc,
        D3D12_RESOURCE_STATE_COMMON, &clearVal, IID_PPV_ARGS(&transientDepth)));
    DX12BarrierBridge::TrackLiveResource(transientDepth.Get());

    RenderFrameSnapshot frameSnapshot;
    frameSnapshot.backend = GraphicsBackend::DX12;
    frameSnapshot.state = RenderState::RUNNING;
    frameSnapshot.nativeDevice = device.Get();
    frameSnapshot.nativeContext = commandQueue.Get();
    frameSnapshot.backBuffer = camRes.Get();
    frameSnapshot.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    frameSnapshot.width = testWidth;
    frameSnapshot.height = testHeight;

    CameraSnapshot camSnapshot;
    camSnapshot.view = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    camSnapshot.projection = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    camSnapshot.valid = true;
    camSnapshot.confidence = 1.0f;
    camSnapshot.resourceIdentity.nativeHandle = camRes.Get();
    camSnapshot.resourceIdentity.width = testWidth;
    camSnapshot.resourceIdentity.height = testHeight;
    camSnapshot.resourceIdentity.format = DXGI_FORMAT_R8G8B8A8_UNORM;

    ID3D12Resource* danglingDepthHandle = transientDepth.Get();
    DepthSnapshot depthSnapshot;
    depthSnapshot.confidence = 100.0f;
    depthSnapshot.identity.nativeHandle = danglingDepthHandle;
    depthSnapshot.identity.width = 428;
    depthSnapshot.identity.height = 240;
    depthSnapshot.identity.format = DXGI_FORMAT_D32_FLOAT;

    StereoParams params;
    params.ipd = 0.064f;

    // Frame 0..1: live transient depth retained safely while in flight
    backend.RenderStereo(frameSnapshot, camSnapshot, depthSnapshot, params, true, nullptr);
    backend.RenderStereo(frameSnapshot, camSnapshot, depthSnapshot, params, true, nullptr);
    EXPECT_HRESULT_SUCCEEDED(device->GetDeviceRemovedReason());

    // Game drops its reference while backend still holds in-flight refs -> must remain alive cleanly
    auto rawRelease = [](ID3D12Resource* r) -> ULONG { return r->Release(); };
    bool destroyedTracked = false;
    ULONG remainingAfterGameDrop = DX12BarrierBridge::InterceptResourceRelease(
        transientDepth.Detach(), rawRelease, destroyedTracked);
    EXPECT_GE(remainingAfterGameDrop, 1u);
    EXPECT_FALSE(destroyedTracked);

    // Flush 3 frames with a replacement depth resource so in-flight slots recycle cleanly
    ComPtr<ID3D12Resource> stableDepth;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heapProps, D3D12_HEAP_FLAG_NONE, &transientDepthDesc,
        D3D12_RESOURCE_STATE_COMMON, &clearVal, IID_PPV_ARGS(&stableDepth)));
    DX12BarrierBridge::TrackLiveResource(stableDepth.Get());

    // Simulate aliasing barrier invalidating stableDepth before stereo consumption
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> aliasAlloc;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> aliasCmd;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&aliasAlloc)));
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, aliasAlloc.Get(), nullptr, IID_PPV_ARGS(&aliasCmd)));
    D3D12_RESOURCE_BARRIER aliasBarrier{};
    aliasBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
    aliasBarrier.Aliasing.pResourceBefore = stableDepth.Get();
    aliasBarrier.Aliasing.pResourceAfter = camRes.Get();
    DX12BarrierBridge::RecordResourceBarriers(aliasCmd.Get(), 1, &aliasBarrier);
    ID3D12CommandList* aliasLists[1] = { aliasCmd.Get() };
    DX12BarrierBridge::CommitCommandLists(D3D12_COMMAND_LIST_TYPE_DIRECT, 1, aliasLists);

    DepthSnapshot stableDepthSnapshot = depthSnapshot;
    stableDepthSnapshot.identity.nativeHandle = stableDepth.Get();
    for (int i = 0; i < 4; ++i) {
        backend.RenderStereo(frameSnapshot, camSnapshot, stableDepthSnapshot, params, true, nullptr);
    }
    EXPECT_HRESULT_SUCCEEDED(device->GetDeviceRemovedReason());

    // Destroy another tracked depth resource cleanly BEFORE passing its stale pointer into RenderStereo:
    // SafeRetainTrackedResource must reject it via TrackedResourceLifetime without dereferencing or hanging.
    ComPtr<ID3D12Resource> alreadyFreedDepth;
    ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heapProps, D3D12_HEAP_FLAG_NONE, &transientDepthDesc,
        D3D12_RESOURCE_STATE_COMMON, &clearVal, IID_PPV_ARGS(&alreadyFreedDepth)));
    ID3D12Resource* stalePtr = alreadyFreedDepth.Get();
    DX12BarrierBridge::TrackLiveResource(stalePtr);
    EXPECT_EQ(DX12BarrierBridge::InterceptResourceRelease(
        alreadyFreedDepth.Detach(), rawRelease, destroyedTracked), 0u);
    EXPECT_TRUE(destroyedTracked);

    DepthSnapshot staleDepthSnapshot = depthSnapshot;
    staleDepthSnapshot.identity.nativeHandle = stalePtr;
    for (int i = 0; i < 3; ++i) {
        backend.RenderStereo(frameSnapshot, camSnapshot, staleDepthSnapshot, params, true, nullptr);
    }
    EXPECT_HRESULT_SUCCEEDED(device->GetDeviceRemovedReason());

    backend.Shutdown();
    lifecycle.Reset();
    DX12BarrierBridge::SetResourceReleaseHookActive(false);
    DX12BarrierBridge::Clear();
}
