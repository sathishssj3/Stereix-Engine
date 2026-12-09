#include "gtest/gtest.h"
#include "stereix/hand_interaction_abi.h"
#include "openxr/openxr_hand_tracker.h"
#include "vr/hand_gesture_recognizer.h"
#include "rendering/hand_rig_renderer.h"
#include "vr/hand_object_interaction_controller.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace {

using namespace vrinject;

StereixPose6DOF MakePose(float px, float py, float pz, bool valid = true) {
    return { 0.0f, 0.0f, 0.0f, 1.0f, px, py, pz, valid ? 3u : 0u };
}

void PopulateExtendedJoint(
    XrHandJointLocationEXT* joints,
    uint32_t j0, uint32_t j1, uint32_t j2, uint32_t j3,
    float xOff, float yOff)
{
    const XrSpaceLocationFlags okFlags =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
        XR_SPACE_LOCATION_POSITION_VALID_BIT |
        XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
        XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    const float zs[4] = { -0.04f, -0.07f, -0.09f, -0.11f };
    const uint32_t idxs[4] = { j0, j1, j2, j3 };
    for (int k = 0; k < 4; ++k) {
        joints[idxs[k]].locationFlags = okFlags;
        joints[idxs[k]].radius = 0.01f;
        joints[idxs[k]].pose = { {0, 0, 0, 1}, {xOff, yOff, zs[k]} };
    }
}

void PopulateCurledJoint(
    XrHandJointLocationEXT* joints,
    uint32_t j0, uint32_t j1, uint32_t j2, uint32_t j3,
    float xOff)
{
    const XrSpaceLocationFlags okFlags =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
        XR_SPACE_LOCATION_POSITION_VALID_BIT |
        XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
        XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    joints[j0] = { okFlags, { {0,0,0,1}, {xOff, 0.00f, -0.04f} }, 0.01f };
    joints[j1] = { okFlags, { {0,0,0,1}, {xOff, -0.02f, -0.06f} }, 0.01f };
    joints[j2] = { okFlags, { {0,0,0,1}, {xOff, -0.03f, -0.04f} }, 0.01f };
    joints[j3] = { okFlags, { {0,0,0,1}, {xOff, -0.02f, -0.025f} }, 0.01f };
}

void MakeOpenHand26Joints(XrHandJointLocationEXT joints[STEREIX_HAND_JOINT_COUNT]) {
    std::memset(joints, 0, sizeof(XrHandJointLocationEXT) * STEREIX_HAND_JOINT_COUNT);
    const XrSpaceLocationFlags okFlags =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
        XR_SPACE_LOCATION_POSITION_VALID_BIT |
        XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
        XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    for (uint32_t i = 0u; i < STEREIX_HAND_JOINT_COUNT; ++i) {
        joints[i].locationFlags = okFlags;
        joints[i].radius = 0.01f;
        joints[i].pose = { {0,0,0,1}, {0,0,0} };
    }
    joints[XR_HAND_JOINT_PALM_EXT].pose = { {0,0,0,1}, {0.0f, 0.0f, 0.0f} };
    joints[XR_HAND_JOINT_WRIST_EXT].pose = { {0,0,0,1}, {0.0f, 0.0f, 0.06f} };
    PopulateExtendedJoint(joints, 2, 3, 4, 5, -0.05f, 0.0f);
    PopulateExtendedJoint(joints, 7, 8, 9, 10, -0.02f, 0.0f);
    PopulateExtendedJoint(joints, 12, 13, 14, 15, 0.00f, 0.0f);
    PopulateExtendedJoint(joints, 17, 18, 19, 20, 0.02f, 0.0f);
    PopulateExtendedJoint(joints, 22, 23, 24, 25, 0.04f, 0.0f);
    joints[6].pose.position = { -0.02f, 0.0f, -0.02f };
    joints[11].pose.position = { 0.00f, 0.0f, -0.02f };
    joints[16].pose.position = { 0.02f, 0.0f, -0.02f };
    joints[21].pose.position = { 0.04f, 0.0f, -0.02f };
}

