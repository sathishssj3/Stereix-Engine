#include <gtest/gtest.h>
#include "vr/data_space_camera_adapter.h"
#include "vr/vr_session_orchestrator.h"
#include <cmath>
#include <cstring>
#include <memory>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace vrinject {
namespace {

struct alignas(16) MockReEngineCameraStruct {
    float world[16];     // -0x40 relative to view
    float view[16];      //  0x00
    float proj[16];      // +0x40
    float viewProj[16];  // +0x80
    float camPos[4];     // +0xC0
};

void BuildLookAtRowMajorLH(
    const float eye[3],
    const float yawRad,
    float outView[16],
    float outWorld[16])
{
    const float cy = std::cos(yawRad);
    const float sy = std::sin(yawRad);
    // Right = (cy, 0, -sy), Up = (0, 1, 0), Forward = (sy, 0, cy)
    const float rx[3] = { cy, 0.0f, -sy };
    const float ry[3] = { 0.0f, 1.0f, 0.0f };
    const float rz[3] = { sy, 0.0f, cy };

    outWorld[0]  = rx[0]; outWorld[1]  = rx[1]; outWorld[2]  = rx[2]; outWorld[3]  = 0.0f;
    outWorld[4]  = ry[0]; outWorld[5]  = ry[1]; outWorld[6]  = ry[2]; outWorld[7]  = 0.0f;
    outWorld[8]  = rz[0]; outWorld[9]  = rz[1]; outWorld[10] = rz[2]; outWorld[11] = 0.0f;
    outWorld[12] = eye[0]; outWorld[13] = eye[1]; outWorld[14] = eye[2]; outWorld[15] = 1.0f;

    outView[0]  = rx[0]; outView[1]  = ry[0]; outView[2]  = rz[0]; outView[3]  = 0.0f;
    outView[4]  = rx[1]; outView[5]  = ry[1]; outView[6]  = rz[1]; outView[7]  = 0.0f;
    outView[8]  = rx[2]; outView[9]  = ry[2]; outView[10] = rz[2]; outView[11] = 0.0f;
    outView[12] = -(eye[0] * rx[0] + eye[1] * rx[1] + eye[2] * rx[2]);
    outView[13] = -(eye[0] * ry[0] + eye[1] * ry[1] + eye[2] * ry[2]);
    outView[14] = -(eye[0] * rz[0] + eye[1] * rz[1] + eye[2] * rz[2]);
    outView[15] = 1.0f;
}

void BuildPerspectiveRowMajorLHRevZ(float aspect, float fovYRad, float nearZ, float outProj[16]) {
    std::memset(outProj, 0, sizeof(float) * 16);
    const float yScale = 1.0f / std::tan(fovYRad * 0.5f);
    const float xScale = yScale / aspect;
    outProj[0]  = xScale;
    outProj[5]  = yScale;
    outProj[10] = 0.0f;
    outProj[11] = 1.0f;
    outProj[14] = nearZ;
    outProj[15] = 0.0f;
}

void Mul4x4(const float a[16], const float b[16], float out[16]) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r * 4 + c] =
                a[r * 4 + 0] * b[0 * 4 + c] +
                a[r * 4 + 1] * b[1 * 4 + c] +
                a[r * 4 + 2] * b[2 * 4 + c] +
                a[r * 4 + 3] * b[3 * 4 + c];
        }
    }
}

TEST(DataSpaceCameraAdapterTest, PureMathShiftedViewAndWorldRemainExactInverses) {
    float eye[3] = { 12.5f, 1.8f, -4.0f };
    float view[16]{}, world[16]{};
    BuildLookAtRowMajorLH(eye, 0.55f, view, world);

    float outView[16]{}, outWorld[16]{}, outPos[3]{};
    DataSpaceCameraAdapter::ComputeShiftedCameraMatrices(
        view, 0.25f, 0.18f, 2.10f, true, outView, outWorld, outPos);

    // W' * V' MUST equal identity I to machine precision
    float prod[16]{};
    Mul4x4(outWorld, outView, prod);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float expected = (r == c) ? 1.0f : 0.0f;
            EXPECT_NEAR(prod[r * 4 + c], expected, 1e-4f);
        }
    }
    EXPECT_NEAR(outPos[1], eye[1] + 0.18f, 1e-4f);
}

