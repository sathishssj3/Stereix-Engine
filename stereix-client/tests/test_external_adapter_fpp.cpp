#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <gtest/gtest.h>

#include <cstring>

#include "src/vr/external_adapter_bridge.h"
#include "src/vr/vr_session_orchestrator.h"

namespace {

using namespace vrinject;

struct TestSharedBridgeView {
    HANDLE mapHandle = nullptr;
    StereixExternalBridgeSharedState_v1* shared = nullptr;

    ~TestSharedBridgeView() {
        if (shared) {
            UnmapViewOfFile(shared);
        }
        if (mapHandle) {
            CloseHandle(mapHandle);
        }
    }

    bool AttachPlugin() {
        mapHandle = CreateFileMappingW(
            INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            sizeof(StereixExternalBridgeSharedState_v1), STEREIX_EXTERNAL_BRIDGE_MAP_NAME);
        if (!mapHandle) return false;
        shared = reinterpret_cast<StereixExternalBridgeSharedState_v1*>(
            MapViewOfFile(mapHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(StereixExternalBridgeSharedState_v1)));
        if (!shared) return false;

        shared->magic = STEREIX_EXTERNAL_BRIDGE_MAGIC;
        shared->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        shared->structSize = sizeof(StereixExternalBridgeSharedState_v1);
        shared->descriptor.structSize = sizeof(StereixAdapterDescriptor);
        shared->descriptor.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        strncpy_s(shared->descriptor.adapterName, "MockREBridge", _TRUNCATE);
        strncpy_s(shared->descriptor.engineFamily, "REEngine", _TRUNCATE);
        shared->descriptor.supportedCapabilities =
            STEREIX_CAP_CAMERA_READ |
            STEREIX_CAP_CAMERA_WRITE_6DOF |
            STEREIX_CAP_FIRST_PERSON_ATTACH |
            STEREIX_CAP_SKELETON_JOINT_WRITE |
            STEREIX_CAP_SCENE_STATE_SIGNALS;
        InterlockedIncrement(&shared->pluginHeartbeat);
        return true;
    }
};

TEST(ExternalAdapterFppTest, AutoEnablesFppForLayer2SkeletalPluginAndSuppressesCustomBoxViewmodel) {
    TestSharedBridgeView plugin;
    ASSERT_TRUE(plugin.AttachPlugin());

    VrSessionOrchestrator orch;
    EXPECT_FALSE(orch.IsFppViewmodelEnabled());
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());

    // Simulate DataSpaceCameraAdapter registration so FPP preset API is active
    orch.UpdateLockedCameraMemory(nullptr, nullptr, false, true, false);

    StereixPose6DOF leftEye{0.0f, 0.0f, 0.0f, 1.0f, -0.032f, 1.6f, 0.0f, 3u};
    StereixPose6DOF rightEye{0.0f, 0.0f, 0.0f, 1.0f, 0.032f, 1.6f, 0.0f, 3u};
    StereixFovTangents fov{-1.0f, 1.0f, -1.0f, 1.0f};
    VrHandPoseState emptyHand{};
    ASSERT_TRUE(orch.GetPoseRig().PublishFrame(1000000, leftEye, fov, rightEye, fov, emptyHand, emptyHand, true));

    SceneClassifierInputs sceneIn{};
    sceneIn.hasValidCameraLock = false; // RE Engine closed binary: no CBV lock
    sceneIn.draw3DCount = 64u;
    HudLayerSettings hudIn{};
    SceneClassifierOutput sceneOut{};
    CinemaAnchorPose cinemaOut{};
    HudLayerOutput hudOut{};
    StereixStereoTier tierOut = STEREIX_STEREO_TIER_5_MONO_THEATER;

    // Frame 0 probes external plugin & automatically activates EyeLevelFirstPerson
    orch.UpdateFrame(
        0ULL, sceneIn, hudIn, "Auto", false, true, 16.0f / 9.0f, 2.5f, false,
        sceneOut, cinemaOut, hudOut, tierOut);
    ASSERT_TRUE(orch.IsExternalPluginConnected());
    EXPECT_EQ(orch.GetFirstPersonPreset(), FirstPersonPreset::EyeLevelFirstPerson);
    EXPECT_EQ(plugin.shared->frameInput.requestFirstPerson,
              static_cast<uint32_t>(FirstPersonPreset::EyeLevelFirstPerson));

    // Plugin writes 6DOF FPP output
    plugin.shared->frameOutput.structSize = sizeof(StereixAdapterFrameOutput);
    plugin.shared->frameOutput.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    plugin.shared->frameOutput.cameraWriteApplied = 1u;
    plugin.shared->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
    plugin.shared->frameOutput.sceneHint = STEREIX_SCENE_HINT_GAMEPLAY;
    plugin.shared->frameOutput.activeCapabilities = plugin.shared->descriptor.supportedCapabilities;
    InterlockedIncrement(&plugin.shared->pluginHeartbeat);

    orch.UpdateFrame(
        1ULL, sceneIn, hudIn, "Auto", false, true, 16.0f / 9.0f, 2.5f, false,
        sceneOut, cinemaOut, hudOut, tierOut);
    const auto snap = orch.GetTelemetrySnapshot();
    EXPECT_TRUE(snap.inGame6DofActive);
    EXPECT_EQ(snap.activeCameraMode, STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP);

    // Even if custom box viewmodel toggle is pressed, native Layer 2 6DOF suppresses placeholder boxes
    orch.ToggleFppViewmodel();
    EXPECT_FALSE(orch.ShouldRenderCustomFppViewmodel());
}

} // namespace
