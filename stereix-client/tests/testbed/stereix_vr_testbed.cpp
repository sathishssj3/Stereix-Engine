// Stereix VR Testbed (M0 Foundational Standalone Validation Suite)
// Non-shipping executable validating Scenarios #1, #2, #3, #4, and #6:
//   #1 Stereo Calibration & Eye Alignment
//   #2 HMD 6DOF & Reference Space Recenter
//   #3 Camera Transform Matrix Suite (LH/RH, Row/Col, Reverse-Z/Normal-Z)
//   #4 Real DX12 Hardware GPU OSR Disparity & 9-Gate Validation Audit
//   #6 DX12 Scratch Resize Storm + Live OpenXR Pacing (Null Driver vs Physical HMD)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "core/graphics_types.h"
#include "heuristics/depth_candidate.h"
#include "heuristics/depth_validator.h"
#include "openxr/openxr_frame_submitter.h"
#include "openxr/openxr_health_monitor.h"
#include "openxr/openxr_runtime_manager.h"
#include "openxr/openxr_swapchain_manager.h"
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_gpu_profiler.h"
#include "rendering/dx12/dx12_osr_reconstructor.h"
#include "rendering/stereo/stereo_camera_generator.h"
#include "vr/vr_pose_rig.h"

using Microsoft::WRL::ComPtr;
using namespace vrinject;
using namespace vrinject::openxr;

namespace {

constexpr UINT AlignUp256(UINT v) { return (v + 255u) & ~255u; }

struct BenchmarkStats {
    double meanMs = 0.0;
    double minMs = 0.0;
    double p95Ms = 0.0;
    double maxMs = 0.0;
};

BenchmarkStats ComputeStats(std::vector<double> samples) {
    BenchmarkStats s;
    if (samples.empty()) return s;
    std::sort(samples.begin(), samples.end());
    double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    s.meanMs = sum / static_cast<double>(samples.size());
    s.minMs = samples.front();
    s.maxMs = samples.back();
    const size_t p95Idx = std::min(samples.size() - 1, (samples.size() * 95u) / 100u);
    s.p95Ms = samples[p95Idx];
    return s;
}

bool HasFlag(int argc, char** argv, const char* flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], flag) == 0) return true;
    }
    return false;
}

uint32_t GetArgU32(int argc, char** argv, const char* key, uint32_t fallback) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], key) == 0) {
            return static_cast<uint32_t>(std::strtoul(argv[i + 1], nullptr, 10));
        }
    }
    return fallback;
}

Matrix4x4 MakeIdentityMatrix() {
    Matrix4x4 m{};
    m.m[0][0] = 1.0f;
    m.m[1][1] = 1.0f;
    m.m[2][2] = 1.0f;
    m.m[3][3] = 1.0f;
    return m;
}

Matrix4x4 MakePerspectiveProj(bool leftHanded, bool reversedZ, float tanHalfX, float tanHalfY, float nearZ, float farZ) {
    Matrix4x4 p{};
    p.m[0][0] = 1.0f / tanHalfX;
    p.m[1][1] = 1.0f / tanHalfY;
    const float denom = farZ - nearZ;
    if (leftHanded) {
        if (reversedZ) {
            p.m[2][2] = nearZ / -denom; // mapped [near,far] -> [1,0]
            p.m[3][2] = (farZ * nearZ) / denom;
        } else {
            p.m[2][2] = farZ / denom;
            p.m[3][2] = -(farZ * nearZ) / denom;
        }
        p.m[2][3] = 1.0f;
    } else {
        if (reversedZ) {
            p.m[2][2] = nearZ / denom;
            p.m[3][2] = (farZ * nearZ) / denom;
        } else {
            p.m[2][2] = -farZ / denom;
            p.m[3][2] = -(farZ * nearZ) / denom;
        }
        p.m[2][3] = -1.0f;
    }
    return p;
}

