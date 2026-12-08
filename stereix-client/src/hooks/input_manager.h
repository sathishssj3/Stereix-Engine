#pragma once
#include <atomic>
#include <d3d11.h>
#include <string>
#include <windows.h>
#include <xinput.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include "rendering/openxr/openxr.h"
#include "stereix/engine_adapter_abi.h"
#include "openxr/openxr_hand_tracker.h"
#include <mutex>

namespace vrinject {

class InputManager {
public:
    InputManager();
    ~InputManager();

    bool Initialize(XrInstance instance, XrSession session);
    void Update(XrSession session, bool menuPointerActive = false);

    // Locates L/R controller grip & aim 6DOF poses at the coherent OpenXR predictedDisplayTime
    void LocateHandPoses(
        XrSession session,
        XrSpace referenceSpace,
        XrTime displayTime,
        XrPosef& outLeftGrip, bool& outLeftGripValid,
        XrPosef& outRightGrip, bool& outRightGripValid,
        XrPosef& outLeftAim, bool& outLeftAimValid,
        XrPosef& outRightAim, bool& outRightAimValid);

    // Queries & caches live OpenXR interaction profile path (verifies Quest 3 Touch Plus live)
    const std::string& RefreshActiveInteractionProfile(XrInstance instance, XrSession session);
    const std::string& GetActiveInteractionProfile() const { return m_activeInteractionProfile; }

    // Rising-edge controller chord (Left Grip + Left Stick Click) for instant VR HUD Show/Hide
    bool ConsumeVrHudToggleRequest();

    // Thread-safe analog finger states (0..1) for rigged VR hand visualization
    void GetHandAnalogState(int handIdx, float& outTrigger, float& outGrip, float& outThumb) const;
    void GetLatestTrackedHands(StereixTrackedHandSnapshot outHands[2]) const;
    bool IsOpticalHandTrackingActive() const { return m_handTracker.IsOpticalHandTrackingActive(); }

    // Drives 6DOF/3DOF game camera look from live OpenXR headset orientation deltas
    void UpdateHeadTracking(const XrPosef& headPose, bool active);

    // Pure math helpers (exposed for unit verification)
    static void ExtractHeadAnglesDeg(const XrQuaternionf& q, float& outYawDeg, float& outPitchDeg);
    static void ComputeHeadDeltaDeg(const XrQuaternionf& prevQ, const XrQuaternionf& currQ,
                                    float& outDeltaYawDeg, float& outDeltaPitchDeg);
    static void ApplyRadialDeadzone(float rawX, float rawY, float deadzone, float& outX, float& outY);
    static void TransformStickToHmdForward(float stickX, float stickY,
                                           const StereixPose6DOF& calibratedHeadPose,
                                           float& outX, float& outY);

private:
    XrActionSet m_actionSet = XR_NULL_HANDLE;
    
    // Boolean input actions
    XrAction m_actionMenu = XR_NULL_HANDLE;
    XrAction m_actionA = XR_NULL_HANDLE;
    XrAction m_actionB = XR_NULL_HANDLE;
    XrAction m_actionX = XR_NULL_HANDLE;
    XrAction m_actionY = XR_NULL_HANDLE;
    
    XrAction m_actionThumbstickClickLeft = XR_NULL_HANDLE;
    XrAction m_actionThumbstickClickRight = XR_NULL_HANDLE;
    
    // Float input actions (Triggers & Grips)
    XrAction m_actionTriggerLeft = XR_NULL_HANDLE;
    XrAction m_actionTriggerRight = XR_NULL_HANDLE;
    
    XrAction m_actionGripLeft = XR_NULL_HANDLE;
    XrAction m_actionGripRight = XR_NULL_HANDLE;
    
    // Vector2 input actions (Thumbsticks)
    XrAction m_actionThumbstickLeft = XR_NULL_HANDLE;
    XrAction m_actionThumbstickRight = XR_NULL_HANDLE;
    
    // Pose actions for 6DOF hand controller grip & aim tracking
    XrAction m_actionGripPoseLeft = XR_NULL_HANDLE;
    XrAction m_actionGripPoseRight = XR_NULL_HANDLE;
    XrAction m_actionAimPoseLeft = XR_NULL_HANDLE;
    XrAction m_actionAimPoseRight = XR_NULL_HANDLE;
    
    // P0.1: Haptic output actions for two-way rumble
    XrAction m_actionHapticLeft = XR_NULL_HANDLE;
    XrAction m_actionHapticRight = XR_NULL_HANDLE;
    
    // Controller action spaces
    XrSpace m_leftGripSpace = XR_NULL_HANDLE;
    XrSpace m_rightGripSpace = XR_NULL_HANDLE;
    XrSpace m_leftAimSpace = XR_NULL_HANDLE;
    XrSpace m_rightAimSpace = XR_NULL_HANDLE;

    XrPath m_leftHandPath = XR_NULL_PATH;
    XrPath m_rightHandPath = XR_NULL_PATH;
    std::string m_activeInteractionProfile = "Unbound";
    bool m_loggedInteractionProfile = false;
    bool m_vrHudToggleRequested = false;
    bool m_prevHudChordHeld = false;

    // P0.1: Haptic feedback helper
    void ApplyHaptics(XrSession session, float leftAmplitude, float rightAmplitude);
    void ApplyRightHapticClick(XrSession session, float amplitude, int64_t durationNs);

    // P0.1: D-Pad emulation & persistent VR Touch gamepad state
    bool m_leftStickClickHeld = false;
    bool m_menuLeftMouseHeld = false;
    bool m_vrControllersLatched = false;
    bool m_anyHandTracked = false;
    DWORD m_xinputPacketNumber = 1;
    XINPUT_GAMEPAD m_prevEmulatedGamepad = {};
    int  m_snapTurnDeg = 0; // [F9] cycle: 0 (Smooth) -> 30 -> 45 deg
    bool m_f9WasDown = false;
    bool m_snapTurnLatched = false;

    // Head-tracking orientation delta state
    XrPosef m_prevHeadPose = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    bool m_hasPrevHeadPose = false;

    std::atomic<float> m_handTrigger[2]{{0.0f}, {0.0f}};
    std::atomic<float> m_handGrip[2]{{0.0f}, {0.0f}};
    std::atomic<float> m_handThumb[2]{{0.0f}, {0.0f}};

    openxr::OpenXRHandTracker m_handTracker;
    mutable std::mutex m_trackedHandsMutex;
    StereixTrackedHandSnapshot m_latestTrackedHands[2]{};
};

} // namespace vrinject