struct MockAdapterState {
    uint32_t caps = STEREIX_INTERACT_CAP_NONE;
    uint64_t hoverTargetId = 0u;
    std::string targetName = "Crate_01";
    StereixHandInteractResult grabResponse = STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED;
    StereixHandInteractResult moveResponse = STEREIX_INTERACT_RESULT_CONFIRMED_MOVED;
    StereixHandInteractResult useResponse = STEREIX_INTERACT_RESULT_CONFIRMED_USED;
    bool sceneAllows = true;
    int grabCalls = 0;
    int moveCalls = 0;
    int releaseCalls = 0;
    int useCalls = 0;
    float movedPos[3] = {};

    static int Probe(void* ctx, StereixHandInteractionDescriptor* outDesc) {
        auto* self = static_cast<MockAdapterState*>(ctx);
        if (!self || !outDesc) return 0;
        std::memset(outDesc, 0, sizeof(*outDesc));
        outDesc->structSize = sizeof(StereixHandInteractionDescriptor);
        outDesc->abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        strncpy_s(outDesc->adapterName, "MockVerifiedAdapter", _TRUNCATE);
        strncpy_s(outDesc->engineFamily, "TestEngine", _TRUNCATE);
        outDesc->supportedCapabilities = self->caps;
        return 1;
    }

    static int Exec(
        void* ctx,
        const StereixHandInteractionCommand* cmd,
        StereixHandInteractionResponse* outResp)
    {
        auto* self = static_cast<MockAdapterState*>(ctx);
        if (!self || !cmd || !outResp) return 0;
        std::memset(outResp, 0, sizeof(*outResp));
        outResp->structSize = sizeof(StereixHandInteractionResponse);
        outResp->abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        outResp->supportedActionsMask = self->caps;
        outResp->sceneAllowsInteraction = self->sceneAllows ? 1u : 0u;

        switch (cmd->commandType) {
            case STEREIX_HAND_CMD_QUERY_TARGET:
                if (self->hoverTargetId != 0u) {
                    outResp->resultCode = STEREIX_INTERACT_RESULT_CONFIRMED_HOVER;
                    outResp->confirmedObjectId = self->hoverTargetId;
                    strncpy_s(outResp->targetName, self->targetName.c_str(), _TRUNCATE);
                    strncpy_s(outResp->reason, "mock_hover", _TRUNCATE);
                } else {
                    outResp->resultCode = STEREIX_INTERACT_RESULT_NO_VALID_TARGET;
                }
                return 1;
            case STEREIX_HAND_CMD_REQUEST_GRAB:
                ++self->grabCalls;
                outResp->resultCode = self->grabResponse;
                if (self->grabResponse == STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED) {
                    outResp->confirmedObjectId = cmd->targetObjectId != 0u ? cmd->targetObjectId : self->hoverTargetId;
                    strncpy_s(outResp->targetName, self->targetName.c_str(), _TRUNCATE);
                    strncpy_s(outResp->reason, "mock_grabbed", _TRUNCATE);
                } else {
                    strncpy_s(outResp->reason, "mock_grab_denied", _TRUNCATE);
                }
                return 1;
            case STEREIX_HAND_CMD_UPDATE_HELD_POSE:
                ++self->moveCalls;
                outResp->resultCode = self->moveResponse;
                if (self->moveResponse == STEREIX_INTERACT_RESULT_CONFIRMED_MOVED) {
                    outResp->confirmedObjectId = cmd->targetObjectId;
                    self->movedPos[0] = cmd->handPose.px;
                    self->movedPos[1] = cmd->handPose.py;
                    self->movedPos[2] = cmd->handPose.pz;
                    strncpy_s(outResp->targetName, self->targetName.c_str(), _TRUNCATE);
                } else {
                    strncpy_s(outResp->reason, "mock_move_blocked", _TRUNCATE);
                }
                return 1;
            case STEREIX_HAND_CMD_REQUEST_USE:
                ++self->useCalls;
                outResp->resultCode = self->useResponse;
                outResp->confirmedObjectId = self->hoverTargetId;
                strncpy_s(outResp->targetName, self->targetName.c_str(), _TRUNCATE);
                return 1;
            case STEREIX_HAND_CMD_REQUEST_RELEASE:
                ++self->releaseCalls;
                outResp->resultCode = STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED;
                return 1;
            default:
                outResp->resultCode = STEREIX_INTERACT_RESULT_UNSUPPORTED;
                return 1;
        }
    }