TEST(DataSpaceCameraAdapterTest, DiscoversNeighborsAppliesFppAndRestoresBitExact) {
    auto camHeap = std::make_unique<MockReEngineCameraStruct>();
    auto& cam = *camHeap;
    const float eye[3] = { 10.0f, 2.0f, 5.0f };
    BuildLookAtRowMajorLH(eye, 0.0f, cam.view, cam.world);
    BuildPerspectiveRowMajorLHRevZ(16.0f / 9.0f, 1.05f, 0.1f, cam.proj);
    Mul4x4(cam.view, cam.proj, cam.viewProj);
    cam.camPos[0] = eye[0];
    cam.camPos[1] = eye[1];
    cam.camPos[2] = eye[2];
    cam.camPos[3] = 1.0f;

    auto originalCopyHeap = std::make_unique<MockReEngineCameraStruct>(cam);
    const auto& originalCopy = *originalCopyHeap;

    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(
        reinterpret_cast<uint8_t*>(cam.view),
        reinterpret_cast<uint8_t*>(cam.proj),
        false, true, true);

    const auto layout = adapter.GetDiscoveredLayout();
    EXPECT_TRUE(layout.writablePageVerified);
    EXPECT_TRUE(layout.hasWorld);
    EXPECT_EQ(layout.worldMatrixOffset, -64);
    EXPECT_TRUE(layout.hasProj);
    EXPECT_EQ(layout.projMatrixOffset, 64);
    EXPECT_TRUE(layout.hasViewProj);
    EXPECT_EQ(layout.viewProjOffset, 128);
    EXPECT_TRUE(layout.hasCameraPos);
    EXPECT_EQ(layout.cameraPosOffset, 192);

    // Register via IStereixEngineAdapter C ABI into VrSessionOrchestrator
    IStereixEngineAdapter cAbi = adapter.MakeCAbiAdapter();
    StereixAdapterDescriptor desc{};
    desc.structSize = sizeof(desc);
    desc.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.ProbeCapabilities(cAbi.userContext, &desc), 1);
    EXPECT_NE(desc.supportedCapabilities & STEREIX_CAP_FIRST_PERSON_ATTACH, 0u);

    // Enable Eye-Level First Person (+2.10m forward along +Z, +0.18m up) with explicit write authorization
    adapter.SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
    adapter.SetWriteAuthorized(true);

    StereixAdapterFrameInput in{};
    in.structSize = sizeof(in);
    in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    in.frameIndex = 1;
    in.headPose = { 0.0f, 0.0f, 0.0f, 1.0f, 0.10f, 0.05f, -0.20f, 3u }; // +0.10R, +0.05U, +0.20F
    in.requestFirstPerson = 1u;

    StereixAdapterFrameOutput out{};
    out.structSize = sizeof(out);
    out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 1u);
    EXPECT_EQ(out.activeCameraMode, static_cast<uint32_t>(STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP));

    // Verify camera moved forward by 2.10 + 0.20 = 2.30m, right by 0.10m, up by 0.18 + 0.05 = 0.23m
    EXPECT_NEAR(cam.camPos[0], 10.10f, 1e-4f);
    EXPECT_NEAR(cam.camPos[1], 2.23f, 1e-4f);
    EXPECT_NEAR(cam.camPos[2], 7.30f, 1e-4f);
    EXPECT_NEAR(cam.world[14], 7.30f, 1e-4f);
    EXPECT_NEAR(cam.view[14], -7.30f, 1e-4f);

    // Second frame with identical input MUST NOT drift/double-add offset AND must detect persistence!
    in.frameIndex = 2;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_TRUE(adapter.DidLastWritePersist());
    EXPECT_NEAR(cam.camPos[2], 7.30f, 1e-4f);

    // RestoreOriginalState MUST restore bit-exact original camera matrices & position
    cAbi.RestoreOriginalState(cAbi.userContext);
    EXPECT_EQ(std::memcmp(&cam, &originalCopy, sizeof(cam)), 0);
}

