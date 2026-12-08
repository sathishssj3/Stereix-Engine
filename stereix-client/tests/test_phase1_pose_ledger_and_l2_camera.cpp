#include <gtest/gtest.h>
#include "rendering/dx12/dx12_fpp_viewmodel.h"
#include "vr/vr_pose_rig.h"
#include "vr/vr_session_orchestrator.h"
#include <DirectXMath.h>
#include <array>
#include <cstring>
#include <limits>

namespace vrinject {
namespace {

TEST(VrPoseRigPhase1Test, PoseLedgerLookupWraparoundAgeAndReset) {
    VrPoseRig rig;
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState emptyHand{};

    // Publish 10 frames (> 8-slot kPoseLedgerSize ring) with unique eye X positions.
    uint64_t lastPoseId = 0;
    for (int i = 1; i <= 10; ++i) {
        StereixPose6DOF leftEye{0.0f, 0.0f, 0.0f, 1.0f, -0.03f - static_cast<float>(i) * 0.1f, 1.6f, 0.0f, 3u};
        StereixPose6DOF rightEye{0.0f, 0.0f, 0.0f, 1.0f, 0.03f + static_cast<float>(i) * 0.1f, 1.6f, 0.0f, 3u};
        ASSERT_TRUE(rig.PublishFrame(static_cast<int64_t>(i) * 1000000LL, leftEye, fov, rightEye, fov, emptyHand, emptyHand, true));
        const auto snap = rig.ReadLatest();
        EXPECT_GT(snap.framePoseId, lastPoseId);
        lastPoseId = snap.framePoseId;
    }
    EXPECT_EQ(lastPoseId, 10ULL);

    StereixPose6DOF outEyes[2]{};
    uint64_t outAge = 999ULL;

    // Age 0 (poseId 10)
    EXPECT_TRUE(rig.LookupLedgerPose(10ULL, 4ULL, outEyes, &outAge));
    EXPECT_EQ(outAge, 0ULL);
    EXPECT_NEAR(outEyes[0].px, -0.03f - 1.0f, 1e-5f);
    EXPECT_NEAR(outEyes[1].px,  0.03f + 1.0f, 1e-5f);

    // Age 3 (poseId 7)
    EXPECT_TRUE(rig.LookupLedgerPose(7ULL, 4ULL, outEyes, &outAge));
    EXPECT_EQ(outAge, 3ULL);
    EXPECT_NEAR(outEyes[0].px, -0.03f - 0.7f, 1e-5f);
    EXPECT_NEAR(outEyes[1].px,  0.03f + 0.7f, 1e-5f);

    // Age 4 boundary (poseId 6)
    EXPECT_TRUE(rig.LookupLedgerPose(6ULL, 4ULL, outEyes, &outAge));
    EXPECT_EQ(outAge, 4ULL);
    EXPECT_NEAR(outEyes[0].px, -0.03f - 0.6f, 1e-5f);
    EXPECT_NEAR(outEyes[1].px,  0.03f + 0.6f, 1e-5f);

    // Reject age 5 (> maxAgeFrames 4)
    EXPECT_FALSE(rig.LookupLedgerPose(5ULL, 4ULL, outEyes, &outAge));

    // Reject overwritten slot (poseId 2 evicted by 10 in 8-slot ring)
    EXPECT_FALSE(rig.LookupLedgerPose(2ULL, 100ULL, outEyes, &outAge));

    // Reject zero ID
    EXPECT_FALSE(rig.LookupLedgerPose(0ULL, 4ULL, outEyes, &outAge));

    // Clear ledger on reset
    rig.ResetCalibration();
    EXPECT_FALSE(rig.LookupLedgerPose(10ULL, 10ULL, outEyes, &outAge));
}

struct MockAdapterContext {
    uint64_t observedInputPoseId = 0;
    uint32_t hasAuthoritativeCamera = 1u;
    float fovDeg = 82.5f;
    float nearPlane = 0.08f;
    float farPlane = 2000.0f;
    float aspectHint = 1.75f;
    bool injectNan = false;
};

int MockProbeCapabilities(void*, StereixAdapterDescriptor* outDesc) {
    if (!outDesc) return 0;
    outDesc->supportedCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF;
    return 1;
}

int MockOnFrameUpdate(void* userCtx, const StereixAdapterFrameInput* in, StereixAdapterFrameOutput* out) {
    auto* ctx = static_cast<MockAdapterContext*>(userCtx);
    if (!ctx || !in || !out) return 0;
    ctx->observedInputPoseId = in->framePoseId;

    out->activeCapabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF;
    out->sceneHint = STEREIX_SCENE_HINT_GAMEPLAY;
    out->cameraWriteApplied = 1u;
    out->activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
    out->renderedPoseId = (ctx->hasAuthoritativeCamera != 0u) ? in->framePoseId : 0ULL;
    out->hasAuthoritativeCamera = ctx->hasAuthoritativeCamera;
    out->cameraReversedZ = 1u;
    out->cameraLeftHanded = 0u;
    out->cameraFovIsVertical = 1u;
    out->cameraFovDeg = ctx->fovDeg;
    out->cameraNearPlane = ctx->nearPlane;
    out->cameraFarPlane = ctx->farPlane;
    out->cameraAspectHint = ctx->aspectHint;

    const std::array<float, 16> view = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        1.25f, -1.65f, 3.5f, 1.0f
    };
    std::memcpy(out->viewMatrix, view.data(), sizeof(out->viewMatrix));
    if (ctx->injectNan) {
        out->viewMatrix[12] = std::numeric_limits<float>::quiet_NaN();
    }
    return 1;
}

TEST(VrSessionOrchestratorPhase1Test, PropagatesFramePoseIdAndValidatesAuthoritativeCamera) {
    VrSessionOrchestrator orch;
    StereixPose6DOF leftEye{0.0f, 0.0f, 0.0f, 1.0f, -0.032f, 1.6f, 0.0f, 3u};
    StereixPose6DOF rightEye{0.0f, 0.0f, 0.0f, 1.0f, 0.032f, 1.6f, 0.0f, 3u};
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState emptyHand{};
    ASSERT_TRUE(orch.GetPoseRig().PublishFrame(1000000LL, leftEye, fov, rightEye, fov, emptyHand, emptyHand, true));
    const uint64_t expectedPoseId = orch.GetPoseRig().ReadLatest().framePoseId;
    ASSERT_NE(expectedPoseId, 0ULL);

    MockAdapterContext mockCtx{};
    IStereixEngineAdapter adapter{};
    adapter.structSize = sizeof(IStereixEngineAdapter);
    adapter.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    adapter.userContext = &mockCtx;
    adapter.ProbeCapabilities = &MockProbeCapabilities;
    adapter.OnFrameUpdate = &MockOnFrameUpdate;
    adapter.RestoreOriginalState = [](void*) {};
    ASSERT_TRUE(orch.RegisterAdapter(&adapter));

    SceneClassifierInputs sceneIn{};
    sceneIn.draw3DCount = 64u;
    sceneIn.depthClearCount = 1u;
    sceneIn.hasValidCameraLock = true;
    sceneIn.hasValidProjectionMatrix = true;
    sceneIn.stereoSessionActive = true;
    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    // Case 1: valid authoritative camera and pose propagation
    orch.UpdateFrame(1ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.35f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_EQ(mockCtx.observedInputPoseId, expectedPoseId);
    EXPECT_EQ(orch.GetLatestRenderedPoseId(), expectedPoseId);

    VrSessionOrchestrator::AuthoritativeLayer2Camera cam{};
    ASSERT_TRUE(orch.GetAuthoritativeCamera(cam));
    EXPECT_TRUE(cam.valid);
    EXPECT_EQ(cam.renderedPoseId, expectedPoseId);
    EXPECT_TRUE(cam.reversedZ);
    EXPECT_FALSE(cam.leftHanded);
    EXPECT_TRUE(cam.fovIsVertical);
    EXPECT_FLOAT_EQ(cam.fovDeg, 82.5f);
    EXPECT_FLOAT_EQ(cam.nearPlane, 0.08f);
    EXPECT_FLOAT_EQ(cam.farPlane, 2000.0f);
    EXPECT_FLOAT_EQ(cam.aspectHint, 1.75f);
    EXPECT_FLOAT_EQ(cam.viewMatrix[12], 1.25f);
    EXPECT_FLOAT_EQ(cam.viewMatrix[13], -1.65f);
    EXPECT_FLOAT_EQ(cam.viewMatrix[14], 3.5f);

    // Case 2: reject non-finite matrix
    mockCtx.injectNan = true;
    orch.UpdateFrame(2ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.35f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_FALSE(orch.GetAuthoritativeCamera(cam));
    EXPECT_EQ(orch.GetLatestRenderedPoseId(), 0ULL);

    // Case 3: reject invalid FOV (<= 5.0 deg)
    mockCtx.injectNan = false;
    mockCtx.fovDeg = 5.0f;
    orch.UpdateFrame(3ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.35f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_FALSE(orch.GetAuthoritativeCamera(cam));

    // Case 4: clear cleanly when hasAuthoritativeCamera == 0
    mockCtx.fovDeg = 82.5f;
    mockCtx.hasAuthoritativeCamera = 0u;
    orch.UpdateFrame(4ULL, sceneIn, hudIn, "Auto", true, true, 16.0f / 9.0f, 2.35f, false,
                     sceneOut, cinemaOut, hudOut, tierOut);
    EXPECT_FALSE(orch.GetAuthoritativeCamera(cam));
    EXPECT_EQ(orch.GetLatestRenderedPoseId(), 0ULL);

    orch.UnregisterAdapter();
}

TEST(VrSessionOrchestratorPhase1Test, Records120FrameDiagnosticsAndMeasuredFps) {
    VrSessionOrchestrator orch;
    EXPECT_FLOAT_EQ(orch.GetMeasuredFps(), 0.0f);

    // 119 samples should not trigger window rollover yet
    for (int i = 0; i < 119; ++i) {
        orch.RecordFrameDiagnostics(
            13.8889f, 4.5f, 1.8f, 3.2f,
            2ULL, 1ULL, true, true, true, false,
            3ULL << 30, 6ULL << 30);
    }
    EXPECT_FLOAT_EQ(orch.GetMeasuredFps(), 0.0f);

    // 120th sample closes the window and updates measured FPS (~72.0)
    orch.RecordFrameDiagnostics(
        13.8889f, 4.5f, 1.8f, 3.2f,
        2ULL, 1ULL, true, true, true, false,
        3ULL << 30, 6ULL << 30);
    EXPECT_NEAR(orch.GetMeasuredFps(), 72.0f, 0.5f);
}

TEST(MenuHandsLaserAlignmentTest, IndexFingerTipsLieForwardOnAimAxisAndAlignInHeadSpace) {
    // Both left and right tips must sit strictly forward along -Z aim axis (x == 0, y > 0, z < -0.08m)
    EXPECT_FLOAT_EQ(DX12FppViewmodelRenderer::kLeftIndexTipLocal[0], 0.0f);
    EXPECT_GT(DX12FppViewmodelRenderer::kLeftIndexTipLocal[1], 0.0f);
    EXPECT_LT(DX12FppViewmodelRenderer::kLeftIndexTipLocal[2], -0.08f);
    EXPECT_FLOAT_EQ(DX12FppViewmodelRenderer::kRightIndexTipLocal[0], 0.0f);
    EXPECT_GT(DX12FppViewmodelRenderer::kRightIndexTipLocal[1], 0.0f);
    EXPECT_LT(DX12FppViewmodelRenderer::kRightIndexTipLocal[2], -0.08f);
    EXPECT_FLOAT_EQ(DX12FppViewmodelRenderer::kLeftIndexTipLocal[1], DX12FppViewmodelRenderer::kRightIndexTipLocal[1]);
    EXPECT_NEAR(DX12FppViewmodelRenderer::kLeftIndexTipLocal[2], DX12FppViewmodelRenderer::kRightIndexTipLocal[2], 0.01f);

    // Verify calibrated aimPose * calHeadInv places kRightIndexTipLocal at the exact head-space laser origin
    using namespace DirectX;
    const XMVECTOR headQ = XMQuaternionRotationRollPitchYaw(0.1f, -0.35f, 0.0f);
    const XMVECTOR headPos = XMVectorSet(0.05f, 1.50f, 0.12f, 1.0f);
    const XMMATRIX calHeadWorld = XMMatrixRotationQuaternion(headQ) * XMMatrixTranslationFromVector(headPos);
    const XMMATRIX calHeadInv = XMMatrixInverse(nullptr, calHeadWorld);

    const XMVECTOR handQ = XMQuaternionRotationRollPitchYaw(-0.2f, 0.4f, 0.05f);
    const XMVECTOR handPos = XMVectorSet(0.28f, 1.25f, -0.22f, 1.0f);
    const XMMATRIX handWorld = XMMatrixRotationQuaternion(handQ) * XMMatrixTranslationFromVector(handPos);
    const XMMATRIX handModel = handWorld * calHeadInv;

    const XMVECTOR tipLocal = XMVectorSet(
        DX12FppViewmodelRenderer::kRightIndexTipLocal[0],
        DX12FppViewmodelRenderer::kRightIndexTipLocal[1],
        DX12FppViewmodelRenderer::kRightIndexTipLocal[2],
        1.0f);
    const XMVECTOR tipFromModel = XMVector3TransformCoord(tipLocal, handModel);

    // Equivalent quaternion math used by dx12_graphics_backend::SubmitStereoFrame
    const XMVECTOR tipWorldOffset = XMVector3Rotate(tipLocal, handQ);
    const XMVECTOR relWorld = XMVectorAdd(handPos, tipWorldOffset) - headPos;
    const XMVECTOR tipFromBackend = XMVector3Rotate(relWorld, XMQuaternionInverse(headQ));

    XMFLOAT3 a{}, b{};
    XMStoreFloat3(&a, tipFromModel);
    XMStoreFloat3(&b, tipFromBackend);
    EXPECT_NEAR(a.x, b.x, 1e-4f);
    EXPECT_NEAR(a.y, b.y, 1e-4f);
    EXPECT_NEAR(a.z, b.z, 1e-4f);
}

} // namespace
} // namespace vrinject
