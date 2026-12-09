#include "hooks/input_manager.h"
#include "core/logger.h"
#include "core/subsystem_context.h"
#include "hooks/input_hook.h"
#include "core/overlay_manager.h"
#include "vr/vr_session_orchestrator.h"
#include "imgui.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <cstring>

namespace vrinject {

InputManager::InputManager() {}

InputManager::~InputManager() {
    m_handTracker.Shutdown();
    auto destroySpace = [](XrSpace& sp) {
        if (sp != XR_NULL_HANDLE) {
            xrDestroySpace(sp);
            sp = XR_NULL_HANDLE;
        }
    };
    destroySpace(m_leftGripSpace);
    destroySpace(m_rightGripSpace);
    destroySpace(m_leftAimSpace);
    destroySpace(m_rightAimSpace);

    if (m_actionSet != XR_NULL_HANDLE) {
        xrDestroyActionSet(m_actionSet);
        m_actionSet = XR_NULL_HANDLE;
    }
}

static XrResult CreateAction(XrActionSet set, XrActionType type, const char* name, const char* localizedName, XrAction* outAction) {
    XrActionCreateInfo info = {XR_TYPE_ACTION_CREATE_INFO};
    info.actionType = type;
    strcpy_s(info.actionName, name);
    strcpy_s(info.localizedActionName, localizedName);
    return xrCreateAction(set, &info, outAction);
}

bool InputManager::Initialize(XrInstance instance, XrSession session) {
    if (instance == XR_NULL_HANDLE || session == XR_NULL_HANDLE) {
        LOG_ERROR("InputManager: Invalid instance or session handle.");
        return false;
    }

    XrActionSetCreateInfo actionSetInfo = {XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy_s(actionSetInfo.actionSetName, "vrinject_gamepad");
    strcpy_s(actionSetInfo.localizedActionSetName, "VRInject Virtual Gamepad");
    
    XrResult res = xrCreateActionSet(instance, &actionSetInfo, &m_actionSet);
    if (XR_FAILED(res)) return false;
    
    // Create boolean actions
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "menu", "Menu", &m_actionMenu);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "a_button", "A Button", &m_actionA);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "b_button", "B Button", &m_actionB);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "x_button", "X Button", &m_actionX);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "y_button", "Y Button", &m_actionY);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "thumbstick_click_left", "Left Stick Click", &m_actionThumbstickClickLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_BOOLEAN_INPUT, "thumbstick_click_right", "Right Stick Click", &m_actionThumbstickClickRight);
    
    // Create float actions (Triggers & Grips)
    CreateAction(m_actionSet, XR_ACTION_TYPE_FLOAT_INPUT, "trigger_left", "Left Trigger", &m_actionTriggerLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_FLOAT_INPUT, "trigger_right", "Right Trigger", &m_actionTriggerRight);
    CreateAction(m_actionSet, XR_ACTION_TYPE_FLOAT_INPUT, "grip_left", "Left Grip", &m_actionGripLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_FLOAT_INPUT, "grip_right", "Right Grip", &m_actionGripRight);
    
    // Create vector2 actions (Thumbsticks)
    CreateAction(m_actionSet, XR_ACTION_TYPE_VECTOR2F_INPUT, "thumbstick_left", "Left Thumbstick", &m_actionThumbstickLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_VECTOR2F_INPUT, "thumbstick_right", "Right Thumbstick", &m_actionThumbstickRight);

    // Create 6DOF hand controller pose actions (grip + aim for L/R)
    CreateAction(m_actionSet, XR_ACTION_TYPE_POSE_INPUT, "grip_pose_left", "Left Hand Grip Pose", &m_actionGripPoseLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_POSE_INPUT, "grip_pose_right", "Right Hand Grip Pose", &m_actionGripPoseRight);
    CreateAction(m_actionSet, XR_ACTION_TYPE_POSE_INPUT, "aim_pose_left", "Left Hand Aim Pose", &m_actionAimPoseLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_POSE_INPUT, "aim_pose_right", "Right Hand Aim Pose", &m_actionAimPoseRight);

    // P0.1: Create haptic output actions for two-way rumble
    CreateAction(m_actionSet, XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic_left", "Left Haptic", &m_actionHapticLeft);
    CreateAction(m_actionSet, XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic_right", "Right Haptic", &m_actionHapticRight);
    
    auto GetPath = [&](const char* str) -> XrPath {
        XrPath p = XR_NULL_PATH;
        xrStringToPath(instance, str, &p);
        return p;
    };
    m_leftHandPath = GetPath("/user/hand/left");
    m_rightHandPath = GetPath("/user/hand/right");
    
    // --- Oculus Touch / Meta Quest 3 Touch Plus bindings ---
    std::vector<XrActionSuggestedBinding> oculusBindings = {
        {m_actionMenu, GetPath("/user/hand/left/input/menu/click")},
        {m_actionX, GetPath("/user/hand/left/input/x/click")},
        {m_actionY, GetPath("/user/hand/left/input/y/click")},
        {m_actionA, GetPath("/user/hand/right/input/a/click")},
        {m_actionB, GetPath("/user/hand/right/input/b/click")},
        {m_actionThumbstickClickLeft, GetPath("/user/hand/left/input/thumbstick/click")},
        {m_actionThumbstickClickRight, GetPath("/user/hand/right/input/thumbstick/click")},
        {m_actionTriggerLeft, GetPath("/user/hand/left/input/trigger/value")},
        {m_actionTriggerRight, GetPath("/user/hand/right/input/trigger/value")},
        {m_actionGripLeft, GetPath("/user/hand/left/input/squeeze/value")},
        {m_actionGripRight, GetPath("/user/hand/right/input/squeeze/value")},
        {m_actionThumbstickLeft, GetPath("/user/hand/left/input/thumbstick")},
        {m_actionThumbstickRight, GetPath("/user/hand/right/input/thumbstick")},
        {m_actionGripPoseLeft, GetPath("/user/hand/left/input/grip/pose")},
        {m_actionGripPoseRight, GetPath("/user/hand/right/input/grip/pose")},
        {m_actionAimPoseLeft, GetPath("/user/hand/left/input/aim/pose")},
        {m_actionAimPoseRight, GetPath("/user/hand/right/input/aim/pose")},
        // P0.1: Haptic outputs
        {m_actionHapticLeft, GetPath("/user/hand/left/output/haptic")},
        {m_actionHapticRight, GetPath("/user/hand/right/output/haptic")}
    };
    
    // --- Valve Index bindings ---
    std::vector<XrActionSuggestedBinding> indexBindings = {
        {m_actionMenu, GetPath("/user/hand/left/input/a/click")},
        {m_actionA, GetPath("/user/hand/right/input/a/click")},
        {m_actionB, GetPath("/user/hand/right/input/b/click")},
        {m_actionThumbstickClickLeft, GetPath("/user/hand/left/input/thumbstick/click")},
        {m_actionThumbstickClickRight, GetPath("/user/hand/right/input/thumbstick/click")},
        {m_actionTriggerLeft, GetPath("/user/hand/left/input/trigger/value")},
        {m_actionTriggerRight, GetPath("/user/hand/right/input/trigger/value")},
        {m_actionGripLeft, GetPath("/user/hand/left/input/squeeze/value")},
        {m_actionGripRight, GetPath("/user/hand/right/input/squeeze/value")},
        {m_actionThumbstickLeft, GetPath("/user/hand/left/input/thumbstick")},
        {m_actionThumbstickRight, GetPath("/user/hand/right/input/thumbstick")},
        {m_actionGripPoseLeft, GetPath("/user/hand/left/input/grip/pose")},
        {m_actionGripPoseRight, GetPath("/user/hand/right/input/grip/pose")},
        {m_actionAimPoseLeft, GetPath("/user/hand/left/input/aim/pose")},
        {m_actionAimPoseRight, GetPath("/user/hand/right/input/aim/pose")},
        // P0.1: Haptic outputs
        {m_actionHapticLeft, GetPath("/user/hand/left/output/haptic")},
        {m_actionHapticRight, GetPath("/user/hand/right/output/haptic")}
    };
    
    // --- Simple controller bindings (fallback) ---
    std::vector<XrActionSuggestedBinding> simpleBindings = {
        {m_actionMenu, GetPath("/user/hand/left/input/menu/click")},
        {m_actionA, GetPath("/user/hand/right/input/select/click")},
        {m_actionTriggerLeft, GetPath("/user/hand/left/input/select/click")},
        {m_actionTriggerRight, GetPath("/user/hand/right/input/select/click")},
        {m_actionGripPoseLeft, GetPath("/user/hand/left/input/grip/pose")},
        {m_actionGripPoseRight, GetPath("/user/hand/right/input/grip/pose")},
        {m_actionAimPoseLeft, GetPath("/user/hand/left/input/aim/pose")},
        {m_actionAimPoseRight, GetPath("/user/hand/right/input/aim/pose")},
        // P0.1: Haptic outputs
        {m_actionHapticLeft, GetPath("/user/hand/left/output/haptic")},
        {m_actionHapticRight, GetPath("/user/hand/right/output/haptic")}
    };

    XrInteractionProfileSuggestedBinding suggestedBindingsOculus = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggestedBindingsOculus.interactionProfile = GetPath("/interaction_profiles/oculus/touch_controller");
    suggestedBindingsOculus.suggestedBindings = oculusBindings.data();
    suggestedBindingsOculus.countSuggestedBindings = (uint32_t)oculusBindings.size();
    xrSuggestInteractionProfileBindings(instance, &suggestedBindingsOculus);

    XrInteractionProfileSuggestedBinding suggestedBindingsIndex = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggestedBindingsIndex.interactionProfile = GetPath("/interaction_profiles/valve/index_controller");
    suggestedBindingsIndex.suggestedBindings = indexBindings.data();
    suggestedBindingsIndex.countSuggestedBindings = (uint32_t)indexBindings.size();
    xrSuggestInteractionProfileBindings(instance, &suggestedBindingsIndex);
    
    XrInteractionProfileSuggestedBinding suggestedBindingsSimple = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggestedBindingsSimple.interactionProfile = GetPath("/interaction_profiles/khr/simple_controller");
    suggestedBindingsSimple.suggestedBindings = simpleBindings.data();
    suggestedBindingsSimple.countSuggestedBindings = (uint32_t)simpleBindings.size();
    xrSuggestInteractionProfileBindings(instance, &suggestedBindingsSimple);
    
    XrSessionActionSetsAttachInfo attachInfo = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &m_actionSet;
    xrAttachSessionActionSets(session, &attachInfo);

    auto createPoseSpace = [&](XrAction act, XrSpace& outSpace) {
        if (act == XR_NULL_HANDLE) return;
        XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        spaceInfo.action = act;
        spaceInfo.poseInActionSpace.orientation.w = 1.0f;
        xrCreateActionSpace(session, &spaceInfo, &outSpace);
    };
    createPoseSpace(m_actionGripPoseLeft, m_leftGripSpace);
    createPoseSpace(m_actionGripPoseRight, m_rightGripSpace);
    createPoseSpace(m_actionAimPoseLeft, m_leftAimSpace);
    createPoseSpace(m_actionAimPoseRight, m_rightAimSpace);
    m_handTracker.Initialize(instance, session);

    LOG_INFO("InputManager: OpenXR input actions + L/R 6DOF grip/aim spaces initialized.");
    return true;
}

static bool GetBool(XrSession session, XrAction action) {
    XrActionStateGetInfo getInfo = {XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = action;
    XrActionStateBoolean state = {XR_TYPE_ACTION_STATE_BOOLEAN};
    if (XR_SUCCEEDED(xrGetActionStateBoolean(session, &getInfo, &state))) return state.currentState;
    return false;
}

static float GetFloat(XrSession session, XrAction action) {
    XrActionStateGetInfo getInfo = {XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = action;
    XrActionStateFloat state = {XR_TYPE_ACTION_STATE_FLOAT};
    if (XR_SUCCEEDED(xrGetActionStateFloat(session, &getInfo, &state))) return state.currentState;
    return 0.0f;
}

static XrVector2f GetVector2(XrSession session, XrAction action) {
    XrActionStateGetInfo getInfo = {XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = action;
    XrActionStateVector2f state = {XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(session, &getInfo, &state))) return state.currentState;
    return {0.0f, 0.0f};
}

void InputManager::ApplyHaptics(XrSession session, float leftAmplitude, float rightAmplitude) {
    // Fire haptic pulses on the VR controllers corresponding to game vibration.
    // Duration is 100ms (game typically calls XInputSetState every frame).
    XrHapticVibration vibration = {XR_TYPE_HAPTIC_VIBRATION};
    vibration.duration = 100000000; // 100ms in nanoseconds
    vibration.frequency = XR_FREQUENCY_UNSPECIFIED;

    if (leftAmplitude > 0.01f) {
        vibration.amplitude = leftAmplitude;
        XrHapticActionInfo hapticInfo = {XR_TYPE_HAPTIC_ACTION_INFO};
        hapticInfo.action = m_actionHapticLeft;
        xrApplyHapticFeedback(session, &hapticInfo, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
    }

    if (rightAmplitude > 0.01f) {
        vibration.amplitude = rightAmplitude;
        XrHapticActionInfo hapticInfo = {XR_TYPE_HAPTIC_ACTION_INFO};
        hapticInfo.action = m_actionHapticRight;
        xrApplyHapticFeedback(session, &hapticInfo, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
    }
}

void InputManager::ApplyRightHapticClick(XrSession session, float amplitude, int64_t durationNs) {
    if (session == XR_NULL_HANDLE || m_actionHapticRight == XR_NULL_HANDLE) return;
    XrHapticVibration vibration = {XR_TYPE_HAPTIC_VIBRATION};
    vibration.duration = durationNs;
    vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
    vibration.amplitude = amplitude;
    XrHapticActionInfo hapticInfo = {XR_TYPE_HAPTIC_ACTION_INFO};
    hapticInfo.action = m_actionHapticRight;
    xrApplyHapticFeedback(session, &hapticInfo, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
}

void InputManager::Update(XrSession session, bool menuPointerActive) {
    if (session == XR_NULL_HANDLE || m_actionSet == XR_NULL_HANDLE) return;

    // Runtime [Shift+F9] Comfort Snap Turn cycle (OFF/Smooth -> 30 deg -> 45 deg).
    // Bare [F9] is dedicated to VR Custom HUD toggle in FrameCoordinator (eliminates F9 double-binding collision).
    const bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool f9Down = shiftDown && !ctrlDown && ((GetAsyncKeyState(VK_F9) & 0x8000) != 0);
    if (f9Down && !m_f9WasDown) {
        if (m_snapTurnDeg == 0) m_snapTurnDeg = 30;
        else if (m_snapTurnDeg == 30) m_snapTurnDeg = 45;
        else m_snapTurnDeg = 0;
        LOG_INFO("InputManager: Comfort Snap Turn cycled to %d deg [Shift+F9] (0=Smooth).", m_snapTurnDeg);
    }
    m_f9WasDown = f9Down;

    XrActiveActionSet activeActionSet = {m_actionSet, XR_NULL_PATH};
    XrActionsSyncInfo syncInfo = {XR_TYPE_ACTIONS_SYNC_INFO};
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets = &activeActionSet;
    
    if (XR_FAILED(xrSyncActions(session, &syncInfo))) return;
    
    XINPUT_STATE state = {};
    state.dwPacketNumber = 1;
    
    bool menuPressed = GetBool(session, m_actionMenu);
    bool thumbClickL = GetBool(session, m_actionThumbstickClickLeft);
    bool thumbClickR = GetBool(session, m_actionThumbstickClickRight);
    bool dualStickClick = thumbClickL && thumbClickR;
    bool toggleRequested = menuPressed || dualStickClick;

    static bool s_lastToggleRequested = false;
    if (toggleRequested && !s_lastToggleRequested) {
        OverlayManager::GetInstance().ToggleOverlayFromGamepadChord("VR motion controller");
    }
    s_lastToggleRequested = toggleRequested;

    // --- P0.1: D-Pad Emulation ---
    // When left stick is clicked and held, left thumbstick axes map to D-Pad directions
    // instead of analog movement. This enables item cycling in Sekiro, Elden Ring, etc.
    XrVector2f thumbL = GetVector2(session, m_actionThumbstickLeft);
    XrVector2f thumbR = GetVector2(session, m_actionThumbstickRight);
    
    bool leftStickClickNow = thumbClickL && !dualStickClick;
    m_leftStickClickHeld = leftStickClickNow;

    bool emitLeftThumbClick = false;
    if (leftStickClickNow) {
        if (std::abs(thumbL.x) >= 0.45f || std::abs(thumbL.y) >= 0.45f) {
            // D-Pad mode: cardinal directions from left thumbstick
            const float DPAD_THRESHOLD = 0.45f;
            if (thumbL.y >  DPAD_THRESHOLD) state.Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_UP;
            if (thumbL.y < -DPAD_THRESHOLD) state.Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_DOWN;
            if (thumbL.x < -DPAD_THRESHOLD) state.Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_LEFT;
            if (thumbL.x >  DPAD_THRESHOLD) state.Gamepad.wButtons |= XINPUT_GAMEPAD_DPAD_RIGHT;
            // Don't send analog stick movement while in D-Pad mode
            thumbL = {0.0f, 0.0f};
        } else {
            emitLeftThumbClick = true;
        }
    }

    // --- Standard button mapping ---
    if (GetBool(session, m_actionA)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_A;
    if (GetBool(session, m_actionB)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_B;
    if (GetBool(session, m_actionX)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_X;
    if (GetBool(session, m_actionY)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_Y;
    if (!menuPointerActive && !OverlayManager::GetInstance().IsOverlayVisible()) {
        if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
            if (orch->ConsumeVerifiedHandActivatePulse()) {
                state.Gamepad.wButtons |= XINPUT_GAMEPAD_A;
            }
        }
    }
    if (emitLeftThumbClick) state.Gamepad.wButtons |= XINPUT_GAMEPAD_LEFT_THUMB;
    if (thumbClickR && !dualStickClick) state.Gamepad.wButtons |= XINPUT_GAMEPAD_RIGHT_THUMB;

    // P0.1: Left Grip → Left Shoulder (LB), Right Grip → Right Shoulder (RB)
    float gripL = GetFloat(session, m_actionGripLeft);
    float gripR = GetFloat(session, m_actionGripRight);
    if (gripL > 0.5f) state.Gamepad.wButtons |= XINPUT_GAMEPAD_LEFT_SHOULDER;
    if (gripR > 0.5f) state.Gamepad.wButtons |= XINPUT_GAMEPAD_RIGHT_SHOULDER;

    // P0.1: Start/Back mapping via grip modifier
    // Left Grip + A → Start,  Left Grip + B → Back
    if (gripL > 0.5f) {
        if (GetBool(session, m_actionA)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_START;
        if (GetBool(session, m_actionB)) state.Gamepad.wButtons |= XINPUT_GAMEPAD_BACK;
    }

    // Milestone 1 HUD quick-toggle chord: Left Grip > 0.6 + Left Stick Click (rising edge)
    const bool hudChordHeld = (gripL > 0.6f) && thumbClickL && !dualStickClick;
    if (hudChordHeld && !m_prevHudChordHeld) {
        m_vrHudToggleRequested = true;
    }
    m_prevHudChordHeld = hudChordHeld;
    
    const float trigL = GetFloat(session, m_actionTriggerLeft);
    const float trigR = GetFloat(session, m_actionTriggerRight);

    auto clamp01 = [](float v) {
        if (!std::isfinite(v)) return 0.0f;
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    };
    const float thumbMagL = clamp01(std::sqrt(thumbL.x * thumbL.x + thumbL.y * thumbL.y));
    const float thumbMagR = clamp01(std::sqrt(thumbR.x * thumbR.x + thumbR.y * thumbR.y));
    const bool leftThumbBtn = GetBool(session, m_actionX) || GetBool(session, m_actionY) || thumbClickL;
    const bool rightThumbBtn = GetBool(session, m_actionA) || GetBool(session, m_actionB) || thumbClickR;
    m_handTrigger[0].store(clamp01(trigL), std::memory_order_relaxed);
    m_handTrigger[1].store(clamp01(trigR), std::memory_order_relaxed);
    m_handGrip[0].store(clamp01(gripL), std::memory_order_relaxed);
    m_handGrip[1].store(clamp01(gripR), std::memory_order_relaxed);
    m_handThumb[0].store((std::max)(leftThumbBtn ? 1.0f : 0.0f, thumbMagL * 0.85f), std::memory_order_relaxed);
    m_handThumb[1].store((std::max)(rightThumbBtn ? 1.0f : 0.0f, thumbMagR * 0.85f), std::memory_order_relaxed);

    const bool overlayOpen = OverlayManager::GetInstance().IsOverlayVisible();
    const bool overlayTriggerHeld = overlayOpen && (trigR > 0.65f);
    OverlayManager::GetInstance().SetExternalTriggerState(overlayTriggerHeld);
    static bool s_prevOverlayTriggerHeld = false;
    if (overlayTriggerHeld && !s_prevOverlayTriggerHeld) {
        ApplyRightHapticClick(session, 0.38f, 30000000);
    }
    s_prevOverlayTriggerHeld = overlayTriggerHeld;

    // Phase 9: Real Trigger-click -> OS Left Mouse Button + tactile haptic click when pointing at game Menus / Settings
    const bool triggerClickNow = (!overlayOpen) && menuPointerActive && (trigR > 0.65f);
    if (triggerClickNow && !m_menuLeftMouseHeld) {
        INPUT inp{};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        SendInput(1, &inp, sizeof(INPUT));
        ApplyRightHapticClick(session, 0.38f, 30000000); // 30ms crisp click detent
        m_menuLeftMouseHeld = true;
    } else if (!triggerClickNow && m_menuLeftMouseHeld) {
        INPUT inp{};
        inp.type = INPUT_MOUSE;
        inp.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(1, &inp, sizeof(INPUT));
        m_menuLeftMouseHeld = false;
    }

    // Apply radial deadzone to eliminate Quest Touch stick drift
    if (!leftStickClickNow) {
        ApplyRadialDeadzone(thumbL.x, thumbL.y, 0.16f, thumbL.x, thumbL.y);
    }
    ApplyRadialDeadzone(thumbR.x, thumbR.y, 0.16f, thumbR.x, thumbR.y);

    auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();
    const bool inNativeFppGameplay =
        vrOrch &&
        vrOrch->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP &&
        vrOrch->GetTelemetrySnapshot().activeSceneMode == SceneDisplayMode::GAMEPLAY_STEREO;

    // Optional comfort Snap Turn on Right Thumbstick horizontal axis (when enabled via [F9])
    if (m_snapTurnDeg > 0 && !menuPointerActive) {
        if (std::abs(thumbR.x) > 0.72f) {
            if (!m_snapTurnLatched) {
                const float yawSnap = (thumbR.x > 0.0f ? 1.0f : -1.0f) * static_cast<float>(m_snapTurnDeg);
                InputHook::GetInstance().InjectAimDelta(0.0f, yawSnap);
                if (inNativeFppGameplay) {
                    vrOrch->GetPoseRig().ApplySnapOrSmoothTurnDeg(-yawSnap);
                }
                ApplyRightHapticClick(session, 0.22f, 20000000);
                m_snapTurnLatched = true;
            }
            thumbR.x = 0.0f;
        } else if (std::abs(thumbR.x) < 0.30f) {
            m_snapTurnLatched = false;
        } else {
            thumbR.x = 0.0f;
        }
    }

    state.Gamepad.bLeftTrigger = (BYTE)(trigL * 255.0f);
    state.Gamepad.bRightTrigger = (BYTE)(trigR * 255.0f);
    
    state.Gamepad.sThumbLX = (SHORT)(thumbL.x * 32767.0f);
    state.Gamepad.sThumbLY = (SHORT)(thumbL.y * 32767.0f);
    state.Gamepad.sThumbRX = (SHORT)(thumbR.x * 32767.0f);
    state.Gamepad.sThumbRY = (SHORT)(thumbR.y * 32767.0f);
    
    // --- P0.1: Two-Way Rumble Haptics ---
    // Consume vibration values stored by HookedXInputSetState and apply them
    // as OpenXR haptic feedback on the VR motion controllers.
    float vibLeft = 0.0f, vibRight = 0.0f;
    if (InputHook::GetInstance().ConsumeVibration(vibLeft, vibRight)) {
        ApplyHaptics(session, vibLeft, vibRight);
    }

    // Determine if user has Touch controllers bound/tracked or actively providing input
    bool isActive = state.Gamepad.wButtons != 0 || state.Gamepad.bLeftTrigger > 0 || state.Gamepad.bRightTrigger > 0 ||
                    abs(state.Gamepad.sThumbLX) > 2000 || abs(state.Gamepad.sThumbLY) > 2000 ||
                    abs(state.Gamepad.sThumbRX) > 2000 || abs(state.Gamepad.sThumbRY) > 2000;

    if ((m_loggedInteractionProfile && m_activeInteractionProfile != "Unbound") || m_anyHandTracked || isActive) {
        m_vrControllersLatched = true;
    }

    if (std::memcmp(&state.Gamepad, &m_prevEmulatedGamepad, sizeof(XINPUT_GAMEPAD)) != 0) {
        ++m_xinputPacketNumber;
        m_prevEmulatedGamepad = state.Gamepad;
    }
    state.dwPacketNumber = m_xinputPacketNumber;

    if (overlayOpen) {
        OverlayManager::GetInstance().FeedGamepadInput(state.Gamepad);
    }

    InputHook::GetInstance().SetVrMenuPointerActive(!overlayOpen && menuPointerActive);
    InputHook::GetInstance().SetVRControllersActive(m_vrControllersLatched || isActive);
    InputHook::GetInstance().UpdateEmulatedState(state);
}

bool InputManager::ConsumeVrHudToggleRequest() {
    bool req = m_vrHudToggleRequested;
    m_vrHudToggleRequested = false;
    return req;
}

void InputManager::GetHandAnalogState(int handIdx, float& outTrigger, float& outGrip, float& outThumb) const {
    const int idx = (handIdx == 1) ? 1 : 0;
    outTrigger = m_handTrigger[idx].load(std::memory_order_relaxed);
    outGrip    = m_handGrip[idx].load(std::memory_order_relaxed);
    outThumb   = m_handThumb[idx].load(std::memory_order_relaxed);
}

void InputManager::GetLatestTrackedHands(StereixTrackedHandSnapshot outHands[2]) const {
    if (!outHands) return;
    std::lock_guard<std::mutex> lock(m_trackedHandsMutex);
    outHands[0] = m_latestTrackedHands[0];
    outHands[1] = m_latestTrackedHands[1];
}

void InputManager::ApplyRadialDeadzone(float rawX, float rawY, float deadzone, float& outX, float& outY) {
    if (!std::isfinite(rawX) || !std::isfinite(rawY)) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    const float dz = (std::min)(0.85f, (std::max)(0.0f, deadzone));
    const float mag = std::sqrt(rawX * rawX + rawY * rawY);
    if (!std::isfinite(mag) || mag <= dz || mag < 1e-6f) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    const float scaled = (std::min)(1.0f, (mag - dz) / (1.0f - dz));
    outX = (rawX / mag) * scaled;
    outY = (rawY / mag) * scaled;
}

void InputManager::TransformStickToHmdForward(
    float stickX, float stickY,
    const StereixPose6DOF& calibratedHeadPose,
    float& outX, float& outY)
{
    const float sx = std::isfinite(stickX) ? (std::min)(1.0f, (std::max)(-1.0f, stickX)) : 0.0f;
    const float sy = std::isfinite(stickY) ? (std::min)(1.0f, (std::max)(-1.0f, stickY)) : 0.0f;
    outX = sx;
    outY = sy;

    if ((calibratedHeadPose.validFlags & 1u) == 0u) {
        return;
    }
    float qx = calibratedHeadPose.qx;
    float qy = calibratedHeadPose.qy;
    float qz = calibratedHeadPose.qz;
    float qw = calibratedHeadPose.qw;
    const float normSq = qx * qx + qy * qy + qz * qz + qw * qw;
    if (!std::isfinite(normSq) || normSq < 0.25f || normSq > 4.0f) {
        return;
    }
    const float invNorm = 1.0f / std::sqrt(normSq);
    qx *= invNorm; qy *= invNorm; qz *= invNorm; qw *= invNorm;

    // OpenXR local forward (-Z) rotated by calibrated head quaternion
    const float fx = -2.0f * (qx * qz + qy * qw);
    const float fz = -(1.0f - 2.0f * (qx * qx + qy * qy));
    const float horizLen = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(horizLen) || horizLen < 1e-4f) {
        return;
    }
    const float cosYaw = -fz / horizLen;
    const float sinYaw =  fx / horizLen;
    outX = (std::min)(1.0f, (std::max)(-1.0f, sx * cosYaw + sy * sinYaw));
    outY = (std::min)(1.0f, (std::max)(-1.0f, -sx * sinYaw + sy * cosYaw));
}

void InputManager::LocateHandPoses(
    XrSession session,
    XrSpace referenceSpace,
    XrTime displayTime,
    XrPosef& outLeftGrip, bool& outLeftGripValid,
    XrPosef& outRightGrip, bool& outRightGripValid,
    XrPosef& outLeftAim, bool& outLeftAimValid,
    XrPosef& outRightAim, bool& outRightAimValid)
{
    auto resetPose = [](XrPosef& p, bool& valid) {
        p = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
        valid = false;
    };
    resetPose(outLeftGrip, outLeftGripValid);
    resetPose(outRightGrip, outRightGripValid);
    resetPose(outLeftAim, outLeftAimValid);
    resetPose(outRightAim, outRightAimValid);

    if (session == XR_NULL_HANDLE || referenceSpace == XR_NULL_HANDLE || displayTime <= 0) {
        return;
    }

    auto locateOne = [&](XrSpace space, XrPosef& outPose, bool& outValid) {
        if (space == XR_NULL_HANDLE) return;
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(space, referenceSpace, displayTime, &loc))) {
            const bool oriOk = (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0;
            const bool posOk = (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
            if (oriOk && posOk) {
                outPose = loc.pose;
                outValid = true;
            }
        }
    };

    locateOne(m_leftGripSpace, outLeftGrip, outLeftGripValid);
    locateOne(m_rightGripSpace, outRightGrip, outRightGripValid);
    locateOne(m_leftAimSpace, outLeftAim, outLeftAimValid);
    locateOne(m_rightAimSpace, outRightAim, outRightAimValid);

    auto toPose6 = [](const XrPosef& xp, bool valid) -> StereixPose6DOF {
        StereixPose6DOF p{};
        p.qx = xp.orientation.x; p.qy = xp.orientation.y; p.qz = xp.orientation.z; p.qw = xp.orientation.w;
        p.px = xp.position.x; p.py = xp.position.y; p.pz = xp.position.z;
        p.validFlags = valid ? 3u : 0u;
        return p;
    };
    VrHandPoseState ctrlFallback[2]{};
    ctrlFallback[0].gripPose = toPose6(outLeftGrip, outLeftGripValid);
    ctrlFallback[0].aimPose = toPose6(outLeftAim, outLeftAimValid);
    ctrlFallback[0].isTracked = outLeftGripValid || outLeftAimValid;
    GetHandAnalogState(0, ctrlFallback[0].trigger, ctrlFallback[0].grip, ctrlFallback[0].thumb);

    ctrlFallback[1].gripPose = toPose6(outRightGrip, outRightGripValid);
    ctrlFallback[1].aimPose = toPose6(outRightAim, outRightAimValid);
    ctrlFallback[1].isTracked = outRightGripValid || outRightAimValid;
    GetHandAnalogState(1, ctrlFallback[1].trigger, ctrlFallback[1].grip, ctrlFallback[1].thumb);

    StereixTrackedHandSnapshot locatedHands[2]{};
    m_handTracker.LocateHands(
        referenceSpace, displayTime,
        ctrlFallback[0], ctrlFallback[1], true,
        locatedHands[0], locatedHands[1]);
    {
        std::lock_guard<std::mutex> lock(m_trackedHandsMutex);
        m_latestTrackedHands[0] = locatedHands[0];
        m_latestTrackedHands[1] = locatedHands[1];
    }
    if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
        orch->SetTrackedHandsSnapshot(locatedHands);
    }

    m_anyHandTracked = (outLeftGripValid || outRightGripValid || outLeftAimValid || outRightAimValid ||
                        locatedHands[0].isTracked != 0u || locatedHands[1].isTracked != 0u);
}

const std::string& InputManager::RefreshActiveInteractionProfile(XrInstance instance, XrSession session) {
    if (instance == XR_NULL_HANDLE || session == XR_NULL_HANDLE || m_leftHandPath == XR_NULL_PATH) {
        return m_activeInteractionProfile;
    }
    XrInteractionProfileState state{XR_TYPE_INTERACTION_PROFILE_STATE};
    if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(session, m_leftHandPath, &state)) && state.interactionProfile != XR_NULL_PATH) {
        uint32_t outLen = 0;
        char buf[256] = {};
        if (XR_SUCCEEDED(xrPathToString(instance, state.interactionProfile, sizeof(buf), &outLen, buf)) && outLen > 0) {
            std::string newProfile(buf);
            if (newProfile != m_activeInteractionProfile || !m_loggedInteractionProfile) {
                m_activeInteractionProfile = newProfile;
                m_loggedInteractionProfile = true;
                LOG_INFO("InputManager: Active OpenXR interaction profile = '%s'", m_activeInteractionProfile.c_str());
            }
        }
    }
    return m_activeInteractionProfile;
}

void InputManager::ExtractHeadAnglesDeg(const XrQuaternionf& q, float& outYawDeg, float& outPitchDeg) {
    float normSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (normSq < 1e-6f) {
        outYawDeg = 0.0f;
        outPitchDeg = 0.0f;
        return;
    }
    float invNorm = 1.0f / std::sqrt(normSq);
    float x = q.x * invNorm;
    float y = q.y * invNorm;
    float z = q.z * invNorm;
    float w = q.w * invNorm;

    // OpenXR right-handed forward vector (-Z rotated by head orientation)
    float fx = -2.0f * (x * z + y * w);
    float fy = -2.0f * (y * z - x * w);
    float fz = -(1.0f - 2.0f * (x * x + y * y));

    constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
    // Yaw: turning head RIGHT (+X) yields positive yaw delta
    outYawDeg = std::atan2(fx, -fz) * kRadToDeg;
    // Pitch: tilting head UP (+Y) yields positive pitch delta
    outPitchDeg = std::asin(std::clamp(fy, -1.0f, 1.0f)) * kRadToDeg;
}

void InputManager::ComputeHeadDeltaDeg(const XrQuaternionf& prevQ, const XrQuaternionf& currQ,
                                       float& outDeltaYawDeg, float& outDeltaPitchDeg) {
    float prevYaw = 0.0f, prevPitch = 0.0f;
    float currYaw = 0.0f, currPitch = 0.0f;
    ExtractHeadAnglesDeg(prevQ, prevYaw, prevPitch);
    ExtractHeadAnglesDeg(currQ, currYaw, currPitch);

    float dYaw = currYaw - prevYaw;
    while (dYaw > 180.0f) dYaw -= 360.0f;
    while (dYaw < -180.0f) dYaw += 360.0f;

    float dPitch = currPitch - prevPitch;

    // Guard against single-frame tracking re-acquisition / recenter teleports
    if (std::abs(dYaw) > 35.0f || std::abs(dPitch) > 35.0f) {
        outDeltaYawDeg = 0.0f;
        outDeltaPitchDeg = 0.0f;
        return;
    }

    outDeltaYawDeg = dYaw;
    outDeltaPitchDeg = dPitch;
}

void InputManager::UpdateHeadTracking(const XrPosef& headPose, bool active) {
    if (!active || OverlayManager::GetInstance().IsOverlayVisible()) {
        m_hasPrevHeadPose = false;
        InputHook::GetInstance().ResetAimAccumulator();
        return;
    }

    if (!m_hasPrevHeadPose) {
        m_prevHeadPose = headPose;
        m_hasPrevHeadPose = true;
        return;
    }

    float dYawDeg = 0.0f;
    float dPitchDeg = 0.0f;
    ComputeHeadDeltaDeg(m_prevHeadPose.orientation, headPose.orientation, dYawDeg, dPitchDeg);
    m_prevHeadPose = headPose;

    if (std::abs(dYawDeg) < 0.005f && std::abs(dPitchDeg) < 0.005f) {
        return;
    }

    InputHook::GetInstance().InjectAimDelta(dPitchDeg, dYawDeg);
}

} // namespace vrinject