bool CheckScenario1_StereoCalibration() {
    std::cout << "\n[Scenario #1] Stereo Calibration & Eye Alignment\n";

    // Quest 3-like asymmetric canted tangents: wider outward than inward
    RenderFrameSnapshot rf;
    rf.leftPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    rf.rightPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    rf.leftPose.position = {-0.032f, 0.0f, 0.0f};
    rf.rightPose.position = {0.032f, 0.0f, 0.0f};
    // OpenXR XrFovf order is {angleLeft, angleRight, angleUp, angleDown}
    rf.leftFov = {std::atan(-1.19f), std::atan(0.88f), std::atan(1.01f), std::atan(-1.04f)};
    rf.rightFov = {std::atan(-0.88f), std::atan(1.19f), std::atan(1.01f), std::atan(-1.04f)};

    CameraSnapshot cam;
    cam.valid = true;
    cam.confidence = 0.99f;
    cam.isLeftHanded = true;
    cam.reversedZ = true;
    cam.view = MakeIdentityMatrix();
    cam.projection = MakePerspectiveProj(true, true, 1.0f, 0.5625f, 0.1f, 1000.0f);

    StereoConstants sc;
    sc.ipd = 0.064f;
    sc.convergence = 2.0f;

    EyeView left{}, right{};
    StereoCameraGenerator::Generate(rf, cam, sc, left, right);

    const bool eyePosOk = std::fabs(left.eyePosition.x + 0.032f) < 1e-4f &&
                          std::fabs(right.eyePosition.x - 0.032f) < 1e-4f;
    const bool cantOpposite = (left.projection.m[2][0] * right.projection.m[2][0]) < 0.0f;

    // Square-pixel recommended dimensions alignment check
    uint32_t recW = 0, recH = 0;
    OsrProjectionMath::ComputeSquarePixelEyeDims(2064u, 2208u, 1.0f, recW, recH);
    const bool dimsAligned = (recW % 8u == 0u) && (recH % 8u == 0u) &&
                             std::fabs((static_cast<float>(recW) / recH) - (2064.0f / 2208.0f)) < 0.02f;

    // Optical center infinity round-trip check
    float rx = 0.0f, ry = 0.0f, outU = 0.0f, outV = 0.0f;
    const float questLeftTan[4] = {-1.19f, 0.88f, -1.04f, 1.01f};
    OsrProjectionMath::EyeUvToTanRay(0.5f, 0.5f, questLeftTan, rx, ry);
    OsrProjectionMath::TanRayToEyeUv(rx, ry, questLeftTan, outU, outV);
    const bool rayOk = std::fabs(outU - 0.5f) < 1e-5f && std::fabs(outV - 0.5f) < 1e-5f;

    std::cout << "  EyePos L/R: (" << left.eyePosition.x << ", " << right.eyePosition.x << ") m"
              << " | Asymmetric m[2][0] L=" << left.projection.m[2][0] << " R=" << right.projection.m[2][0]
              << " | AlignedEye=" << recW << "x" << recH << "\n";

    const bool pass = eyePosOk && cantOpposite && dimsAligned && rayOk;
    std::cout << "  -> " << (pass ? "PASS" : "FAIL") << "\n";
    return pass;
}

bool CheckScenario2_Hmd6DofReferenceSpace() {
    std::cout << "\n[Scenario #2] HMD 6DOF Pose Packet & Reference Space Recenter\n";

    VrPoseRig rig;
    auto makePose = [](float yawDeg, float pitchDeg, float x, float y, float z) {
        constexpr float kPi = 3.14159265358979323846f;
        const float hy = (yawDeg * kPi / 180.0f) * 0.5f;
        const float hp = (pitchDeg * kPi / 180.0f) * 0.5f;
        // q = qYaw * qPitch
        float cy = std::cos(hy), sy = std::sin(hy);
        float cp = std::cos(hp), sp = std::sin(hp);
        StereixPose6DOF p{};
        p.qx = cy * sp;
        p.qy = sy * cp;
        p.qz = -sy * sp;
        p.qw = cy * cp;
        p.px = x;
        p.py = y;
        p.pz = z;
        p.validFlags = 3u;
        return p;
    };

    const StereixFovTangents symFov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState handL{}, handR{};
    handL.gripPose = makePose(0.0f, 0.0f, -0.22f, 1.25f, -0.35f);
    handL.aimPose = handL.gripPose;
    handL.isTracked = true;
    handR.gripPose = makePose(0.0f, 0.0f, 0.22f, 1.25f, -0.35f);
    handR.aimPose = handR.gripPose;
    handR.isTracked = true;

    // Simulate standing user rotated 75 deg yaw & shifted to (1.5, 1.65, -0.8) then recentered
    const StereixPose6DOF lEye = makePose(75.0f, 12.0f, 1.5f - 0.032f, 1.65f, -0.8f);
    const StereixPose6DOF rEye = makePose(75.0f, 12.0f, 1.5f + 0.032f, 1.65f, -0.8f);
    rig.RequestRecenter();
    const bool pub1 = rig.PublishFrame(1000000LL, lEye, symFov, rEye, symFov, handL, handR, false);
    const VrFramePosePacket pkt1 = rig.ReadLatest();

    // Standing STAGE recenter preserves standing floor height (py=1.65m) while zeroing horizontal X/Z & yaw;
    // seatedMode=true also zeroes Y.
    const bool recenterOriginOk =
        std::fabs(pkt1.calibratedHeadPose.px) < 1e-3f &&
        std::fabs(pkt1.calibratedHeadPose.py - 1.65f) < 1e-3f &&
        std::fabs(pkt1.calibratedHeadPose.pz) < 1e-3f;
    const float yawAfterRecenter = VrPoseRig::ExtractYawRad(pkt1.calibratedHeadPose);
    const bool yawLeveledOk = std::fabs(yawAfterRecenter) < 0.02f;

    // Seated mode test
    rig.RequestRecenter();
    const bool pubSeated = rig.PublishFrame(1500000LL, lEye, symFov, rEye, symFov, handL, handR, true);
    const VrFramePosePacket pktSeated = rig.ReadLatest();
    const bool seatedZeroYOk = pubSeated && std::fabs(pktSeated.calibratedHeadPose.py) < 1e-3f;

    // Verify NaN rejection sets trackingValid=false while preserving last finite timestamp & calibrated pose
    StereixPose6DOF nanEye = lEye;
    nanEye.py = std::numeric_limits<float>::quiet_NaN();
    const bool rejectedNan = !rig.PublishFrame(2000000LL, nanEye, symFov, rEye, symFov, handL, handR, false);
    const VrFramePosePacket pktAfter = rig.ReadLatest();
    const bool preservedPacket =
        (pktAfter.predictedDisplayTimeNs == 1500000LL) &&
        !pktAfter.trackingValid &&
        std::isfinite(pktAfter.calibratedHeadPose.py);

    std::cout << "  Standing Stage Pos=(" << pkt1.calibratedHeadPose.px << ","
              << pkt1.calibratedHeadPose.py << "," << pkt1.calibratedHeadPose.pz << ")"
              << " | Seated Y=" << pktSeated.calibratedHeadPose.py
              << " | ResidualYawRad=" << yawAfterRecenter
              << " | NaNGuard=" << (rejectedNan && preservedPacket ? "OK" : "FAIL") << "\n";

    const bool pass = pub1 && recenterOriginOk && yawLeveledOk && seatedZeroYOk && rejectedNan && preservedPacket;
    std::cout << "  -> " << (pass ? "PASS" : "FAIL") << "\n";
    return pass;
}

