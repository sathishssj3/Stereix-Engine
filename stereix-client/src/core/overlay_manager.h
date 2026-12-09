#pragma once

#include <windows.h>
#include <xinput.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace vrinject {

struct EyeStereoCalibration {
    bool valid = false;
    std::array<float, 4> leftFovTan{ -1.0f, 1.0f, -1.0f, 1.0f };
    std::array<float, 4> rightFovTan{ -1.0f, 1.0f, -1.0f, 1.0f };
    float ipdMeters = 0.064f;
};

class OverlayManager {
public:
    static OverlayManager& GetInstance() {
        static OverlayManager instance;
        return instance;
    }

    void Initialize(HWND hwnd);
    void Render();
    
    bool IsOverlayVisible() const { return m_isVisible.load(std::memory_order_acquire); }
    void ToggleOverlay() {
        std::lock_guard<std::mutex> lock(m_inputMutex);
        const bool next = !m_isVisible.load(std::memory_order_acquire);
        m_isVisible.store(next, std::memory_order_release);
    }
    void SetOverlayVisible(bool visible) {
        std::lock_guard<std::mutex> lock(m_inputMutex);
        m_isVisible.store(visible, std::memory_order_release);
    }
    void ToggleOverlayFromGamepadChord(const char* source);

    // Direct 3D VR controller pointer & trigger delivery (thread-safe across render & OpenXR threads)
    void SetExternalPointerPosition(bool pointerInBounds, bool aimMoved, float normU, float normV);
    void SetExternalTriggerState(bool triggerHeld);

    // Polls physical XInput + DualSense/DirectInput HID controllers globally (including L3+R3 toggle)
    void PollHardwareToggleAndNavigation();

    // Pure conversion from WinMM JOYINFOEX + vendor ID (including Sony 0x054C DualSense/DS4) to XINPUT_GAMEPAD
    static bool ConvertJoyInfoToXInputGamepad(
        uint16_t vendorId,
        uint32_t dwButtons,
        uint32_t dwPOV,
        uint32_t dwXpos,
        uint32_t dwYpos,
        uint32_t xMin,
        uint32_t xMax,
        uint32_t yMin,
        uint32_t yMax,
        XINPUT_GAMEPAD& outPad,
        bool& outToggleChordHeld);

    // Override ImGui DisplaySize when rendering into a dedicated OpenXR HUD quad swapchain
    void SetRenderTargetSize(float width, float height) { m_overrideWidth = width; m_overrideHeight = height; }
    void ClearRenderTargetSize() { m_overrideWidth = 0.0f; m_overrideHeight = 0.0f; }

    // Calibrates per-eye OpenXR asymmetric frustum convergence so in-headset ImGui overlays fuse cleanly at comfortable depth.
    void SetEyeStereoCalibration(const float leftFovTan[4], const float rightFovTan[4], float ipdMeters);
    void SetEyeStereoCalibrationRadians(
        float leftAngleLeft, float leftAngleRight, float leftAngleDown, float leftAngleUp,
        float rightAngleLeft, float rightAngleRight, float rightAngleDown, float rightAngleUp,
        float ipdMeters);
    void GetEyeConvergenceOffsetPixels(int eyeIndex, float eyeW, float eyeH, float& outShiftX, float& outShiftY) const;
    static bool ComputeEyeConvergenceShiftPixels(
        int eyeIndex,
        const float fovTan[4],
        float ipdMeters,
        float eyeW,
        float eyeH,
        float virtualDistMeters,
        float& outShiftX,
        float& outShiftY);

    // Feeds physical or virtual gamepad inputs directly into Dear ImGui navigation
    void FeedGamepadInput(const XINPUT_GAMEPAD& pad);

    // Win32 Message Handler for ImGui
    // Returns true if ImGui captured the input, false if it should pass to the game
    bool HandleWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

private:
    OverlayManager() = default;
    ~OverlayManager() = default;

    struct QueuedWinMsg {
        HWND hwnd = nullptr;
        UINT msg = 0;
        WPARAM wParam = 0;
        LPARAM lParam = 0;
    };

    static void MergeGamepadState(XINPUT_GAMEPAD& dst, const XINPUT_GAMEPAD& src);
    bool PollPhysicalGamepads(XINPUT_GAMEPAD& outPad, bool& outToggleChordHeld);
    void ApplyGamepadInputLocked(const XINPUT_GAMEPAD& pad, bool navVisibleLastFrame, bool& outCloseRequested, bool& outHoverClick);

    bool m_initialized = false;
    std::atomic<bool> m_isVisible{false}; // Hide by default so we don't render the uninitialized quad
    HWND m_hwnd = nullptr;
    float m_overrideWidth = 0.0f;
    float m_overrideHeight = 0.0f;
    EyeStereoCalibration m_eyeCalibration;
    mutable std::mutex m_calibMutex;
    mutable std::mutex m_inputMutex;

    // Cross-thread latched inputs (draining cleanly on the ImGui render thread under m_mutex)
    std::vector<QueuedWinMsg> m_queuedWinMsgs;
    bool m_wndMouseDown[3] = { false, false, false };
    bool m_wndMouseTapLatch[3] = { false, false, false };
    float m_wndWheelDelta = 0.0f;

    bool m_extPointerInBounds = false;
    float m_extPointerU = 0.5f;
    float m_extPointerV = 0.5f;
    uint64_t m_extPointerMoveSeq = 0;
    bool m_extTriggerHeld = false;
    bool m_extTriggerTapLatch = false;

    XINPUT_GAMEPAD m_pendingExternalPad{};
    bool m_hasPendingExternalPad = false;
    uint64_t m_pendingExternalPadTickMs = 0;

    XINPUT_GAMEPAD m_cachedHwPad{};
    bool m_hasCachedHwPad = false;
    uint64_t m_cachedHwPadTickMs = 0;
    bool m_lastHwToggleChord = false;
    uint64_t m_lastChordToggleTickMs = 0;

    std::mutex m_mutex;
};

} // namespace vrinject