    IStereixHandInteractionAdapter MakeAbi() {
        IStereixHandInteractionAdapter a{};
        a.structSize = sizeof(IStereixHandInteractionAdapter);
        a.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        a.userContext = this;
        a.ProbeCapabilities = &MockAdapterState::Probe;
        a.ExecuteHandCommand = &MockAdapterState::Exec;
        return a;
    }
};

} // namespace

TEST(HandInteractionTest, HandTrackerBuildsValid26JointSnapshotAndRejectsNonFinitePoses) {
    XrHandJointLocationEXT joints[STEREIX_HAND_JOINT_COUNT]{};
    MakeOpenHand26Joints(joints);

    const StereixTrackedHandSnapshot snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(
        1u, joints, STEREIX_HAND_JOINT_COUNT, 4u);
    EXPECT_EQ(snap.handIndex, 1u);
    EXPECT_EQ(snap.trackingSource, static_cast<uint32_t>(STEREIX_HAND_SOURCE_OPENXR_EXT_HAND_TRACKING));
    EXPECT_EQ(snap.isTracked, 1u);
    EXPECT_EQ(snap.hasJoints, 1u);
    EXPECT_EQ(snap.trackingLostFrames, 0u);
    EXPECT_GT(snap.confidence, 0.9f);
    EXPECT_NEAR(snap.pinchPose.px, -0.035f, 1e-4f);

    joints[XR_HAND_JOINT_PALM_EXT].pose.orientation.w = std::numeric_limits<float>::quiet_NaN();
    const StereixTrackedHandSnapshot bad = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(
        1u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    EXPECT_EQ(bad.isTracked, 0u);
    EXPECT_EQ(bad.trackingLostFrames, 1u);
    EXPECT_FLOAT_EQ(bad.confidence, 0.0f);
}

TEST(HandInteractionTest, HandTrackerFallsBackToControllerPoseAndTracksLossSafely) {
    VrHandPoseState ctrl{};
    ctrl.gripPose = MakePose(0.2f, -0.1f, -0.4f);
    ctrl.aimPose = MakePose(0.2f, -0.08f, -0.45f);
    ctrl.isTracked = true;
    ctrl.trigger = 0.85f;
    ctrl.grip = 0.10f;

    const StereixTrackedHandSnapshot ok = openxr::OpenXRHandTracker::BuildFromControllerFallback(1u, ctrl, 2u);
    EXPECT_EQ(ok.trackingSource, static_cast<uint32_t>(STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK));
    EXPECT_EQ(ok.isTracked, 1u);
    EXPECT_EQ(ok.hasJoints, 0u);
    EXPECT_EQ(ok.trackingLostFrames, 0u);
    EXPECT_FLOAT_EQ(ok.triggerAnalog, 0.85f);

    ctrl.isTracked = false;
    const StereixTrackedHandSnapshot lost = openxr::OpenXRHandTracker::BuildFromControllerFallback(1u, ctrl, 3u);
    EXPECT_EQ(lost.isTracked, 0u);
    EXPECT_EQ(lost.trackingLostFrames, 4u);
}

TEST(HandInteractionTest, GestureRecognizerPinchGrabPokeHysteresisAndAmbiguityRejection) {
    HandGestureRecognizer rec;
    XrHandJointLocationEXT joints[STEREIX_HAND_JOINT_COUNT]{};
    MakeOpenHand26Joints(joints);

    StereixTrackedHandSnapshot snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(0u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    const RecognizedHandGesture open1 = rec.Update(0u, snap, 1.0f / 72.0f);
    const RecognizedHandGesture open2 = rec.Update(0u, snap, 1.0f / 72.0f);
    (void)open1;
    EXPECT_EQ(open2.gesture, STEREIX_GESTURE_OPEN_PALM);

    // Pinch thumb [5] & index [10] within 1.8cm: single frame stays quiet (dwell), 2nd frame confirms
    joints[5].pose.position = { -0.02f, 0.0f, -0.105f };
    joints[10].pose.position = { -0.02f, 0.0f, -0.110f };
    snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(0u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    const RecognizedHandGesture pinchFrame1 = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_FALSE(pinchFrame1.pinchJustPressed);
    const RecognizedHandGesture pinchFrame2 = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_TRUE(pinchFrame2.pinchJustPressed);
    EXPECT_TRUE(pinchFrame2.pinchHeld);
    EXPECT_EQ(pinchFrame2.gesture, STEREIX_GESTURE_PINCH);

    // Hysteresis zone (3.2cm between 2.5cm enter and 4.0cm exit) preserves hold
    joints[5].pose.position = { -0.052f, 0.0f, -0.110f };
    snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(0u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    const RecognizedHandGesture pinchHold = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_TRUE(pinchHold.pinchHeld);

    // Separate past 4.5cm releases pinch cleanly
    joints[5].pose.position = { -0.075f, 0.0f, -0.110f };
    snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(0u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    rec.Update(0u, snap, 1.0f / 72.0f);
    const RecognizedHandGesture pinchRel = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_FALSE(pinchRel.pinchHeld);

    // Point/poke: extended index, curled middle/ring/little
    MakeOpenHand26Joints(joints);
    PopulateCurledJoint(joints, 12, 13, 14, 15, 0.00f);
    PopulateCurledJoint(joints, 17, 18, 19, 20, 0.02f);
    PopulateCurledJoint(joints, 22, 23, 24, 25, 0.04f);
    snap = openxr::OpenXRHandTracker::BuildFromOpenXrJoints(0u, joints, STEREIX_HAND_JOINT_COUNT, 0u);
    rec.Update(0u, snap, 1.0f / 72.0f);
    const RecognizedHandGesture poke = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_TRUE(poke.pokeHeld);
    EXPECT_EQ(poke.gesture, STEREIX_GESTURE_POINT_POKE);

    // Low confidence rejected as ambiguous
    snap.confidence = 0.45f;
    const RecognizedHandGesture ambig = rec.Update(0u, snap, 1.0f / 72.0f);
    EXPECT_TRUE(ambig.ambiguous);
    EXPECT_EQ(ambig.gesture, STEREIX_GESTURE_AMBIGUOUS);
    EXPECT_FALSE(ambig.pokeHeld);
}

TEST(HandInteractionTest, GestureRecognizerAbortsHeldLatchesOnTrackingLoss) {
    HandGestureRecognizer rec;
    VrHandPoseState ctrl{};
    ctrl.gripPose = MakePose(0.1f, 0.0f, -0.3f);
    ctrl.isTracked = true;
    ctrl.grip = 0.90f;

    const StereixTrackedHandSnapshot ok = openxr::OpenXRHandTracker::BuildFromControllerFallback(0u, ctrl, 0u);
    rec.Update(0u, ok, 1.0f / 72.0f);
    const RecognizedHandGesture grabbed = rec.Update(0u, ok, 1.0f / 72.0f);
    ASSERT_TRUE(grabbed.grabHeld);

    ctrl.isTracked = false;
    const StereixTrackedHandSnapshot lost = openxr::OpenXRHandTracker::BuildFromControllerFallback(0u, ctrl, 0u);
    const RecognizedHandGesture aborted = rec.Update(0u, lost, 1.0f / 72.0f);
    EXPECT_TRUE(aborted.trackingLostAbort);
    EXPECT_TRUE(aborted.grabJustReleased);
    EXPECT_FALSE(aborted.grabHeld);
}

TEST(HandInteractionTest, HandRigRendererHidesOnTrackingLossAndNeverShowsFakeGrab) {
    HandRigRenderer rig;
    StereixTrackedHandSnapshot hands[2]{};
    RecognizedHandGesture gestures[2]{};
    hands[1].handIndex = 1u;
    hands[1].trackingSource = STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK;
    hands[1].isTracked = 1u;
    hands[1].palmPose = MakePose(0.2f, -0.1f, -0.4f);

    const bool noGrab[2] = { false, false };
    const bool hoverR[2] = { false, true };
    const bool yesGrab[2] = { false, true };

    const HandRigVisualFrame off = rig.BuildVisualFrame(false, hands, gestures, yesGrab, hoverR, 1.0f / 72.0f);
    EXPECT_FALSE(off.enabled);
    EXPECT_FALSE(off.hands[1].visible);
    EXPECT_FALSE(off.hands[1].showConfirmedGrabVisual);

    const HandRigVisualFrame hoverFrame = rig.BuildVisualFrame(true, hands, gestures, noGrab, hoverR, 1.0f / 72.0f);
    EXPECT_TRUE(hoverFrame.hands[1].visible);
    EXPECT_TRUE(hoverFrame.hands[1].showHoverHighlight);
    EXPECT_FALSE(hoverFrame.hands[1].showConfirmedGrabVisual);

    const HandRigVisualFrame confirmed = rig.BuildVisualFrame(true, hands, gestures, yesGrab, hoverR, 1.0f / 72.0f);
    EXPECT_TRUE(confirmed.hands[1].showConfirmedGrabVisual);

    hands[1].isTracked = 0u;
    const HandRigVisualFrame lostNow = rig.BuildVisualFrame(true, hands, gestures, yesGrab, hoverR, 0.05f);
    EXPECT_FALSE(lostNow.hands[1].showConfirmedGrabVisual);
    HandRigVisualFrame faded = lostNow;
    for (int i = 0; i < 6; ++i) {
        faded = rig.BuildVisualFrame(true, hands, gestures, yesGrab, hoverR, 0.05f);
    }
    EXPECT_FALSE(faded.hands[1].visible);
}

TEST(HandInteractionTest, InteractionControllerIsOptInAndRejectsUnsupportedGameWithoutFakeGrab) {
    HandObjectInteractionController ctrl;
    StereixTrackedHandSnapshot hands[2]{};
    hands[1].isTracked = 1u;
    hands[1].trackingSource = STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK;
    hands[1].palmPose = MakePose(0.2f, 0.0f, -0.4f);
    RecognizedHandGesture gestures[2]{};
    gestures[1].gesture = STEREIX_GESTURE_GRAB_FIST;
    gestures[1].grabJustPressed = true;
    gestures[1].grabHeld = true;

    MockAdapterState mock{};
    mock.caps = STEREIX_INTERACT_CAP_OBJECT_QUERY | STEREIX_INTERACT_CAP_GRAB_RELEASE;
    mock.hoverTargetId = 99u;
    auto abi = mock.MakeAbi();

    // 1. Default opt-in disabled: never runs interaction even with capable adapter registered
    HandInteractionStatus out[2]{};
    HandInteractionConfig cfg{};
    cfg.enabled = false;
    ctrl.RegisterAdapter(&abi);
    ctrl.Update(1u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::Disabled);
    EXPECT_EQ(mock.grabCalls, 0);

    // 2. Opt-in enabled on unsupported game (no adapter): never simulates or fakes a grab
    ctrl.UnregisterAdapter();
    cfg.enabled = true;
    ctrl.Update(2u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::UnsupportedGame);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_UNSUPPORTED);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_TRUE(out[1].controllerFallbackActive);
}

TEST(HandInteractionTest, InteractionControllerReEngineStyleAdapterAllowsConfirmedUseButBlocksGrab) {
    HandObjectInteractionController ctrl;
    MockAdapterState reMock{};
    reMock.caps = STEREIX_INTERACT_CAP_ACTIVATE_USE; // RE Engine honest truth: Use only, zero grab/physics
    auto abi = reMock.MakeAbi();
    ASSERT_TRUE(ctrl.RegisterAdapter(&abi));

    HandInteractionConfig cfg{};
    cfg.enabled = true;
    cfg.allowControllerFallback = true;

    StereixTrackedHandSnapshot hands[2]{};
    hands[1].isTracked = 1u;
    hands[1].trackingSource = STEREIX_HAND_SOURCE_OPENXR_EXT_HAND_TRACKING;
    hands[1].palmPose = MakePose(0.15f, -0.1f, -0.35f);
    RecognizedHandGesture gestures[2]{};
    gestures[1].gesture = STEREIX_GESTURE_GRAB_FIST;
    gestures[1].grabJustPressed = true;
    gestures[1].grabHeld = true;

    HandInteractionStatus out[2]{};
    ctrl.Update(1u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_UNSUPPORTED);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_NE(out[1].state, HandInteractionState::GrabbedConfirmed);
    EXPECT_EQ(reMock.grabCalls, 0);

    // Poke / interact triggers verified activate/use
    gestures[1] = {};
    gestures[1].gesture = STEREIX_GESTURE_POINT_POKE;
    gestures[1].pokeJustPressed = true;
    gestures[1].pokeHeld = true;
    ctrl.Update(2u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_CONFIRMED_USED);
    EXPECT_TRUE(out[1].inputActivatePulseTriggered);
    EXPECT_TRUE(ctrl.ConsumeVerifiedActivateInputPulse());
    EXPECT_FALSE(ctrl.ConsumeVerifiedActivateInputPulse());
}

TEST(HandInteractionTest, InteractionControllerVerifiedAdapterLifecycleGrabMoveUseReleaseAndTrackingLossAbort) {
    HandObjectInteractionController ctrl;
    MockAdapterState mock{};
    mock.caps =
        STEREIX_INTERACT_CAP_OBJECT_QUERY |
        STEREIX_INTERACT_CAP_GRAB_RELEASE |
        STEREIX_INTERACT_CAP_MOVE_TRANSFORM |
        STEREIX_INTERACT_CAP_ROTATE_TRANSFORM |
        STEREIX_INTERACT_CAP_PHYSICS_MANIPULATE |
        STEREIX_INTERACT_CAP_ACTIVATE_USE;
    mock.hoverTargetId = 42u;
    auto abi = mock.MakeAbi();
    ASSERT_TRUE(ctrl.RegisterAdapter(&abi));

    HandInteractionConfig cfg{};
    cfg.enabled = true;

    StereixTrackedHandSnapshot hands[2]{};
    hands[1].isTracked = 1u;
    hands[1].trackingSource = STEREIX_HAND_SOURCE_OPENXR_EXT_HAND_TRACKING;
    hands[1].palmPose = MakePose(0.1f, 0.0f, -0.4f);
    RecognizedHandGesture gestures[2]{};
    gestures[1].gesture = STEREIX_GESTURE_OPEN_PALM;
    HandInteractionStatus out[2]{};

    // 1. Hover query
    ctrl.Update(1u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::HoveringConfirmed);
    EXPECT_EQ(out[1].hoveredObjectId, 42u);

    // 2. Confirmed Grab
    gestures[1].gesture = STEREIX_GESTURE_GRAB_FIST;
    gestures[1].grabJustPressed = true;
    gestures[1].grabHeld = true;
    ctrl.Update(2u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::GrabbedConfirmed);
    EXPECT_EQ(out[1].heldObjectId, 42u);

    // 3. Confirmed Move while holding
    gestures[1].grabJustPressed = false;
    hands[1].palmPose = MakePose(0.35f, 0.25f, -0.50f);
    ctrl.Update(3u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::GrabbedConfirmed);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_CONFIRMED_MOVED);
    EXPECT_NEAR(mock.movedPos[0], 0.35f, 1e-4f);
    EXPECT_NEAR(mock.movedPos[1], 0.25f, 1e-4f);

    // 4. Clean Release
    gestures[1].grabHeld = false;
    gestures[1].grabJustReleased = true;
    ctrl.Update(4u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::Idle);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_EQ(mock.releaseCalls, 1);

    // 5. Tracking loss while holding aborts safely and releases object
    gestures[1].grabJustReleased = false;
    gestures[1].grabJustPressed = true;
    gestures[1].grabHeld = true;
    ctrl.Update(5u, cfg, true, hands, gestures, out);
    ASSERT_EQ(out[1].state, HandInteractionState::GrabbedConfirmed);

    hands[1].isTracked = 0u;
    gestures[1].trackingLostAbort = true;
    gestures[1].grabJustPressed = false;
    gestures[1].grabHeld = false;
    ctrl.Update(6u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::TrackingLostAbort);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_TRACKING_LOST_ABORTED);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_EQ(mock.releaseCalls, 2);
}

TEST(HandInteractionTest, InteractionControllerRejectsInvalidObjectAndPhysicsUnsafeBlockedWithoutFakeHold) {
    HandObjectInteractionController ctrl;
    MockAdapterState mock{};
    mock.caps =
        STEREIX_INTERACT_CAP_OBJECT_QUERY |
        STEREIX_INTERACT_CAP_GRAB_RELEASE |
        STEREIX_INTERACT_CAP_PHYSICS_MANIPULATE;
    mock.hoverTargetId = 77u;
    mock.grabResponse = STEREIX_INTERACT_RESULT_PHYSICS_UNSAFE_BLOCKED;
    auto abi = mock.MakeAbi();
    ASSERT_TRUE(ctrl.RegisterAdapter(&abi));

    HandInteractionConfig cfg{};
    cfg.enabled = true;
    StereixTrackedHandSnapshot hands[2]{};
    hands[1].isTracked = 1u;
    hands[1].palmPose = MakePose(0.2f, 0.0f, -0.4f);
    RecognizedHandGesture gestures[2]{};
    gestures[1].gesture = STEREIX_GESTURE_GRAB_FIST;
    gestures[1].grabJustPressed = true;
    gestures[1].grabHeld = true;

    HandInteractionStatus out[2]{};
    ctrl.Update(1u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_PHYSICS_UNSAFE_BLOCKED);
    EXPECT_NE(out[1].state, HandInteractionState::GrabbedConfirmed);

    // Also test mid-hold INVALID_OBJECT abort
    mock.grabResponse = STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED;
    mock.moveResponse = STEREIX_INTERACT_RESULT_INVALID_OBJECT;
    ctrl.Update(2u, cfg, true, hands, gestures, out);
    ASSERT_EQ(out[1].heldObjectId, 77u);
    gestures[1].grabJustPressed = false;
    ctrl.Update(3u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_EQ(out[1].lastResult, STEREIX_INTERACT_RESULT_INVALID_OBJECT);
    EXPECT_EQ(mock.releaseCalls, 1);
}

TEST(HandInteractionTest, InteractionControllerInputActivateFallbackPreservesNormalInputAndNeverClaimsGrab) {
    HandObjectInteractionController ctrl;
    HandInteractionConfig cfg{};
    cfg.enabled = true;
    cfg.allowControllerFallback = true;
    cfg.allowInputActivateFallback = true;

    StereixTrackedHandSnapshot hands[2]{};
    hands[1].isTracked = 1u;
    hands[1].trackingSource = STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK;
    hands[1].palmPose = MakePose(0.1f, 0.0f, -0.4f);
    RecognizedHandGesture gestures[2]{};
    gestures[1].gesture = STEREIX_GESTURE_POINT_POKE;
    gestures[1].pokeJustPressed = true;
    gestures[1].pokeHeld = true;

    HandInteractionStatus out[2]{};
    ctrl.Update(1u, cfg, true, hands, gestures, out);
    EXPECT_EQ(out[1].state, HandInteractionState::UnsupportedGame);
    EXPECT_EQ(out[1].heldObjectId, 0u);
    EXPECT_TRUE(out[1].inputActivatePulseTriggered);
    EXPECT_TRUE(out[1].controllerFallbackActive);
    EXPECT_TRUE(ctrl.ConsumeVerifiedActivateInputPulse());
}
