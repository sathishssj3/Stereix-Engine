#include <gtest/gtest.h>
#include <cmath>
#include "hooks/dxgi_factory_hook.h"
#include "hooks/input_hook.h"
#include "hooks/input_manager.h"
#include "rendering/dx12/dx12_stereo_resource_manager.h"
#include "rendering/dx12/dx12_descriptor_tracker.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/dx11/dx11_lifecycle_manager.h"
#include "rendering/dx12/dx12_fence_manager.h"

#pragma comment(lib, "d3d12.lib")

// Defined by dllmain.cpp in vrinject.dll; stubbed here for standalone test executable linkage
HMODULE g_hModule = nullptr;

using namespace vrinject;

TEST(Dx12ResizeAndQueueCaptureTest, ScopedCaptureSuppressionNestingAndReset) {
    // HIGH-12: Prevents DX12Hook::Initialize() dummy swapchain from poisoning g_capturedCommandQueue
    EXPECT_FALSE(DXGIFactoryHook::IsInternalInitSuppressed());
    {
        DXGIFactoryHook::ScopedCaptureSuppression outer;
        EXPECT_TRUE(DXGIFactoryHook::IsInternalInitSuppressed());
        {
            DXGIFactoryHook::ScopedCaptureSuppression inner;
            EXPECT_TRUE(DXGIFactoryHook::IsInternalInitSuppressed());
        }
        EXPECT_TRUE(DXGIFactoryHook::IsInternalInitSuppressed());
    }
    EXPECT_FALSE(DXGIFactoryHook::IsInternalInitSuppressed());

    DXGIFactoryHook::ClearCapturedCommandQueue();
    EXPECT_EQ(DXGIFactoryHook::GetCapturedCommandQueue().Get(), nullptr);
}

TEST(Dx12ResizeAndQueueCaptureTest, StereoResourceManagerRingBufferAndNullFenceHandleResize) {
    // HIGH-08: Ring buffer constants (1 CBV + 3 SRV [Color, Depth, UiOverlay] + 2 UAV = 6) and null-safe HandleResize
    EXPECT_EQ(DX12StereoResourceManager::MAX_FRAMES_IN_FLIGHT, 3u);
    EXPECT_EQ(DX12StereoResourceManager::DESCRIPTORS_PER_FRAME, 6u);

    DX12StereoResourceManager mgr;
    EXPECT_FALSE(mgr.HandleResize(1920, 1080));
    EXPECT_FALSE(mgr.HandleResize(0, 0));
}

TEST(Dx12ResizeAndQueueCaptureTest, InputHookAllowlistsOnlyVerifiedVrMirrorProcesses) {
    // HIGH-04: Low-level keyboard/mouse forwarding must ONLY target verified VR mirror/compositor windows
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\SteamVR\\bin\\win64\\vrmonitor.exe"));
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files\\SteamVR\\vrcompositor.exe"));
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files\\Oculus\\Support\\oculus-diagnostics\\OculusMirror.exe"));
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files\\Virtual Desktop Streamer\\VirtualDesktop.Streamer.exe"));
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"vdstreamer.exe"));
    EXPECT_TRUE(InputHook::IsVerifiedVrMirrorProcessName(L"ALVR_Dashboard.exe"));

    // Must reject browsers, password managers, chat apps, editors, and spoofed filenames
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(nullptr));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L""));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Program Files\\KeePassXC\\KeePassXC.exe"));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Windows\\System32\\notepad.exe"));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Temp\\evil_vrmonitor.exe"));
    EXPECT_FALSE(InputHook::IsVerifiedVrMirrorProcessName(L"C:\\Temp\\vrmonitor.exe.exe"));
}

namespace {
void DummyUntrustedCreateSwapChainTarget() {}
} // namespace

TEST(Dx12ResizeAndQueueCaptureTest, ResolveSystemDxgiVtableTargetResolvesValidAndRejectsUntrusted) {
    EXPECT_EQ(DXGIFactoryHook::ResolveSystemDxgiVtableTarget(nullptr, 15), nullptr);

    void* fakeVtable[2] = {
        reinterpret_cast<void*>(&DummyUntrustedCreateSwapChainTarget),
        nullptr,
    };
    EXPECT_EQ(DXGIFactoryHook::ResolveSystemDxgiVtableTarget(fakeVtable, 0), nullptr);

    IDXGIFactory2* factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    ASSERT_TRUE(SUCCEEDED(hr));
    ASSERT_NE(factory, nullptr);

    void** vtable = *reinterpret_cast<void***>(factory);
    ASSERT_NE(vtable, nullptr);
    EXPECT_EQ(DXGIFactoryHook::ResolveSystemDxgiVtableTarget(vtable, 10), vtable[10]);
    EXPECT_EQ(DXGIFactoryHook::ResolveSystemDxgiVtableTarget(vtable, 15), vtable[15]);
    EXPECT_NE(vtable[10], nullptr);
    EXPECT_NE(vtable[15], nullptr);

    factory->Release();
}