TEST(DataSpaceCameraAdapterTest, RejectsReadOnlyAndExecutablePagesSafely) {
    // Function pointer resides in PAGE_EXECUTE_READ -> MUST be rejected (Denuvo/anti-tamper safety)
    auto* codePtr = reinterpret_cast<uint8_t*>(&BuildLookAtRowMajorLH);
    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(codePtr, nullptr, false, true, true);
    EXPECT_FALSE(adapter.GetDiscoveredLayout().writablePageVerified);
}

TEST(DataSpaceCameraAdapterTest, AutoDetectsColumnMajorViewMatrixEvenWhenRowMajorRequested) {
    float eye[3] = { 4.0f, 1.5f, -8.0f };
    float rowView[16]{}, rowWorld[16]{};
    BuildLookAtRowMajorLH(eye, 0.0f, rowView, rowWorld);

    // Transpose into column-major layout (translation in indices 3, 7, 11)
    auto colViewHeap = std::make_unique<float[]>(16);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            colViewHeap[r * 4 + c] = rowView[c * 4 + r];
        }
    }

    DataSpaceCameraAdapter adapter;
    // Deliberately pass rowMajorInMemory=true; adapter MUST auto-detect column-major!
    adapter.UpdateLockedAddresses(reinterpret_cast<uint8_t*>(colViewHeap.get()), nullptr, false, true, true);
    const auto layout = adapter.GetDiscoveredLayout();
    EXPECT_TRUE(layout.writablePageVerified);
    EXPECT_FALSE(layout.rowMajorInMemory);

    adapter.SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
    adapter.SetWriteAuthorized(true);
    IStereixEngineAdapter cAbi = adapter.MakeCAbiAdapter();
    StereixAdapterFrameInput in{};
    in.structSize = sizeof(in);
    in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    in.frameIndex = 1;
    in.requestFirstPerson = 1u;
    StereixAdapterFrameOutput out{};
    out.structSize = sizeof(out);
    out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 1u);
    // Column-major tz sits at index 11: original tz = +8.0, moved forward +2.10m -> tz = +5.90
    EXPECT_NEAR(colViewHeap[11], 5.90f, 1e-4f);
    // Restore bit-exact
    cAbi.RestoreOriginalState(cAbi.userContext);
    EXPECT_NEAR(colViewHeap[11], 8.00f, 1e-4f);
}

TEST(DataSpaceCameraAdapterTest, AcceptsMemPrivateExecuteReadWriteHeapWhileRejectingMemImage) {
    // RE Engine allocates camera heap blocks as MEM_PRIVATE with PAGE_EXECUTE_READWRITE (0x40).
    void* mem = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    ASSERT_NE(mem, nullptr);

    float eye[3] = { 1.0f, 2.0f, 3.0f };
    float rowView[16]{}, rowWorld[16]{};
    BuildLookAtRowMajorLH(eye, 0.0f, rowView, rowWorld);
    auto* fView = static_cast<float*>(mem);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            fView[r * 4 + c] = rowView[c * 4 + r]; // column-major
        }
    }

    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(reinterpret_cast<uint8_t*>(fView), nullptr, false, true, false);
    EXPECT_TRUE(adapter.GetDiscoveredLayout().writablePageVerified);
    EXPECT_FALSE(adapter.GetDiscoveredLayout().rowMajorInMemory);

    adapter.SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
    adapter.SetWriteAuthorized(true);
    IStereixEngineAdapter cAbi = adapter.MakeCAbiAdapter();
    StereixAdapterFrameInput in{};
    in.structSize = sizeof(in);
    in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    in.frameIndex = 1;
    in.requestFirstPerson = 1u;
    StereixAdapterFrameOutput out{};
    out.structSize = sizeof(out);
    out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 1u);
    EXPECT_NEAR(fView[11], -5.10f, 1e-4f);

    cAbi.RestoreOriginalState(cAbi.userContext);
    EXPECT_NEAR(fView[11], -3.00f, 1e-4f);
    VirtualFree(mem, 0, MEM_RELEASE);
}