bool CheckScenario3_CameraTransformMatrixSuite() {
    std::cout << "\n[Scenario #3] Camera Transform Matrix Suite (LH/RH, Reverse-Z/Normal-Z)\n";

    RenderFrameSnapshot rf;
    rf.leftPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    rf.rightPose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
    rf.leftFov = {-0.785398f, 0.785398f, 0.785398f, -0.785398f};
    rf.rightFov = rf.leftFov;

    StereoConstants sc;
    sc.ipd = 0.064f;
    sc.convergence = 3.0f;

    bool allFinite = true;
    bool allSignOk = true;
    const bool modes[4][2] = {
        {true, true},   // LH + Reverse-Z (RE Engine / DX12 UE)
        {true, false},  // LH + Normal-Z  (DX11)
        {false, true},  // RH + Reverse-Z (Vulkan / modern engines)
        {false, false}  // RH + Normal-Z  (classic GL/VK)
    };

    for (const auto& m : modes) {
        CameraSnapshot cam;
        cam.valid = true;
        cam.confidence = 0.95f;
        cam.isLeftHanded = m[0];
        cam.reversedZ = m[1];
        cam.view = MakeIdentityMatrix();
        cam.projection = MakePerspectiveProj(m[0], m[1], 1.0f, 0.5625f, 0.1f, 1000.0f);

        EyeView l{}, r{};
        StereoCameraGenerator::Generate(rf, cam, sc, l, r);

        for (int i = 0; i < 16; ++i) {
            if (!std::isfinite(l.view.m16[i]) || !std::isfinite(l.projection.m16[i]) ||
                !std::isfinite(r.view.m16[i]) || !std::isfinite(r.projection.m16[i])) {
                allFinite = false;
            }
        }
        // Left eye world X is negative relative to head center; right eye world X is positive
        if (!(l.eyePosition.x < -0.025f && r.eyePosition.x > 0.025f)) {
            allSignOk = false;
        }
        std::cout << "  [" << (m[0] ? "LH" : "RH") << " + " << (m[1] ? "RevZ" : "NormZ") << "] "
                  << "eyeL.x=" << l.eyePosition.x << " view[3][0]=" << l.view.m[3][0]
                  << " | proj[2][0]=" << l.projection.m[2][0] << "\n";
    }

    const bool pass = allFinite && allSignOk;
    std::cout << "  -> " << (pass ? "PASS" : "FAIL") << "\n";
    return pass;
}

struct DX12TestContext {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> cmdList;
    DX12FenceManager fenceMgr;
    std::string adapterName;
    LUID adapterLuid{};
    bool debugLayerActive = false;

    bool Init(const LUID* preferredLuid, bool enableDebugLayer) {
        if (enableDebugLayer) {
            ComPtr<ID3D12Debug> dbg;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) {
                dbg->EnableDebugLayer();
                debugLayerActive = true;
            }
        }
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

        ComPtr<IDXGIAdapter1> chosen;
        ComPtr<IDXGIAdapter1> fallbackHw;
        for (UINT i = 0; ; ++i) {
            ComPtr<IDXGIAdapter1> cand;
            if (factory->EnumAdapters1(i, &cand) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc{};
            cand->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (preferredLuid && std::memcmp(&desc.AdapterLuid, preferredLuid, sizeof(LUID)) == 0) {
                chosen = cand;
                adapterLuid = desc.AdapterLuid;
                break;
            }
            // Prefer discrete NVIDIA/AMD adapter if multiple GPUs exist (laptop hybrid iGPU+dGPU)
            if (!fallbackHw || desc.DedicatedVideoMemory > 2000ULL * 1024ULL * 1024ULL) {
                fallbackHw = cand;
                if (!preferredLuid && desc.DedicatedVideoMemory > 2000ULL * 1024ULL * 1024ULL) {
                    chosen = cand;
                    adapterLuid = desc.AdapterLuid;
                    break;
                }
            }
        }
        if (!chosen) chosen = fallbackHw;

        if (chosen) {
            DXGI_ADAPTER_DESC1 desc{};
            chosen->GetDesc1(&desc);
            adapterLuid = desc.AdapterLuid;
            char nameUtf8[256]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, nameUtf8, sizeof(nameUtf8), nullptr, nullptr);
            adapterName = nameUtf8;
            if (FAILED(D3D12CreateDevice(chosen.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
                return false;
            }
        } else {
            ComPtr<IDXGIAdapter> warp;
            if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) return false;
            adapterName = "WARP Software Adapter";
            if (FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
                return false;
            }
        }

        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) return false;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) return false;
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmdList)))) return false;
        cmdList->Close();
        return fenceMgr.Initialize(device.Get());
    }

    bool FlushCmdList() {
        const HRESULT hr = cmdList->Close();
        if (FAILED(hr)) return false;
        ID3D12CommandList* lists[] = {cmdList.Get()};
        queue->ExecuteCommandLists(1, lists);
        const uint64_t val = fenceMgr.Signal(queue.Get());
        fenceMgr.WaitForFenceValue(val);
        fenceMgr.ProcessDeferredReleases();
        return true;
    }

    bool ResetCmdList() {
        if (FAILED(allocator->Reset())) return false;
        return SUCCEEDED(cmdList->Reset(allocator.Get(), nullptr));
    }

    void Shutdown() {
        fenceMgr.Shutdown();
        cmdList.Reset();
        allocator.Reset();
        queue.Reset();
        device.Reset();
        factory.Reset();
    }
};