TEST(Dx12ResizeAndQueueCaptureTest, Dx12AndDx11ResetThenResizeDoesNotDeadlockInResizePending) {
    auto& dx12Mgr = Dx12LifecycleManager::Get();
    dx12Mgr.Reset();
    dx12Mgr.ResetSwapchain();
    dx12Mgr.ReleaseSwapchainReferences();
    dx12Mgr.NotifyResizeComplete();
    EXPECT_EQ(dx12Mgr.GetState(), RenderState::UNINITIALIZED);
    EXPECT_EQ(dx12Mgr.GetMainQueueComPtr().Get(), nullptr);

    auto& dx11Mgr = Dx11LifecycleManager::Get();
    dx11Mgr.Reset();
    dx11Mgr.ResetSwapchain();
    dx11Mgr.ReleaseSwapchainReferences();
    dx11Mgr.NotifyResizeComplete();
    EXPECT_EQ(dx11Mgr.GetState(), RenderState::UNINITIALIZED);
}

TEST(Dx12ResizeAndQueueCaptureTest, Dx12FenceManagerWaitOnQueueNullSafetyAndCrossQueueSync) {
    DX12FenceManager fm;
    EXPECT_FALSE(fm.WaitOnQueue(nullptr, 1));
    EXPECT_EQ(fm.Signal(nullptr), 0ULL);

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) || !device) {
        return; // Headless / no D3D12 adapter
    }

    ASSERT_TRUE(fm.Initialize(device.Get()));
    D3D12_COMMAND_QUEUE_DESC qDesc{};
    qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;

    Microsoft::WRL::ComPtr<ID3D12CommandQueue> qGame;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> qOxr;
    ASSERT_TRUE(SUCCEEDED(device->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&qGame))));
    ASSERT_TRUE(SUCCEEDED(device->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&qOxr))));

    EXPECT_FALSE(fm.WaitOnQueue(qOxr.Get(), 0));

    const uint64_t v1 = fm.Signal(qGame.Get());
    EXPECT_GT(v1, 0ULL);
    EXPECT_TRUE(fm.WaitOnQueue(qOxr.Get(), v1));

    const uint64_t v2 = fm.Signal(qOxr.Get());
    EXPECT_GT(v2, v1);
    EXPECT_TRUE(fm.WaitOnQueue(qGame.Get(), v2));

    fm.WaitForFenceValue(v2);
    EXPECT_GE(fm.GetCompletedValue(), v2);
    fm.Shutdown();
}