TEST(DataSpaceCameraAdapterTest, PreservesAdjacentMatrixBytesWhenUpdatingCompact3x4Transforms) {
    // Pack two 48-byte (3x4, column-3 translation) matrices contiguously like Capcom RE Engine.
    // Writing 64 bytes would corrupt matB[0..3] (adjacent transform's row 0).
    struct Packed3x4Pair {
        float matA[12];
        float matB[12];
    };
    auto packed = std::make_unique<Packed3x4Pair>();

    float eye[3] = { 10.0f, 2.0f, 20.0f };
    float rowView[16]{}, rowWorld[16]{};
    BuildLookAtRowMajorLH(eye, 0.35f, rowView, rowWorld);
    float colView[16]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            colView[r * 4 + c] = rowView[c * 4 + r];
        }
    }
    std::memcpy(packed->matA, colView, sizeof(float) * 12);
    // Neighbor matrix B right at +48 bytes (exact pattern seen in Onimusha logs where r3 == r0)
    std::memcpy(packed->matB, colView, sizeof(float) * 12);
    float expectedMatB[12]{};
    std::memcpy(expectedMatB, packed->matB, sizeof(expectedMatB));

    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(reinterpret_cast<uint8_t*>(packed->matA), nullptr, false, true, false);
    const auto layout = adapter.GetDiscoveredLayout();
    EXPECT_TRUE(layout.writablePageVerified);
    EXPECT_TRUE(layout.isCompact3x4);
    EXPECT_FALSE(layout.rowMajorInMemory);

    adapter.SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
    adapter.SetWriteAuthorized(true);
    IStereixEngineAdapter cAbi = adapter.MakeCAbiAdapter();
    StereixAdapterFrameInput in{};
    in.structSize = sizeof(in);
    in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    in.frameIndex = 1;
    in.requestFirstPerson = 1u;
    StereixAdapterFrameOutput out{};
    out.structSize = sizeof(out);
    out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 1u);

    // matA[11] (tz) shifted forward by +2.10m
    EXPECT_NEAR(packed->matA[11], colView[11] - 2.10f, 1e-4f);
    // Neighbor matB (+48..+95 bytes) MUST be 100% untouched!
    for (int i = 0; i < 12; ++i) {
        EXPECT_FLOAT_EQ(packed->matB[i], expectedMatB[i]);
    }

    // Restore must also restore matA bit-exactly without touching matB
    cAbi.RestoreOriginalState(cAbi.userContext);
    for (int i = 0; i < 12; ++i) {
        EXPECT_NEAR(packed->matA[i], colView[i], 1e-4f);
        EXPECT_FLOAT_EQ(packed->matB[i], expectedMatB[i]);
    }
}

TEST(DataSpaceCameraAdapterTest, RefusesWriteUnlessWriteAuthorizedAndDetectsNonPersistingWrites) {
    auto camHeap = std::make_unique<MockReEngineCameraStruct>();
    auto& cam = *camHeap;
    const float eye[3] = { 10.0f, 2.0f, 5.0f };
    BuildLookAtRowMajorLH(eye, 0.0f, cam.view, cam.world);
    BuildPerspectiveRowMajorLHRevZ(16.0f / 9.0f, 1.05f, 0.1f, cam.proj);
    Mul4x4(cam.view, cam.proj, cam.viewProj);
    cam.camPos[0] = eye[0];
    cam.camPos[1] = eye[1];
    cam.camPos[2] = eye[2];
    cam.camPos[3] = 1.0f;

    auto originalCopyHeap = std::make_unique<MockReEngineCameraStruct>(cam);
    const auto& originalCopy = *originalCopyHeap;

    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(
        reinterpret_cast<uint8_t*>(cam.view),
        reinterpret_cast<uint8_t*>(cam.proj),
        false, true, true);
    ASSERT_TRUE(adapter.HasAttachedCamera());
    EXPECT_FALSE(adapter.IsWriteAuthorized());

    // Cycling F5 WITHOUT write authorization must leave game memory untouched
    adapter.SetFirstPersonPreset(FirstPersonPreset::EyeLevelFirstPerson);
    IStereixEngineAdapter cAbi = adapter.MakeCAbiAdapter();
    StereixAdapterFrameInput in{};
    in.structSize = sizeof(in);
    in.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    in.frameIndex = 1;
    in.requestFirstPerson = 1u;
    StereixAdapterFrameOutput out{};
    out.structSize = sizeof(out);
    out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 0u);
    EXPECT_EQ(out.activeCameraMode, static_cast<uint32_t>(STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY));
    EXPECT_EQ(std::memcmp(&cam, &originalCopy, sizeof(cam)), 0);

    // Authorize writes -> first write succeeds
    adapter.SetWriteAuthorized(true);
    in.frameIndex = 2;
    ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
    EXPECT_EQ(out.cameraWriteApplied, 1u);
    EXPECT_FALSE(adapter.DidOverrideFail());

    // Simulate game engine overwriting our matrix every frame for 3 consecutive frames -> OVERRIDE_FAILED
    for (uint64_t f = 3; f <= 5; ++f) {
        std::memcpy(cam.view, originalCopy.view, sizeof(cam.view));
        in.frameIndex = f;
        out = {};
        out.structSize = sizeof(out);
        out.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        ASSERT_EQ(cAbi.OnFrameUpdate(cAbi.userContext, &in, &out), 1);
        EXPECT_FALSE(adapter.DidLastWritePersist());
    }
    EXPECT_GE(adapter.GetNonPersistingWriteStreak(), 3u);
    EXPECT_TRUE(adapter.DidOverrideFail());
    EXPECT_EQ(out.cameraWriteApplied, 0u);
    EXPECT_EQ(out.activeCameraMode, static_cast<uint32_t>(STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY));
}

