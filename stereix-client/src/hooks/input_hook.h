#pragma once

#include <windows.h>
#include <xinput.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>

namespace vrinject {

namespace openxr {
class OpenXRRuntimeManager;
}

class InputHook {
public:
    static InputHook& GetInstance() {
        static InputHook instance;
        return instance;
    }

    bool Initialize();
    void Shutdown();

    // Used by OpenXRManager to update the global emulated state
    void UpdateEmulatedState(const XINPUT_STATE& state);
    void SetVRControllersActive(bool active);
    bool AreVRControllersActive() const { return m_vrControllersActive.load(std::memory_order_acquire); }
    void SetVrMenuPointerActive(bool active) { m_vrMenuPointerActive.store(active, std::memory_order_release); }
    bool IsVrMenuPointerActive() const { return m_vrMenuPointerActive.load(std::memory_order_acquire); }
    bool PollFirstPhysicalXInput(XINPUT_GAMEPAD& outPad);

    // Used by OpenXRManager to inject 1:1 motion aiming
    void InjectAimDelta(float pitchDeg, float yawDeg);
    void ResetAimAccumulator() { m_aimAccumX = 0.0f; m_aimAccumY = 0.0f; }
    // void SetOpenXRManager(OpenXRManager* mgr) { m_openxrManager = mgr; }

    // Start background input capture for Null Driver users
    void StartBackgroundCapture();
    void StopBackgroundCapture();
    void SetTargetHwnd(HWND hwnd);
    HWND GetTargetHwnd() const { return m_targetHwnd.load(std::memory_order_acquire); }
    HWND GetRealForegroundWindow() const;
    bool IsCaptureActive() const { return m_captureActive; }

    // Verifies whether a foreground window belongs to a known VR mirror/compositor process (HIGH-04)
    static bool IsVerifiedVrMirrorProcessName(const wchar_t* processImagePath);
    static bool IsVerifiedVrMirrorWindow(HWND hwnd);
    
    int GetVirtualCursorX() const { return m_virtualCursorX.load(); }
    int GetVirtualCursorY() const { return m_virtualCursorY.load(); }

    // Gamepad vibration feedback for OpenXR haptics
    void SetVibration(float left, float right) {
        m_vibrationLeft.store(left, std::memory_order_relaxed);
        m_vibrationRight.store(right, std::memory_order_relaxed);
        m_vibrationPending.store(true, std::memory_order_release);
    }

    bool ConsumeVibration(float& outLeft, float& outRight) {
        if (!m_vibrationPending.exchange(false, std::memory_order_acq_rel)) {
            return false;
        }
        outLeft = m_vibrationLeft.load(std::memory_order_relaxed);
        outRight = m_vibrationRight.load(std::memory_order_relaxed);
        return true;
    }

    // Physical and gamepad input observation for camera correlation (Option A)
    void RecordPhysicalMouseDelta(int dx, int dy);
    void RecordThumbstickDelta(float rx, float ry);
    void ConsumeAccumulatedInputDeltas(float& outMouseDelta, float& outStickDelta);

    typedef DWORD (WINAPI *XInputGetCapabilities_t)(DWORD, DWORD, XINPUT_CAPABILITIES*);
    DWORD ProcessHookedXInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities, XInputGetCapabilities_t origFn);

private:
    InputHook() = default;
    ~InputHook() = default;

    mutable std::mutex m_emulatedStateMutex;
    XINPUT_STATE m_emulatedState = {};
    bool m_initialized = false;
    bool m_usesRawInput = false;
    std::atomic<bool> m_vrControllersActive{false};
    std::atomic<bool> m_notifiedVrGamepadConnect{false};
    std::atomic<bool> m_vrMenuPointerActive{false};
    float m_aimAccumX = 0.0f;
    float m_aimAccumY = 0.0f;
    // OpenXR vibration haptics

    // Hook definitions
    static DWORD WINAPI HookedXInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState);
    static DWORD WINAPI HookedXInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState);
    static DWORD WINAPI HookedXInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities);
    static DWORD WINAPI HookedXInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration);

    // Trampolines
    typedef DWORD (WINAPI *XInputGetState_t)(DWORD, XINPUT_STATE*);
    typedef DWORD (WINAPI *XInputSetState_t)(DWORD, XINPUT_VIBRATION*);
    DWORD ProcessHookedXInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState, XInputGetState_t origFn, const char* apiLabel);
    
    XInputGetState_t OriginalXInputGetState = nullptr;
    XInputGetState_t OriginalXInputGetStateEx = nullptr;
    XInputGetCapabilities_t OriginalXInputGetCapabilities = nullptr;
    XInputSetState_t OriginalXInputSetState = nullptr;

    // Tracked MinHook targets so Shutdown() removes every detour cleanly (MED-02)
    void* m_targetXInputGetState = nullptr;
    void* m_targetXInputGetStateEx = nullptr;
    void* m_targetXInputGetCapabilities = nullptr;
    void* m_targetXInputSetState = nullptr;
    void* m_targetGetForegroundWindow = nullptr;
    void* m_targetGetActiveWindow = nullptr;
    void* m_targetGetCursorPos = nullptr;
    void* m_targetSetCursor = nullptr;
    void* m_targetGetRawInputData = nullptr;
    void* m_targetWndProc = nullptr;
    bool m_wndProcSubclassed = false;

    // Background Capture Support
    std::thread m_captureThread;
    std::atomic<bool> m_captureRunning{false};
    std::atomic<bool> m_captureActive{false}; // Toggled via F12
    std::atomic<bool> m_captureThreadReady{false};
    std::mutex m_captureMutex;
    std::condition_variable m_captureCv;
    std::atomic<HWND> m_targetHwnd{nullptr};
    HHOOK m_keyboardHook = nullptr;
    HHOOK m_mouseHook = nullptr;

public:
    std::atomic<int> m_mouseDeltaX{0};
    std::atomic<int> m_mouseDeltaY{0};
    std::atomic<int> m_mouseButtonFlags{0};
    std::atomic<int> m_mouseWheel{0};
    std::atomic<int> m_virtualCursorX{0};
    std::atomic<int> m_virtualCursorY{0};
    std::atomic<bool> m_gameCursorVisible{true};

    // Option A: Active memory correlation input accumulators
    std::atomic<int> m_observedPhysicalMouseDeltaX{0};
    std::atomic<int> m_observedPhysicalMouseDeltaY{0};
    std::atomic<int> m_observedThumbDeltaX{0};
    std::atomic<int> m_observedThumbDeltaY{0};

    // OpenXR vibration haptics
    std::atomic<float> m_vibrationLeft{0.0f};
    std::atomic<float> m_vibrationRight{0.0f};
    std::atomic<bool> m_vibrationPending{false};

private:
    void CaptureThreadLoop();
    void FindTargetWindow();
    void ToggleRawInputSink(bool enable);

    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);
};

} // namespace vrinject