TEST(Dx12ResizeAndQueueCaptureTest, BarrierDrivenDepthDiscoveryFiltersReadableAndEvicts) {
    Dx12DescriptorTracker& tracker = Dx12DescriptorTracker::Get();
    tracker.Clear();
    EXPECT_FALSE(tracker.HasObservedReadableBarrierDepth());

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) || !device) {
        return; // Headless / no D3D12 adapter
    }

    D3D12_HEAP_PROPERTIES heapProps{};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

    auto makeDepthTex = [&](DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 1920;
        desc.Height = 1080;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = fmt;
        desc.SampleDesc.Count = 1;
        desc.Flags = flags;
        D3D12_CLEAR_VALUE clearVal{};
        clearVal.Format = (fmt == DXGI_FORMAT_R32G8X24_TYPELESS) ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_D32_FLOAT;
        clearVal.DepthStencil.Depth = 0.0f;
        Microsoft::WRL::ComPtr<ID3D12Resource> res;
        HRESULT hr = device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearVal, IID_PPV_ARGS(&res));
        EXPECT_TRUE(SUCCEEDED(hr));
        return res;
    };

    Microsoft::WRL::ComPtr<ID3D12Resource> readableDepth =
        makeDepthTex(DXGI_FORMAT_R32G8X24_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    Microsoft::WRL::ComPtr<ID3D12Resource> deniedDepth =
        makeDepthTex(DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
    ASSERT_NE(readableDepth.Get(), nullptr);
    ASSERT_NE(deniedDepth.Get(), nullptr);

    GraphicsResourceIdentity id{};
    bool isDepthToSrv = false;

    // Non-depth barrier must be ignored
    EXPECT_FALSE(tracker.ObserveDepthTransitionBarrier(
        readableDepth.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, id, isDepthToSrv));
    EXPECT_FALSE(tracker.HasObservedReadableBarrierDepth());

    // DENY_SHADER_RESOURCE depth must be rejected
    EXPECT_FALSE(tracker.ObserveDepthTransitionBarrier(
        deniedDepth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, id, isDepthToSrv));
    EXPECT_FALSE(tracker.HasObservedReadableBarrierDepth());

    // Readable typeless scene depth transitioning DEPTH_WRITE -> SRV must register
    EXPECT_TRUE(tracker.ObserveDepthTransitionBarrier(
        readableDepth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, id, isDepthToSrv));
    EXPECT_TRUE(isDepthToSrv);
    EXPECT_TRUE(tracker.HasObservedReadableBarrierDepth());
    EXPECT_EQ(id.backend, GraphicsBackend::DX12);
    EXPECT_EQ(id.nativeHandle, readableDepth.Get());
    EXPECT_EQ(id.width, 1920u);
    EXPECT_EQ(id.height, 1080u);
    EXPECT_EQ(id.format, static_cast<int64_t>(DXGI_FORMAT_R32G8X24_TYPELESS));

    // Releasing resource evicts its barrier cache entry; Clear resets barrier depth flag
    tracker.OnResourceReleased(readableDepth.Get());
    tracker.Clear();
    EXPECT_FALSE(tracker.HasObservedReadableBarrierDepth());
}

TEST(Dx12ResizeAndQueueCaptureTest, InputHookGetCapabilitiesEmulatesVirtualGamepadWhenVrActive) {
    InputHook& hook = InputHook::GetInstance();
    InputHook::XInputGetCapabilities_t fakeDisconnected = [](DWORD, DWORD, XINPUT_CAPABILITIES*) -> DWORD {
        return ERROR_DEVICE_NOT_CONNECTED;
    };

    hook.SetVRControllersActive(false);
    XINPUT_CAPABILITIES caps{};
    EXPECT_EQ(hook.ProcessHookedXInputGetCapabilities(0, 0, &caps, fakeDisconnected),
              static_cast<DWORD>(ERROR_DEVICE_NOT_CONNECTED));

    hook.SetVRControllersActive(true);
    EXPECT_EQ(hook.ProcessHookedXInputGetCapabilities(0, 0, &caps, fakeDisconnected),
              static_cast<DWORD>(ERROR_SUCCESS));
    EXPECT_EQ(caps.Type, XINPUT_DEVTYPE_GAMEPAD);
    EXPECT_EQ(caps.SubType, XINPUT_DEVSUBTYPE_GAMEPAD);
    EXPECT_EQ(caps.Gamepad.wButtons, static_cast<WORD>(0xF3FF));

    // Slot 1 remains disconnected when only slot 0 virtual Touch gamepad is active
    XINPUT_CAPABILITIES slot1Caps{};
    EXPECT_EQ(hook.ProcessHookedXInputGetCapabilities(1, 0, &slot1Caps, fakeDisconnected),
              static_cast<DWORD>(ERROR_DEVICE_NOT_CONNECTED));

    hook.SetVRControllersActive(false);
}

TEST(Dx12ResizeAndQueueCaptureTest, HmdRelativeStickTransformAndDeadzone) {
    // Radial deadzone zeroes stick drift < 0.16 and rescales full deflection cleanly to 1.0
    float dx = 0.0f, dy = 0.0f;
    InputManager::ApplyRadialDeadzone(0.10f, -0.08f, 0.16f, dx, dy);
    EXPECT_NEAR(dx, 0.0f, 1e-5f);
    EXPECT_NEAR(dy, 0.0f, 1e-5f);

    InputManager::ApplyRadialDeadzone(0.0f, 1.0f, 0.16f, dx, dy);
    EXPECT_NEAR(dx, 0.0f, 1e-5f);
    EXPECT_NEAR(dy, 1.0f, 1e-5f);

    // 1. Identity HMD (0 deg): stick Forward (0, 1) -> (0, 1)
    StereixPose6DOF idPose{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 3u};
    float ox = 0.0f, oy = 0.0f;
    InputManager::TransformStickToHmdForward(0.0f, 1.0f, idPose, ox, oy);
    EXPECT_NEAR(ox, 0.0f, 1e-4f);
    EXPECT_NEAR(oy, 1.0f, 1e-4f);

    // 2. HMD turned 90 deg Right (-pi/2 around RH +Y): stick Forward (0, 1) -> (+1, 0) (East)
    const float halfRight = -0.78539816339f;
    StereixPose6DOF right90{0.0f, std::sin(halfRight), 0.0f, std::cos(halfRight), 0.0f, 0.0f, 0.0f, 3u};
    InputManager::TransformStickToHmdForward(0.0f, 1.0f, right90, ox, oy);
    EXPECT_NEAR(ox, 1.0f, 1e-4f);
    EXPECT_NEAR(oy, 0.0f, 1e-4f);

    // 3. HMD turned 90 deg Left (+pi/2 around RH +Y): stick Forward (0, 1) -> (-1, 0) (West)
    const float halfLeft = 0.78539816339f;
    StereixPose6DOF left90{0.0f, std::sin(halfLeft), 0.0f, std::cos(halfLeft), 0.0f, 0.0f, 0.0f, 3u};
    InputManager::TransformStickToHmdForward(0.0f, 1.0f, left90, ox, oy);
    EXPECT_NEAR(ox, -1.0f, 1e-4f);
    EXPECT_NEAR(oy, 0.0f, 1e-4f);

    // 4. HMD turned 180 deg: stick Forward (0, 1) -> (0, -1)
    StereixPose6DOF back180{0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 3u};
    InputManager::TransformStickToHmdForward(0.0f, 1.0f, back180, ox, oy);
    EXPECT_NEAR(ox, 0.0f, 1e-4f);
    EXPECT_NEAR(oy, -1.0f, 1e-4f);
}