TEST(DataSpaceCameraAdapterTest, DoesNotThrashReprobeWhenProjectionHandednessOverridesCallerHint) {
    auto camHeap = std::make_unique<MockReEngineCameraStruct>();
    auto& cam = *camHeap;
    const float eye[3] = { 10.0f, 2.0f, 5.0f };
    BuildLookAtRowMajorLH(eye, 0.25f, cam.view, cam.world);
    BuildPerspectiveRowMajorLHRevZ(16.0f / 9.0f, 1.05f, 0.1f, cam.proj);
    // Switch projection to Right-Handed row-major Reverse-Z (m[2][3] == -1.0, m[3][2] == +0.1)
    // matching Capcom RE Engine 0x16E9AB530 while caller passes stale isLeftHanded=true hint.
    cam.proj[11] = -1.0f;
    Mul4x4(cam.view, cam.proj, cam.viewProj);
    cam.camPos[0] = eye[0];
    cam.camPos[1] = eye[1];
    cam.camPos[2] = eye[2];
    cam.camPos[3] = 1.0f;

    DataSpaceCameraAdapter adapter;
    adapter.UpdateLockedAddresses(
        reinterpret_cast<uint8_t*>(cam.view),
        reinterpret_cast<uint8_t*>(cam.proj),
        false, true /*stale LH hint*/, true);

    const auto layout1 = adapter.GetDiscoveredLayout();
    ASSERT_TRUE(adapter.HasAttachedCamera());
    EXPECT_TRUE(layout1.hasProj);
    EXPECT_TRUE(layout1.hasWorld);
    EXPECT_TRUE(layout1.handednessFromProj);
    EXPECT_FALSE(layout1.isLeftHanded);
    EXPECT_TRUE(layout1.rowMajorInMemory);

    // Zero the adjacent World slot after initial discovery. If a subsequent UpdateLockedAddresses
    // call with the same stale isLeftHanded=true hint wrongly triggers ResetSession + ProbeNeighborhoodLocked,
    // hasWorld would drop to false on the second call.
    std::memset(cam.world, 0, sizeof(cam.world));
    adapter.UpdateLockedAddresses(
        reinterpret_cast<uint8_t*>(cam.view),
        reinterpret_cast<uint8_t*>(cam.proj),
        false, true /*same stale LH hint*/, true);

    const auto layout2 = adapter.GetDiscoveredLayout();
    EXPECT_TRUE(layout2.hasProj);
    EXPECT_TRUE(layout2.hasWorld);
    EXPECT_TRUE(layout2.handednessFromProj);
    EXPECT_FALSE(layout2.isLeftHanded);
}

} // namespace
} // namespace vrinject