bool CreateTexture2D(
    ID3D12Device* dev,
    uint32_t w,
    uint32_t h,
    DXGI_FORMAT fmt,
    D3D12_RESOURCE_FLAGS flags,
    D3D12_RESOURCE_STATES initialState,
    ComPtr<ID3D12Resource>& outTex)
{
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = fmt;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags = flags;
    return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initialState, nullptr, IID_PPV_ARGS(&outTex)));
}

bool CreateBuffer(ID3D12Device* dev, uint64_t sizeBytes, D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& outBuf) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heapType;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = sizeBytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&outBuf)));
}

void BarrierTex(ID3D12GraphicsCommandList* cl, ID3D12Resource* res, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    cl->ResourceBarrier(1, &b);
}

bool CheckScenario4_DepthOsrGpuAndValidation(DX12TestContext& dx, uint32_t osrIterations, BenchmarkStats& outGpuStats, BenchmarkStats& outCpuStats) {
    std::cout << "\n[Scenario #4] Real DX12 Hardware GPU OSR & DepthValidator Audit (" << dx.adapterName << ")\n";

    // Audit current v0.1.149 DepthValidator behavior against real swapchain profiles
    auto evalCandidate = [](uint32_t w, uint32_t h, int64_t fmt, uint32_t arr, uint32_t clears, uint32_t binds) {
        DepthCandidate dc;
        dc.identity.backend = GraphicsBackend::DX12;
        dc.identity.nativeHandle = reinterpret_cast<void*>(0x1234);
        dc.identity.width = w;
        dc.identity.height = h;
        dc.identity.format = fmt;
        dc.identity.arraySize = arr;
        dc.clearCount = clears;
        dc.bindCount = binds;
        DepthValidator::Validate(dc, 1920u, 1080u);
        return dc;
    };

    const DepthCandidate native1080 = evalCandidate(1920, 1080, 20 /*D32_FLOAT_S8X24_UINT*/, 1, 1, 8);
    const DepthCandidate dlss50 = evalCandidate(960, 540, 20, 1, 1, 8);
    const DepthCandidate shadowSq = evalCandidate(768, 768, 40 /*D32_FLOAT*/, 1, 1, 2);
    const DepthCandidate onimusha428 = evalCandidate(428, 240, 20, 1, 1773, 8);

    std::cout << "  DepthValidator(v0.1.149 vs 1920x1080): 1920x1080=" << (native1080.valid ? "PASS" : "REJ")
              << " | 960x540=" << (dlss50.valid ? "PASS" : "REJ")
              << " | 768x768=" << (shadowSq.valid ? "PASS" : "REJ(") << (shadowSq.rejectionReason ? shadowSq.rejectionReason : "") << ")"
              << " | 428x240=" << (onimusha428.valid ? "ACCEPT_LOW_RES(known_M1_gap)" : "REJ") << "\n";

    // Render synthetic test fixture through real DX12OsrReconstructor on hardware GPU
    constexpr uint32_t W = 1280u;
    constexpr uint32_t H = 720u;
    constexpr float kNear = 0.1f;
    constexpr float kFar = 1000.0f;

    DX12OsrReconstructor osr;
    if (!osr.Initialize(dx.device.Get())) {
        std::cout << "  -> FAIL (DX12OsrReconstructor::Initialize failed - verify shaders compiled)\n";
        return false;
    }

    DX12GpuProfiler profiler;
    if (!profiler.Initialize(dx.device.Get(), dx.queue.Get())) {
        std::cout << "  -> FAIL (DX12GpuProfiler::Initialize failed)\n";
        osr.Shutdown();
        return false;
    }

    ComPtr<ID3D12Resource> srcColor, srcDepth, outLeft, outRight;
    if (!CreateTexture2D(dx.device.Get(), W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, srcColor) ||
        !CreateTexture2D(dx.device.Get(), W, H, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, srcDepth) ||
        !CreateTexture2D(dx.device.Get(), W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, outLeft) ||
        !CreateTexture2D(dx.device.Get(), W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, outRight)) {
        std::cout << "  -> FAIL (CreateTexture2D failed)\n";
        profiler.Shutdown();
        osr.Shutdown();
        return false;
    }

    const UINT rowPitch = AlignUp256(W * 4u);
    const uint64_t uploadBytes = static_cast<uint64_t>(rowPitch) * H;
    ComPtr<ID3D12Resource> upColor, upDepth, rbLeft, rbRight;
    if (!CreateBuffer(dx.device.Get(), uploadBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, upColor) ||
        !CreateBuffer(dx.device.Get(), uploadBytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, upDepth) ||
        !CreateBuffer(dx.device.Get(), uploadBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, rbLeft) ||
        !CreateBuffer(dx.device.Get(), uploadBytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, rbRight)) {
        std::cout << "  -> FAIL (CreateBuffer failed)\n";
        profiler.Shutdown();
        osr.Shutdown();
        return false;
    }

    // Build synthetic color + reversed-Z depth scene:
    //   Near red pillar (Z = 1.2m) at x in [600, 680), y in [200, 520) -> R=255, G=16, B=16
    //   Mid cyan pillar (Z = 4.5m) at x in [320, 400), y in [200, 520) -> R=16, G=230, B=240
    //   Background checkerboard (Z = 60.0m) -> dark/grey tiles
    {
        uint8_t* pColor = nullptr;
        uint8_t* pDepth = nullptr;
        upColor->Map(0, nullptr, reinterpret_cast<void**>(&pColor));
        upDepth->Map(0, nullptr, reinterpret_cast<void**>(&pDepth));

        const float encNear = OsrProjectionMath::EncodeDepthFromMeters(1.2f, true, kNear, kFar);
        const float encMid = OsrProjectionMath::EncodeDepthFromMeters(4.5f, true, kNear, kFar);
        const float encFar = OsrProjectionMath::EncodeDepthFromMeters(60.0f, true, kNear, kFar);

        for (uint32_t y = 0; y < H; ++y) {
            auto* cRow = reinterpret_cast<uint32_t*>(pColor + static_cast<size_t>(y) * rowPitch);
            auto* dRow = reinterpret_cast<float*>(pDepth + static_cast<size_t>(y) * rowPitch);
            for (uint32_t x = 0; x < W; ++x) {
                if (x >= 600 && x < 680 && y >= 200 && y < 520) {
                    cRow[x] = 0xFF1010FFu; // ABGR little-endian -> R=255, G=16, B=16
                    dRow[x] = encNear;
                } else if (x >= 320 && x < 400 && y >= 200 && y < 520) {
                    cRow[x] = 0xFFF0E610u; // ABGR -> R=16, G=230, B=240
                    dRow[x] = encMid;
                } else {
                    const bool chk = (((x / 40u) ^ (y / 40u)) & 1u) != 0u;
                    cRow[x] = chk ? 0xFFB0B0B0u : 0xFF383838u;
                    dRow[x] = encFar;
                }
            }
        }
        upColor->Unmap(0, nullptr);
        upDepth->Unmap(0, nullptr);
    }

    // Upload synthetic inputs once & transition to NON_PIXEL_SHADER_RESOURCE
    dx.ResetCmdList();
    auto copyUploadToTex = [&](ID3D12Resource* dst, ID3D12Resource* srcBuf, DXGI_FORMAT fmt) {
        D3D12_TEXTURE_COPY_LOCATION dLoc{};
        dLoc.pResource = dst;
        dLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION sLoc{};
        sLoc.pResource = srcBuf;
        sLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        sLoc.PlacedFootprint.Footprint.Format = fmt;
        sLoc.PlacedFootprint.Footprint.Width = W;
        sLoc.PlacedFootprint.Footprint.Height = H;
        sLoc.PlacedFootprint.Footprint.Depth = 1;
        sLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;
        dx.cmdList->CopyTextureRegion(&dLoc, 0, 0, 0, &sLoc, nullptr);
    };
    copyUploadToTex(srcColor.Get(), upColor.Get(), DXGI_FORMAT_R8G8B8A8_UNORM);
    copyUploadToTex(srcDepth.Get(), upDepth.Get(), DXGI_FORMAT_R32_FLOAT);
    BarrierTex(dx.cmdList.Get(), srcColor.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    BarrierTex(dx.cmdList.Get(), srcDepth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    if (!dx.FlushCmdList()) {
        profiler.Shutdown();
        osr.Shutdown();
        return false;
    }

    DX12OsrDispatchParams params{};
    params.halfIpdMeters = 0.032f;
    params.nearPlane = kNear;
    params.farPlane = kFar;
    params.isReversedZ = true;
    params.depthStrength = 1.0f;
    params.floatingHudEnabled = false;
    params.menuModeWeight = 0.0f;
    params.gameAspect = 16.0f / 9.0f;
    params.gameTanHalfFovX = 1.0f;
    params.gameTanHalfFovY = 9.0f / 16.0f;

    std::vector<double> gpuSamples;
    std::vector<double> cpuSamples;
    gpuSamples.reserve(osrIterations);
    cpuSamples.reserve(osrIterations);

    // Warmup + measured OSR passes
    const uint32_t totalRuns = osrIterations + 16u;
    for (uint32_t i = 0; i < totalRuns; ++i) {
        const uint32_t slot = i % DX12OsrReconstructor::MAX_FRAMES_IN_FLIGHT;
        dx.ResetCmdList();
        const auto t0 = std::chrono::high_resolution_clock::now();
        profiler.BeginPass(dx.cmdList.Get(), slot);
        const bool ok = osr.Dispatch(
            dx.cmdList.Get(), slot,
            srcColor.Get(), DXGI_FORMAT_R8G8B8A8_UNORM,
            srcDepth.Get(), DXGI_FORMAT_R32_FLOAT,
            outLeft.Get(), outRight.Get(),
            DXGI_FORMAT_R8G8B8A8_UNORM,
            W, H, params, &dx.fenceMgr);
        profiler.EndPass(dx.cmdList.Get(), slot);
        if (!ok || !dx.FlushCmdList()) {
            std::cout << "  -> FAIL (OSR Dispatch/Submit failed at iter " << i << ")\n";
            profiler.Shutdown();
            osr.Shutdown();
            return false;
        }
        const auto t1 = std::chrono::high_resolution_clock::now();
        const double cpuMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        const float gpuMs = profiler.ReadCompletedPassMs(slot);
        if (i >= 16u) {
            if (gpuMs > 0.0f) gpuSamples.push_back(static_cast<double>(gpuMs));
            cpuSamples.push_back(cpuMs);
        }
    }

    outGpuStats = ComputeStats(gpuSamples);
    outCpuStats = ComputeStats(cpuSamples);

    // Readback L/R eye outputs and measure actual pixel parallax of near vs mid pillars
    dx.ResetCmdList();
    BarrierTex(dx.cmdList.Get(), outLeft.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    BarrierTex(dx.cmdList.Get(), outRight.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    auto copyTexToReadback = [&](ID3D12Resource* rb, ID3D12Resource* srcTex) {
        D3D12_TEXTURE_COPY_LOCATION dLoc{};
        dLoc.pResource = rb;
        dLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dLoc.PlacedFootprint.Footprint.Width = W;
        dLoc.PlacedFootprint.Footprint.Height = H;
        dLoc.PlacedFootprint.Footprint.Depth = 1;
        dLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;
        D3D12_TEXTURE_COPY_LOCATION sLoc{};
        sLoc.pResource = srcTex;
        sLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dx.cmdList->CopyTextureRegion(&dLoc, 0, 0, 0, &sLoc, nullptr);
    };
    copyTexToReadback(rbLeft.Get(), outLeft.Get());
    copyTexToReadback(rbRight.Get(), outRight.Get());
    dx.FlushCmdList();

    auto measureRedCentroidX = [&](ID3D12Resource* rb, uint32_t& outCount) -> double {
        uint8_t* ptr = nullptr;
        rb->Map(0, nullptr, reinterpret_cast<void**>(&ptr));
        double sumX = 0.0;
        outCount = 0;
        for (uint32_t y = 260; y < 460; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(ptr + static_cast<size_t>(y) * rowPitch);
            for (uint32_t x = 0; x < W; ++x) {
                const uint32_t px = row[x];
                const uint32_t r = px & 0xFFu;
                const uint32_t g = (px >> 8) & 0xFFu;
                const uint32_t b = (px >> 16) & 0xFFu;
                if (r > 180 && g < 60 && b < 60) {
                    sumX += static_cast<double>(x);
                    ++outCount;
                }
            }
        }
        rb->Unmap(0, nullptr);
        return outCount > 0 ? (sumX / static_cast<double>(outCount)) : -1.0;
    };

    uint32_t leftCnt = 0, rightCnt = 0;
    const double leftX = measureRedCentroidX(rbLeft.Get(), leftCnt);
    const double rightX = measureRedCentroidX(rbRight.Get(), rightCnt);
    const double disparityPx = leftX - rightX; // Positive when left eye shifts right relative to right eye (foreground)

    std::cout << std::fixed << std::setprecision(3)
              << "  [Measured Baseline] DX12 OSR GPU Pass (1280x720, " << gpuSamples.size() << " runs): "
              << "mean=" << outGpuStats.meanMs << "ms min=" << outGpuStats.minMs
              << "ms p95=" << outGpuStats.p95Ms << "ms max=" << outGpuStats.maxMs << "ms\n"
              << "  [Measured Baseline] End-to-End Submit+Wait CPU+GPU: mean=" << outCpuStats.meanMs
              << "ms p95=" << outCpuStats.p95Ms << "ms\n"
              << "  Stereo Disparity @ 1.2m Pillar: L_x=" << leftX << "px (" << leftCnt
              << "px), R_x=" << rightX << "px (" << rightCnt << "px), Δx(L-R)=" << disparityPx << "px\n";

    const bool gpuValid = (outGpuStats.meanMs > 0.001 && dx.device->GetDeviceRemovedReason() == S_OK);
    const bool disparityValid = (leftCnt > 1000u && rightCnt > 1000u && std::fabs(disparityPx) >= 8.0 && leftX > rightX);
    const bool validatorValid = native1080.valid && dlss50.valid && !shadowSq.valid;

    profiler.Shutdown();
    osr.Shutdown();

    const bool pass = gpuValid && disparityValid && validatorValid;
    std::cout << "  -> " << (pass ? "PASS" : "FAIL") << "\n";
    return pass;
}

bool CheckScenario6_ResizeStormAndOpenXrPacing(
    DX12TestContext& dx,
    bool requireOpenXr,
    uint32_t xrFrames,
    BenchmarkStats& outXrCpuStats,
    std::string& outRuntimeName,
    std::string& outSystemName,
    bool& outIsNullDriver)
{
    std::cout << "\n[Scenario #6] DX12 Scratch Resize Storm + OpenXR Pacing Validation\n";

    // Part A: DX12OsrReconstructor resize storm without device removal
    DX12OsrReconstructor osr;
    if (!osr.Initialize(dx.device.Get())) {
        std::cout << "  -> FAIL (DX12OsrReconstructor init failed)\n";
        return false;
    }
    const uint32_t sizes[][2] = {
        {1280, 720}, {1920, 1080}, {1680, 1760}, {800, 600}, {1812, 2016}, {1280, 720}
    };
    bool resizeOk = true;
    for (int cycle = 0; cycle < 8; ++cycle) {
        const auto& sz = sizes[cycle % 6];
        if (!osr.EnsureScratchResources(sz[0], sz[1], &dx.fenceMgr)) {
            resizeOk = false;
            break;
        }
    }
    const HRESULT postResizeErr = dx.device->GetDeviceRemovedReason();
    osr.Shutdown();
    std::cout << "  DX12 Resize Storm (8 cycles, up to 1812x2016): " << (resizeOk && postResizeErr == S_OK ? "PASS" : "FAIL")
              << " (DeviceRemoved=0x" << std::hex << static_cast<uint32_t>(postResizeErr) << std::dec << ")\n";
    if (!resizeOk || postResizeErr != S_OK) return false;

    // Part B: Direct OpenXR instance extension probe
    uint32_t extCount = 0;
    bool hasDepth = false, hasFbRefresh = false, hasFbFoveation = false, hasEyeGaze = false, hasHandTrack = false;
    if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &extCount, nullptr)) && extCount > 0) {
        std::vector<XrExtensionProperties> exts(extCount, {XR_TYPE_EXTENSION_PROPERTIES});
        if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(nullptr, extCount, &extCount, exts.data()))) {
            for (const auto& ep : exts) {
                if (std::strcmp(ep.extensionName, "XR_KHR_composition_layer_depth") == 0) hasDepth = true;
                if (std::strcmp(ep.extensionName, "XR_FB_display_refresh_rate") == 0) hasFbRefresh = true;
                if (std::strcmp(ep.extensionName, "XR_FB_foveation") == 0) hasFbFoveation = true;
                if (std::strcmp(ep.extensionName, "XR_EXT_eye_gaze_interaction") == 0) hasEyeGaze = true;
                if (std::strcmp(ep.extensionName, "XR_EXT_hand_tracking") == 0) hasHandTrack = true;
            }
        }
    }
    std::cout << "  OpenXR Runtime Extensions: count=" << extCount
              << " depth=" << (hasDepth ? 1 : 0)
              << " fbRefresh=" << (hasFbRefresh ? 1 : 0)
              << " fbFoveation=" << (hasFbFoveation ? 1 : 0)
              << " eyeGaze=" << (hasEyeGaze ? 1 : 0)
              << " handTrack=" << (hasHandTrack ? 1 : 0) << "\n";

    // Part C: Live OpenXR DX12 session via Stereix OpenXRRuntimeManager (separates Null Driver vs Physical HMD)
    OpenXRHealthMonitor health;
    OpenXRRuntimeManager xrMgr(&health);
    if (!xrMgr.Initialize("StereixVRTestbed", GraphicsBackend::DX12)) {
        outRuntimeName = "NONE";
        outSystemName = "NO_RUNTIME";
        std::cout << "  OpenXR Session: SKIPPED (No active OpenXR runtime/HMD available)\n";
        std::cout << "  -> " << (requireOpenXr ? "FAIL" : "PASS (Null/HMD optional)") << "\n";
        return !requireOpenXr;
    }

    outRuntimeName = xrMgr.GetRuntimeName();
    outSystemName = xrMgr.GetSystemName();
    std::string lowerSys = outSystemName;
    for (char& ch : lowerSys) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    outIsNullDriver = (lowerSys.find("null") != std::string::npos);

    LUID reqLuid{};
    if (!xrMgr.CheckDX12GraphicsRequirements(&reqLuid)) {
        xrMgr.Shutdown();
        std::cout << "  -> FAIL (CheckDX12GraphicsRequirements failed)\n";
        return false;
    }

    // Create dedicated DX12 device on exact OpenXR-required LUID for live session
    DX12TestContext xrDx;
    if (!xrDx.Init(&reqLuid, false)) {
        xrMgr.Shutdown();
        std::cout << "  -> FAIL (Could not create DX12 device on OpenXR LUID)\n";
        return false;
    }
    if (!xrMgr.CreateSessionDX12(xrDx.device.Get(), xrDx.queue.Get())) {
        xrDx.Shutdown();
        xrMgr.Shutdown();
        std::cout << "  -> FAIL (CreateSessionDX12 failed)\n";
        return false;
    }

    const uint32_t eyeW = xrMgr.GetRecommendedEyeWidth() > 0 ? std::min(xrMgr.GetRecommendedEyeWidth(), 1280u) : 1024u;
    const uint32_t eyeH = xrMgr.GetRecommendedEyeHeight() > 0 ? std::min(xrMgr.GetRecommendedEyeHeight(), 1280u) : 1024u;
    OpenXRSwapchainManager scMgr(&health);
    if (!scMgr.Initialize(xrMgr.GetSession(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, eyeW, eyeH, GraphicsBackend::DX12)) {
        xrDx.Shutdown();
        xrMgr.Shutdown();
        std::cout << "  -> FAIL (OpenXRSwapchainManager::Initialize failed)\n";
        return false;
    }

    OpenXRFrameSubmitter submitter(&health);
    // Transition session through READY -> SYNCHRONIZED -> VISIBLE -> FOCUSED
    for (int poll = 0; poll < 50; ++poll) {
        xrMgr.PollEvents();
        const auto st = xrMgr.GetState();
        if (st == vrinject::openxr::RuntimeState::RUNNING ||
            st == vrinject::openxr::RuntimeState::FOCUSED ||
            st == vrinject::openxr::RuntimeState::SESSION_READY) {
            break;
        }
        Sleep(10);
    }

    std::vector<double> submitSamples;
    submitSamples.reserve(xrFrames);
    uint32_t acquiredCount = 0;
    for (uint32_t f = 0; f < xrFrames; ++f) {
        xrMgr.PollEvents();
        ID3D12Resource* lDest = nullptr;
        ID3D12Resource* rDest = nullptr;
        XrPosef lPose{}, rPose{};
        XrFovf lFov{}, rFov{};
        const auto t0 = std::chrono::high_resolution_clock::now();
        if (submitter.BeginAndAcquireDX12(xrMgr.GetSession(), xrMgr.GetReferenceSpace(), &scMgr,
                                          lDest, rDest, lPose, lFov, rPose, rFov)) {
            ++acquiredCount;
            submitter.ReleaseAndEndDX12(xrMgr.GetSession(), xrMgr.GetReferenceSpace(), &scMgr, eyeW, eyeH, eyeW, eyeH);
            const auto t1 = std::chrono::high_resolution_clock::now();
            submitSamples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
    }

    const uint32_t recEyeW = xrMgr.GetRecommendedEyeWidth();
    const uint32_t recEyeH = xrMgr.GetRecommendedEyeHeight();
    const float activeHz = xrMgr.GetActiveRefreshRateHz();

    outXrCpuStats = ComputeStats(submitSamples);
    submitter.BeginShutdown();
    scMgr.Shutdown();
    xrMgr.Shutdown();
    const HRESULT xrDevErr = xrDx.device->GetDeviceRemovedReason();
    xrDx.Shutdown();

    std::cout << "  OpenXR Target Mode: " << (outIsNullDriver ? "STEAMVR NULL DRIVER (Synthetic - NOT Physical Headset)" : "PHYSICAL HEADSET TRACKING")
              << "\n  Runtime='" << outRuntimeName << "' System='" << outSystemName
              << "' RecEye=" << recEyeW << "x" << recEyeH
              << " @ " << activeHz << " Hz\n"
              << std::fixed << std::setprecision(3)
              << "  OpenXR Acquire+EndFrame CPU (" << acquiredCount << "/" << xrFrames << " frames): "
              << "mean=" << outXrCpuStats.meanMs << "ms p95=" << outXrCpuStats.p95Ms
              << "ms (DeviceRemoved=0x" << std::hex << static_cast<uint32_t>(xrDevErr) << std::dec << ")\n";

    const bool ok = (xrDevErr == S_OK) && (acquiredCount > 0 || !requireOpenXr);
    std::cout << "  -> " << (ok ? "PASS" : "FAIL") << "\n";
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    const bool enableDebug = HasFlag(argc, argv, "--d3d12-debug");
    const bool requireOpenXr = HasFlag(argc, argv, "--require-openxr");
    const uint32_t osrIters = GetArgU32(argc, argv, "--osr-iters", 120u);
    const uint32_t xrFrames = GetArgU32(argc, argv, "--xr-frames", 45u);

    std::cout << "=================================================================\n"
              << " Stereix Engine M0 Foundational VR Testbed (v0.1.149 Frozen)\n"
              << "=================================================================\n";

    const bool s1 = CheckScenario1_StereoCalibration();
    const bool s2 = CheckScenario2_Hmd6DofReferenceSpace();
    const bool s3 = CheckScenario3_CameraTransformMatrixSuite();

    DX12TestContext dx;
    if (!dx.Init(nullptr, enableDebug)) {
        std::cout << "\n[FATAL] Failed to initialize DX12 hardware/WARP testbed device.\n";
        return 1;
    }

    BenchmarkStats osrGpu{}, osrCpu{}, xrCpu{};
    const bool s4 = CheckScenario4_DepthOsrGpuAndValidation(dx, osrIters, osrGpu, osrCpu);

    std::string rtName, sysName;
    bool isNullDrv = false;
    const bool s6 = CheckScenario6_ResizeStormAndOpenXrPacing(dx, requireOpenXr, xrFrames, xrCpu, rtName, sysName, isNullDrv);

    dx.Shutdown();

    std::cout << "\n=================================================================\n"
              << " Summary: S1=" << (s1 ? "PASS" : "FAIL")
              << " S2=" << (s2 ? "PASS" : "FAIL")
              << " S3=" << (s3 ? "PASS" : "FAIL")
              << " S4=" << (s4 ? "PASS" : "FAIL")
              << " S6=" << (s6 ? "PASS" : "FAIL") << "\n"
              << "=================================================================\n";

    return (s1 && s2 && s3 && s4 && s6) ? 0 : 1;
}
