#include "core/overlay_manager.h"
#include "core/logger.h"
#include "core/config_manager.h"
#include "core/subsystem_context.h"
#include "hooks/input_hook.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include <mmsystem.h>
#include <algorithm>
#include <cmath>

// Forward declare Win32 message handler from imgui_impl_win32.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace vrinject {

static void ApplyNexVRTheme(ImGuiStyle& style, ImGuiIO& io) {
    // 1. Font scaling for VR headsets - crisp, sharp, large and legible
    io.FontGlobalScale = 1.35f;

    // 2. Geometry & Spacing
    style.WindowRounding = 12.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.TabRounding = 8.0f;

    style.WindowBorderSize = 1.5f;
    style.FrameBorderSize = 0.5f;
    style.PopupBorderSize = 1.0f;

    style.WindowPadding = ImVec2(20.0f, 18.0f);
    style.FramePadding = ImVec2(14.0f, 8.0f);
    style.ItemSpacing = ImVec2(14.0f, 10.0f);
    style.ItemInnerSpacing = ImVec2(10.0f, 8.0f);
    style.ScrollbarSize = 18.0f;
    style.GrabMinSize = 16.0f;

    // 3. Cyber Glassmorphism Palette (Deep space obsidian + Vibrant Electric Cyan)
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text]                  = ImVec4(0.96f, 0.98f, 1.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.55f, 0.64f, 0.76f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.06f, 0.08f, 0.13f, 0.94f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.09f, 0.12f, 0.18f, 0.70f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.08f, 0.10f, 0.16f, 0.96f);
    colors[ImGuiCol_Border]                = ImVec4(0.00f, 0.72f, 0.95f, 0.65f); // Vibrant cyan border
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.12f, 0.16f, 0.24f, 0.85f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.16f, 0.24f, 0.36f, 0.95f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.20f, 0.30f, 0.44f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.08f, 0.11f, 0.18f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.10f, 0.15f, 0.25f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.05f, 0.07f, 0.12f, 0.80f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.10f, 0.14f, 0.22f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.06f, 0.08f, 0.12f, 0.60f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.20f, 0.30f, 0.45f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.00f, 0.75f, 1.00f, 0.80f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.00f, 0.85f, 1.00f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.00f, 0.85f, 1.00f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.00f, 0.80f, 1.00f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.20f, 0.95f, 1.00f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(0.11f, 0.28f, 0.46f, 0.85f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.15f, 0.40f, 0.68f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.00f, 0.75f, 1.00f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.12f, 0.24f, 0.38f, 0.80f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.16f, 0.34f, 0.54f, 0.90f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.00f, 0.68f, 0.92f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.20f, 0.30f, 0.45f, 0.60f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.00f, 0.75f, 1.00f, 0.78f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.00f, 0.85f, 1.00f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.09f, 0.14f, 0.22f, 0.90f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.16f, 0.34f, 0.54f, 1.00f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.12f, 0.36f, 0.60f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.08f, 0.11f, 0.18f, 0.85f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.10f, 0.22f, 0.38f, 0.90f);
}

void OverlayManager::Initialize(HWND hwnd) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initialized) return;

    m_hwnd = hwnd;
    if (!m_hwnd) m_hwnd = GetActiveWindow();
    if (!m_hwnd) m_hwnd = GetForegroundWindow();
    if (!m_hwnd) {
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid == GetCurrentProcessId() && IsWindowVisible(h)) {
                *reinterpret_cast<HWND*>(lp) = h;
                return FALSE;
            }
            return TRUE;
        }, (LPARAM)&m_hwnd);
    }
    
    // Create ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    
    // Enable Keyboard Controls and Gamepad Controls
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    
    // Apply NexVR futuristic Cyber Glassmorphism theme
    ImGuiStyle& style = ImGui::GetStyle();
    ApplyNexVRTheme(style, io);

    // Initialize Win32 backend
    if (m_hwnd && !ImGui_ImplWin32_Init(m_hwnd)) {
        LOG_ERROR("OverlayManager: ImGui_ImplWin32_Init failed!");
        return;
    }

    m_initialized = true;
    LOG_INFO("OverlayManager: Initialized successfully with HWND %p.", m_hwnd);
}

bool OverlayManager::ComputeEyeConvergenceShiftPixels(
    int eyeIndex,
    const float fovTan[4],
    float ipdMeters,
    float eyeW,
    float eyeH,
    float virtualDistMeters,
    float& outShiftX,
    float& outShiftY)
{
    const float fallbackDir = (eyeIndex == 0) ? 1.0f : -1.0f;
    outShiftX = fallbackDir * 0.022f * eyeW;
    outShiftY = 0.0f;

    if (!fovTan || eyeW <= 0.0f || eyeH <= 0.0f || virtualDistMeters <= 0.25f) {
        return false;
    }

    const float spanX = fovTan[1] - fovTan[0];
    const float spanY = fovTan[3] - fovTan[2];
    if (!std::isfinite(spanX) || !std::isfinite(spanY) || spanX <= 0.05f || spanY <= 0.05f) {
        return false;
    }

    const float clampedIpd = (std::max)(0.045f, (std::min)(0.085f, ipdMeters));
    const float eyeSign = (eyeIndex == 0) ? -1.0f : 1.0f;
    // Project cyclopean straight-ahead virtual menu center (0, 0, -D) into eye-relative frustum UV
    const float tanX = (-eyeSign * 0.5f * clampedIpd) / virtualDistMeters;
    const float uCenter = (std::max)(0.15f, (std::min)(0.85f, (tanX - fovTan[0]) / spanX));
    const float vCenter = (std::max)(0.15f, (std::min)(0.85f, fovTan[3] / spanY));

    outShiftX = (uCenter - 0.5f) * eyeW;
    outShiftY = (vCenter - 0.5f) * eyeH;
    return true;
}

void OverlayManager::SetEyeStereoCalibration(const float leftFovTan[4], const float rightFovTan[4], float ipdMeters) {
    if (!leftFovTan || !rightFovTan) return;
    std::lock_guard<std::mutex> lock(m_calibMutex);
    for (int i = 0; i < 4; ++i) {
        m_eyeCalibration.leftFovTan[i] = leftFovTan[i];
        m_eyeCalibration.rightFovTan[i] = rightFovTan[i];
    }
    m_eyeCalibration.ipdMeters = (std::max)(0.045f, (std::min)(0.085f, ipdMeters));
    m_eyeCalibration.valid = true;
}

void OverlayManager::SetEyeStereoCalibrationRadians(
    float leftAngleLeft, float leftAngleRight, float leftAngleDown, float leftAngleUp,
    float rightAngleLeft, float rightAngleRight, float rightAngleDown, float rightAngleUp,
    float ipdMeters)
{
    const float lTan[4] = {
        std::tan(leftAngleLeft), std::tan(leftAngleRight),
        std::tan(leftAngleDown), std::tan(leftAngleUp)
    };
    const float rTan[4] = {
        std::tan(rightAngleLeft), std::tan(rightAngleRight),
        std::tan(rightAngleDown), std::tan(rightAngleUp)
    };
    SetEyeStereoCalibration(lTan, rTan, ipdMeters);
}

void OverlayManager::GetEyeConvergenceOffsetPixels(
    int eyeIndex, float eyeW, float eyeH, float& outShiftX, float& outShiftY) const
{
    EyeStereoCalibration calib;
    {
        std::lock_guard<std::mutex> lock(m_calibMutex);
        calib = m_eyeCalibration;
    }

    constexpr float kMenuVirtualDistMeters = 1.65f;
    if (!calib.valid) {
        const float fallbackDir = (eyeIndex == 0) ? 1.0f : -1.0f;
        outShiftX = fallbackDir * 0.022f * eyeW;
        outShiftY = 0.0f;
        return;
    }

    const float* fovTan = (eyeIndex == 0) ? calib.leftFovTan.data() : calib.rightFovTan.data();
    ComputeEyeConvergenceShiftPixels(
        eyeIndex, fovTan, calib.ipdMeters, eyeW, eyeH, kMenuVirtualDistMeters, outShiftX, outShiftY);
}

bool OverlayManager::HandleWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!m_initialized || !m_isVisible.load(std::memory_order_acquire)) return false;

    std::lock_guard<std::mutex> lock(m_inputMutex);
    if (!m_isVisible.load(std::memory_order_acquire)) return false;

    // Handle mouse messages via hardware-synchronized eye-scaled coordinates in Render()
    // so asynchronous window-thread WndProc calls never race ImGui or overwrite eye-buffer scale.
    switch (msg) {
        case WM_MOUSEMOVE:
            return true;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            m_wndMouseDown[0] = true;
            m_wndMouseTapLatch[0] = true;
            return true;
        case WM_LBUTTONUP:
            m_wndMouseDown[0] = false;
            return true;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            m_wndMouseDown[1] = true;
            m_wndMouseTapLatch[1] = true;
            return true;
        case WM_RBUTTONUP:
            m_wndMouseDown[1] = false;
            return true;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
            m_wndMouseDown[2] = true;
            m_wndMouseTapLatch[2] = true;
            return true;
        case WM_MBUTTONUP:
            m_wndMouseDown[2] = false;
            return true;
        case WM_MOUSEWHEEL: {
            const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / static_cast<float>(WHEEL_DELTA);
            m_wndWheelDelta += delta;
            return true;
        }
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_CHAR:
        case WM_SETFOCUS:
        case WM_KILLFOCUS: {
            if (m_queuedWinMsgs.size() < 128) {
                m_queuedWinMsgs.push_back(QueuedWinMsg{ hwnd, msg, wParam, lParam });
            }
            if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) {
                // Keep Home/Insert/F11 pass-through responsive if needed by hooks, block game hotkeys while overlay open
                return true;
            }
            return false;
        }
        default:
            break;
    }

    return false;
}

void OverlayManager::ToggleOverlayFromGamepadChord(const char* source) {
    bool nowVisible = false;
    {
        std::lock_guard<std::mutex> lock(m_inputMutex);
        const uint64_t nowMs = GetTickCount64();
        if (nowMs - m_lastChordToggleTickMs < 220ULL) {
            return;
        }
        m_lastChordToggleTickMs = nowMs;
        nowVisible = !m_isVisible.load(std::memory_order_acquire);
        m_isVisible.store(nowVisible, std::memory_order_release);
    }
    LOG_INFO("OverlayManager: In-headset menu toggled via %s (%s)",
             source ? source : "controller",
             nowVisible ? "OPEN" : "CLOSED");
}

void OverlayManager::SetExternalPointerPosition(bool pointerInBounds, bool aimMoved, float normU, float normV) {
    std::lock_guard<std::mutex> lock(m_inputMutex);
    m_extPointerInBounds = pointerInBounds;
    if (pointerInBounds) {
        m_extPointerU = (std::max)(0.0f, (std::min)(1.0f, normU));
        m_extPointerV = (std::max)(0.0f, (std::min)(1.0f, normV));
        if (aimMoved) {
            ++m_extPointerMoveSeq;
        }
    }
}

void OverlayManager::SetExternalTriggerState(bool triggerHeld) {
    std::lock_guard<std::mutex> lock(m_inputMutex);
    if (triggerHeld && !m_extTriggerHeld) {
        m_extTriggerTapLatch = true;
    }
    m_extTriggerHeld = triggerHeld;
}

void OverlayManager::MergeGamepadState(XINPUT_GAMEPAD& dst, const XINPUT_GAMEPAD& src) {
    dst.wButtons |= src.wButtons;
    if (src.bLeftTrigger > dst.bLeftTrigger) dst.bLeftTrigger = src.bLeftTrigger;
    if (src.bRightTrigger > dst.bRightTrigger) dst.bRightTrigger = src.bRightTrigger;
    if (std::abs(static_cast<int>(src.sThumbLX)) > std::abs(static_cast<int>(dst.sThumbLX))) {
        dst.sThumbLX = src.sThumbLX;
    }
    if (std::abs(static_cast<int>(src.sThumbLY)) > std::abs(static_cast<int>(dst.sThumbLY))) {
        dst.sThumbLY = src.sThumbLY;
    }
    if (std::abs(static_cast<int>(src.sThumbRX)) > std::abs(static_cast<int>(dst.sThumbRX))) {
        dst.sThumbRX = src.sThumbRX;
    }
    if (std::abs(static_cast<int>(src.sThumbRY)) > std::abs(static_cast<int>(dst.sThumbRY))) {
        dst.sThumbRY = src.sThumbRY;
    }
}

bool OverlayManager::ConvertJoyInfoToXInputGamepad(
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
    bool& outToggleChordHeld)
{
    outPad = {};
    outToggleChordHeld = false;

    auto scaleAxis = [](uint32_t raw, uint32_t amin, uint32_t amax, bool invertY) -> SHORT {
        if (amax <= amin) return 0;
        const double t = static_cast<double>(raw - amin) / static_cast<double>(amax - amin);
        double norm = invertY ? (1.0 - 2.0 * t) : (2.0 * t - 1.0);
        norm = (std::max)(-1.0, (std::min)(1.0, norm));
        return static_cast<SHORT>(norm * 32767.0);
    };

    outPad.sThumbLX = scaleAxis(dwXpos, xMin, xMax, false);
    outPad.sThumbLY = scaleAxis(dwYpos, yMin, yMax, true);

    if (dwPOV < 36000u) {
        if (dwPOV <= 4500u || dwPOV >= 31500u) outPad.wButtons |= XINPUT_GAMEPAD_DPAD_UP;
        if (dwPOV >= 4500u && dwPOV <= 13500u) outPad.wButtons |= XINPUT_GAMEPAD_DPAD_RIGHT;
        if (dwPOV >= 13500u && dwPOV <= 22500u) outPad.wButtons |= XINPUT_GAMEPAD_DPAD_DOWN;
        if (dwPOV >= 22500u && dwPOV <= 31500u) outPad.wButtons |= XINPUT_GAMEPAD_DPAD_LEFT;
    }

    if (vendorId == 0x054Cu) {
        // Sony DualSense / DualShock 4 Windows HID bit order
        if (dwButtons & 0x0001u) outPad.wButtons |= XINPUT_GAMEPAD_X;              // Square
        if (dwButtons & 0x0002u) outPad.wButtons |= XINPUT_GAMEPAD_A;              // Cross -> Activate/Click
        if (dwButtons & 0x0004u) outPad.wButtons |= XINPUT_GAMEPAD_B;              // Circle -> Cancel/Close
        if (dwButtons & 0x0008u) outPad.wButtons |= XINPUT_GAMEPAD_Y;              // Triangle
        if (dwButtons & 0x0010u) outPad.wButtons |= XINPUT_GAMEPAD_LEFT_SHOULDER;  // L1
        if (dwButtons & 0x0020u) outPad.wButtons |= XINPUT_GAMEPAD_RIGHT_SHOULDER; // R1
        if (dwButtons & 0x0040u) outPad.bLeftTrigger = 255;                        // L2
        if (dwButtons & 0x0080u) outPad.bRightTrigger = 255;                       // R2
        if (dwButtons & 0x0100u) outPad.wButtons |= XINPUT_GAMEPAD_BACK;           // Create/Share
        if (dwButtons & 0x0200u) outPad.wButtons |= XINPUT_GAMEPAD_START;          // Options
        if (dwButtons & 0x0400u) outPad.wButtons |= XINPUT_GAMEPAD_LEFT_THUMB;     // L3
        if (dwButtons & 0x0800u) outPad.wButtons |= XINPUT_GAMEPAD_RIGHT_THUMB;    // R3
    } else {
        // Standard DirectInput / generic HID gamepad mapping
        if (dwButtons & 0x0001u) outPad.wButtons |= XINPUT_GAMEPAD_A;
        if (dwButtons & 0x0002u) outPad.wButtons |= XINPUT_GAMEPAD_B;
        if (dwButtons & 0x0004u) outPad.wButtons |= XINPUT_GAMEPAD_X;
        if (dwButtons & 0x0008u) outPad.wButtons |= XINPUT_GAMEPAD_Y;
        if (dwButtons & 0x0010u) outPad.wButtons |= XINPUT_GAMEPAD_LEFT_SHOULDER;
        if (dwButtons & 0x0020u) outPad.wButtons |= XINPUT_GAMEPAD_RIGHT_SHOULDER;
        if (dwButtons & 0x0040u) outPad.wButtons |= XINPUT_GAMEPAD_BACK;
        if (dwButtons & 0x0080u) outPad.wButtons |= XINPUT_GAMEPAD_START;
        if (dwButtons & 0x0100u) outPad.wButtons |= XINPUT_GAMEPAD_LEFT_THUMB;
        if (dwButtons & 0x0200u) outPad.wButtons |= XINPUT_GAMEPAD_RIGHT_THUMB;
    }

    const bool l3r3 = (outPad.wButtons & (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB)) ==
                      (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB);
    const bool backStart = (outPad.wButtons & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START)) ==
                           (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START);
    outToggleChordHeld = l3r3 || backStart;
    return true;
}

bool OverlayManager::PollPhysicalGamepads(XINPUT_GAMEPAD& outPad, bool& outToggleChordHeld) {
    outPad = {};
    outToggleChordHeld = false;

    XINPUT_GAMEPAD xPad{};
    const bool xConnected = InputHook::GetInstance().PollFirstPhysicalXInput(xPad);
    if (xConnected) {
        MergeGamepadState(outPad, xPad);
        const bool l3r3 = (xPad.wButtons & (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB)) ==
                          (XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB);
        const bool backStart = (xPad.wButtons & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START)) ==
                               (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START);
        if (l3r3 || backStart) {
            outToggleChordHeld = true;
        }
    }

    using PFN_joyGetPosEx = MMRESULT(WINAPI*)(UINT, LPJOYINFOEX);
    using PFN_joyGetDevCapsW = MMRESULT(WINAPI*)(UINT_PTR, LPJOYCAPSW, UINT);
    struct WinmmJoyApi {
        PFN_joyGetPosEx getPosEx = nullptr;
        PFN_joyGetDevCapsW getDevCaps = nullptr;
    };
    static const WinmmJoyApi s_winmm = []() -> WinmmJoyApi {
        WinmmJoyApi api;
        if (HMODULE mod = LoadLibraryW(L"winmm.dll")) {
            api.getPosEx = reinterpret_cast<PFN_joyGetPosEx>(GetProcAddress(mod, "joyGetPosEx"));
            api.getDevCaps = reinterpret_cast<PFN_joyGetDevCapsW>(GetProcAddress(mod, "joyGetDevCapsW"));
        }
        return api;
    }();

    bool hidConnected = false;
    if (s_winmm.getPosEx && s_winmm.getDevCaps) {
        struct JoyCapsCache {
            bool valid = false;
            bool connected = false;
            JOYCAPSW caps{};
        };
        static JoyCapsCache s_caps[4];
        static uint32_t s_scanCounter = 0;
        const bool periodicRescan = ((s_scanCounter++ % 90u) == 0u);

        for (UINT jid = 0; jid < 4; ++jid) {
            if (!s_caps[jid].valid || periodicRescan) {
                JOYCAPSW caps{};
                s_caps[jid].valid = true;
                s_caps[jid].connected = (s_winmm.getDevCaps(jid, &caps, sizeof(caps)) == JOYERR_NOERROR);
                if (s_caps[jid].connected) {
                    s_caps[jid].caps = caps;
                }
            }
            if (!s_caps[jid].connected) continue;

            // Avoid duplicating an Xbox/XInput device when XInput already succeeded unless it's a native Sony DualSense/DS4
            const uint16_t vid = s_caps[jid].caps.wMid;
            if (xConnected && vid != 0x054Cu) continue;

            JOYINFOEX jex{};
            jex.dwSize = sizeof(jex);
            jex.dwFlags = JOY_RETURNBUTTONS | JOY_RETURNPOV | JOY_RETURNX | JOY_RETURNY;
            if (s_winmm.getPosEx(jid, &jex) != JOYERR_NOERROR) {
                s_caps[jid].connected = false;
                continue;
            }

            XINPUT_GAMEPAD hidPad{};
            bool hidToggle = false;
            ConvertJoyInfoToXInputGamepad(
                vid,
                jex.dwButtons,
                jex.dwPOV,
                jex.dwXpos,
                jex.dwYpos,
                s_caps[jid].caps.wXmin,
                s_caps[jid].caps.wXmax,
                s_caps[jid].caps.wYmin,
                s_caps[jid].caps.wYmax,
                hidPad,
                hidToggle);
            MergeGamepadState(outPad, hidPad);
            if (hidToggle) outToggleChordHeld = true;
            hidConnected = true;
        }
    }

    return xConnected || hidConnected;
}

void OverlayManager::PollHardwareToggleAndNavigation() {
    XINPUT_GAMEPAD pad{};
    bool toggleChordHeld = false;
    const bool connected = PollPhysicalGamepads(pad, toggleChordHeld);

    bool prevChord = false;
    {
        std::lock_guard<std::mutex> lock(m_inputMutex);
        prevChord = m_lastHwToggleChord;
        m_lastHwToggleChord = toggleChordHeld;
        if (connected) {
            m_cachedHwPad = pad;
            m_hasCachedHwPad = true;
            m_cachedHwPadTickMs = GetTickCount64();
        } else {
            m_hasCachedHwPad = false;
        }
    }

    if (toggleChordHeld && !prevChord) {
        ToggleOverlayFromGamepadChord("DualSense / Gamepad");
    }
}

void OverlayManager::ApplyGamepadInputLocked(
    const XINPUT_GAMEPAD& pad, bool navVisibleLastFrame, bool& outCloseRequested, bool& outHoverClick)
{
    outCloseRequested = false;
    outHoverClick = false;
    ImGuiIO& io = ImGui::GetIO();

    const bool aDown = (pad.wButtons & XINPUT_GAMEPAD_A) != 0;
    const bool bDown = (pad.wButtons & XINPUT_GAMEPAD_B) != 0;

    io.AddKeyEvent(ImGuiKey_GamepadFaceDown, aDown);
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, bDown);
    io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, (pad.wButtons & XINPUT_GAMEPAD_X) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadFaceUp, (pad.wButtons & XINPUT_GAMEPAD_Y) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadL1, (pad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadR1, (pad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0);

    const SHORT stickDeadzone = 13000;
    const bool stickUp = pad.sThumbLY > stickDeadzone;
    const bool stickDown = pad.sThumbLY < -stickDeadzone;
    const bool stickLeft = pad.sThumbLX < -stickDeadzone;
    const bool stickRight = pad.sThumbLX > stickDeadzone;

    const bool wantUp = ((pad.wButtons & XINPUT_GAMEPAD_DPAD_UP) != 0) || stickUp;
    const bool wantDown = ((pad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0) || stickDown;
    const bool wantLeft = ((pad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) != 0) || stickLeft;
    const bool wantRight = ((pad.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) || stickRight;

    int currentDir = 0;
    if (wantUp) currentDir = 1;
    else if (wantDown) currentDir = 2;
    else if (wantLeft) currentDir = 3;
    else if (wantRight) currentDir = 4;

    static int s_activeDir = 0;
    static auto s_lastStepTime = std::chrono::steady_clock::now();
    static bool s_initialDelayPassed = false;

    auto now = std::chrono::steady_clock::now();
    bool shouldTriggerStep = false;

    if (currentDir != 0) {
        if (currentDir != s_activeDir) {
            s_activeDir = currentDir;
            s_lastStepTime = now;
            s_initialDelayPassed = false;
            shouldTriggerStep = true;
        } else {
            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastStepTime).count();
            if (!s_initialDelayPassed) {
                if (elapsedMs >= 350) {
                    s_initialDelayPassed = true;
                    s_lastStepTime = now;
                    shouldTriggerStep = true;
                }
            } else if (elapsedMs >= 120) {
                s_lastStepTime = now;
                shouldTriggerStep = true;
            }
        }
    } else {
        s_activeDir = 0;
        s_initialDelayPassed = false;
    }

    io.AddKeyEvent(ImGuiKey_GamepadDpadUp, shouldTriggerStep && (s_activeDir == 1));
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown, shouldTriggerStep && (s_activeDir == 2));
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, shouldTriggerStep && (s_activeDir == 3));
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, shouldTriggerStep && (s_activeDir == 4));

    const float lx = static_cast<float>(pad.sThumbLX) / 32768.0f;
    const float ly = static_cast<float>(pad.sThumbLY) / 32768.0f;
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft, lx < -0.2f, lx < -0.2f ? -lx : 0.0f);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight, lx > 0.2f, lx > 0.2f ? lx : 0.0f);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp, ly > 0.2f, ly > 0.2f ? ly : 0.0f);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown, ly < -0.2f, ly < -0.2f ? -ly : 0.0f);

    // If user aims with cursor (no active gamepad Nav highlight yet) and presses Cross / A, pulse cursor click
    static bool s_lastA = false;
    if (aDown && !s_lastA && !navVisibleLastFrame && currentDir == 0) {
        outHoverClick = true;
    }
    s_lastA = aDown;

    static bool s_lastB = false;
    if (bDown && !s_lastB) {
        outCloseRequested = true;
    }
    s_lastB = bDown;
}

void OverlayManager::FeedGamepadInput(const XINPUT_GAMEPAD& pad) {
    if (!m_initialized) return;
    std::lock_guard<std::mutex> lock(m_inputMutex);
    if (m_hasPendingExternalPad && (GetTickCount64() - m_pendingExternalPadTickMs) <= 40ULL) {
        MergeGamepadState(m_pendingExternalPad, pad);
    } else {
        m_pendingExternalPad = pad;
    }
    m_hasPendingExternalPad = true;
    m_pendingExternalPadTickMs = GetTickCount64();
}

void OverlayManager::Render() {
    if (!m_initialized) return;

    std::lock_guard<std::mutex> renderLock(m_mutex);

    // 1. Set exact DisplaySize BEFORE ImGui::NewFrame() (setting it after NewFrame breaks hit-testing & clipping!)
    ImGuiIO& io = ImGui::GetIO();
    RECT clientRect = {};
    if (m_overrideWidth > 0.0f && m_overrideHeight > 0.0f) {
        io.DisplaySize = ImVec2(m_overrideWidth, m_overrideHeight);
    } else if (m_hwnd && GetClientRect(m_hwnd, &clientRect) && (clientRect.right > clientRect.left)) {
        io.DisplaySize = ImVec2(static_cast<float>(clientRect.right - clientRect.left),
                                static_cast<float>(clientRect.bottom - clientRect.top));
    } else if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f) {
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
    }

    // Drain cross-thread latched WndProc, VR laser pointer/trigger, and gamepad inputs atomically
    std::vector<QueuedWinMsg> queuedMsgs;
    bool wndDown[3] = { false, false, false };
    bool wndTapLatch[3] = { false, false, false };
    float wndWheelDelta = 0.0f;
    bool extPointerInBounds = false;
    float extPointerU = 0.5f;
    float extPointerV = 0.5f;
    uint64_t extPointerMoveSeq = 0;
    bool extTriggerHeld = false;
    bool extTriggerTapLatch = false;
    XINPUT_GAMEPAD extPad{};
    bool hasExtPad = false;
    uint64_t extPadTickMs = 0;
    XINPUT_GAMEPAD cachedHwPad{};
    bool hasCachedHwPad = false;
    uint64_t cachedHwPadTickMs = 0;
    bool visible = m_isVisible.load(std::memory_order_acquire);

    {
        std::lock_guard<std::mutex> lock(m_inputMutex);
        queuedMsgs.swap(m_queuedWinMsgs);
        for (int b = 0; b < 3; ++b) {
            wndDown[b] = m_wndMouseDown[b];
            wndTapLatch[b] = m_wndMouseTapLatch[b];
            m_wndMouseTapLatch[b] = false;
        }
        wndWheelDelta = m_wndWheelDelta;
        m_wndWheelDelta = 0.0f;

        extPointerInBounds = m_extPointerInBounds;
        extPointerU = m_extPointerU;
        extPointerV = m_extPointerV;
        extPointerMoveSeq = m_extPointerMoveSeq;
        extTriggerHeld = m_extTriggerHeld;
        extTriggerTapLatch = m_extTriggerTapLatch;
        m_extTriggerTapLatch = false;

        extPad = m_pendingExternalPad;
        hasExtPad = m_hasPendingExternalPad;
        extPadTickMs = m_pendingExternalPadTickMs;
        m_hasPendingExternalPad = false;

        cachedHwPad = m_cachedHwPad;
        hasCachedHwPad = m_hasCachedHwPad;
        cachedHwPadTickMs = m_cachedHwPadTickMs;

        if (!visible) {
            for (int b = 0; b < 3; ++b) m_wndMouseDown[b] = false;
            m_extTriggerHeld = false;
        }
    }

    // 2. Hardware-polled mouse + VR laser + DualSense/XInput + keyboard input BEFORE ImGui::NewFrame() (BUG-34):
    static bool s_wasVisible = false;
    static bool s_prevMouseDown[3] = { false, false, false };
    static bool s_pendingAutoReleaseMouse[3] = { false, false, false };
    static bool s_prevNavKeys[8] = {};
    static bool s_anyItemActiveLastFrame = false;
    static bool s_navVisibleLastFrame = false;
    static POINT s_lastOsMousePt = { 0, 0 };
    static bool s_hasLastOsMousePt = false;
    static bool s_useExternalPointerPos = false;
    static uint64_t s_lastConsumedExtSeq = 0;

    const int vks[3] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON };
    const bool justOpened = visible && !s_wasVisible;

    if (visible) {
        if (justOpened) {
            // Drain stale pre-open async transition bits so opening the menu cannot ghost-click
            for (int b = 0; b < 3; ++b) {
                (void)GetAsyncKeyState(vks[b]);
                s_pendingAutoReleaseMouse[b] = false;
                wndTapLatch[b] = false;
            }
            extTriggerTapLatch = false;
            s_hasLastOsMousePt = false;
            s_useExternalPointerPos = false;
            s_lastConsumedExtSeq = extPointerMoveSeq;
            s_anyItemActiveLastFrame = false;
            s_navVisibleLastFrame = false;
        }

        // Replay keyboard & focus events safely on the render thread
        for (const auto& wm : queuedMsgs) {
            ImGui_ImplWin32_WndProcHandler(wm.hwnd, wm.msg, wm.wParam, wm.lParam);
        }

        // Arbitrate cleanly between OS Mouse / SteamVR View cursor and live VR Laser pointer
        bool haveOsCursor = false;
        float osU = 0.5f, osV = 0.5f;
        bool osMouseMoved = false;
        POINT pt = {};
        if (GetCursorPos(&pt)) {
            if (!s_hasLastOsMousePt || std::abs(pt.x - s_lastOsMousePt.x) + std::abs(pt.y - s_lastOsMousePt.y) > 2) {
                osMouseMoved = s_hasLastOsMousePt;
                s_lastOsMousePt = pt;
                s_hasLastOsMousePt = true;
            }

            HWND realFg = InputHook::GetInstance().GetRealForegroundWindow();
            HWND mapHwnd = m_hwnd;
            bool foldSideBySide = false;
            if (realFg && realFg != m_hwnd && InputHook::IsVerifiedVrMirrorWindow(realFg)) {
                mapHwnd = realFg;
                RECT fgRect = {};
                if (GetClientRect(realFg, &fgRect) && (fgRect.bottom > fgRect.top)) {
                    float fgAspect = static_cast<float>(fgRect.right - fgRect.left) /
                                     static_cast<float>(fgRect.bottom - fgRect.top);
                    foldSideBySide = (fgAspect > 1.55f); // SteamVR "Both Eyes" side-by-side VR View
                }
            }

            if (mapHwnd && GetClientRect(mapHwnd, &clientRect) &&
                (clientRect.right > clientRect.left) && (clientRect.bottom > clientRect.top)) {
                POINT clientPt = pt;
                ScreenToClient(mapHwnd, &clientPt);
                float u = static_cast<float>(clientPt.x) / static_cast<float>(clientRect.right - clientRect.left);
                float v = static_cast<float>(clientPt.y) / static_cast<float>(clientRect.bottom - clientRect.top);
                if (foldSideBySide) {
                    u = (u >= 0.5f) ? ((u - 0.5f) * 2.0f) : (u * 2.0f);
                }
                osU = (std::max)(0.0f, (std::min)(1.0f, u));
                osV = (std::max)(0.0f, (std::min)(1.0f, v));
                haveOsCursor = true;
            }
        }

        if (osMouseMoved || wndDown[0] || wndTapLatch[0] || ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0)) {
            s_useExternalPointerPos = false;
        } else if (extPointerInBounds && (extPointerMoveSeq != s_lastConsumedExtSeq || extTriggerHeld || extTriggerTapLatch)) {
            s_useExternalPointerPos = true;
            s_lastConsumedExtSeq = extPointerMoveSeq;
        }

        // Always emit MousePos BEFORE MouseButton so ImGui's ConfigInputTrickleEventQueue never splits hover from click
        if (s_useExternalPointerPos && extPointerInBounds) {
            io.AddMousePosEvent(extPointerU * io.DisplaySize.x, extPointerV * io.DisplaySize.y);
        } else if (haveOsCursor) {
            io.AddMousePosEvent(osU * io.DisplaySize.x, osV * io.DisplaySize.y);
        }

        if (std::fabs(wndWheelDelta) > 0.001f) {
            io.AddMouseWheelEvent(0.0f, wndWheelDelta);
        }

        // Merge live VR controller + XInput + DualSense/DirectInput HID pad navigation
        const uint64_t nowTickMs = GetTickCount64();
        XINPUT_GAMEPAD activePad{};
        bool haveGamepad = false;
        if (hasExtPad && (nowTickMs - extPadTickMs) <= 250ULL) {
            MergeGamepadState(activePad, extPad);
            haveGamepad = true;
        }
        if (hasCachedHwPad && (nowTickMs - cachedHwPadTickMs) <= 250ULL) {
            MergeGamepadState(activePad, cachedHwPad);
            haveGamepad = true;
        } else {
            XINPUT_GAMEPAD fallbackHwPad{};
            bool unusedChord = false;
            if (PollPhysicalGamepads(fallbackHwPad, unusedChord)) {
                MergeGamepadState(activePad, fallbackHwPad);
                haveGamepad = true;
            }
        }

        bool padCloseRequested = false;
        bool padHoverClick = false;
        if (haveGamepad) {
            ApplyGamepadInputLocked(activePad, s_navVisibleLastFrame, padCloseRequested, padHoverClick);
        }

        for (int b = 0; b < 3; ++b) {
            const SHORT asyncState = GetAsyncKeyState(vks[b]);
            const bool hwHeld = (asyncState & 0x8000) != 0;
            const bool hwEdge = (asyncState & 0x0001) != 0;
            const bool heldNow = hwHeld || wndDown[b] || (b == 0 && extTriggerHeld);
            const bool tappedNow = hwEdge || wndTapLatch[b] || (b == 0 && (extTriggerTapLatch || padHoverClick));

            bool down = false;
            if (!justOpened) {
                if (heldNow) {
                    down = true;
                    s_pendingAutoReleaseMouse[b] = false;
                } else if (tappedNow && !s_prevMouseDown[b]) {
                    // Preserve sub-frame fast clicks as 1 full frame held down, auto-released next frame
                    down = true;
                    s_pendingAutoReleaseMouse[b] = true;
                } else {
                    down = false;
                    s_pendingAutoReleaseMouse[b] = false;
                }
            }
            if (down != s_prevMouseDown[b] || !s_wasVisible) {
                io.AddMouseButtonEvent(b, down);
                s_prevMouseDown[b] = down;
            }
        }

        // Poll keyboard navigation keys so arrow keys / Enter / Space / Tab / Esc always work
        struct NavKeyMap { int vk; ImGuiKey key; };
        static constexpr NavKeyMap kNavKeys[8] = {
            { VK_UP, ImGuiKey_UpArrow },
            { VK_DOWN, ImGuiKey_DownArrow },
            { VK_LEFT, ImGuiKey_LeftArrow },
            { VK_RIGHT, ImGuiKey_RightArrow },
            { VK_RETURN, ImGuiKey_Enter },
            { VK_SPACE, ImGuiKey_Space },
            { VK_TAB, ImGuiKey_Tab },
            { VK_ESCAPE, ImGuiKey_Escape }
        };
        for (int k = 0; k < 8; ++k) {
            bool down = (GetAsyncKeyState(kNavKeys[k].vk) & 0x8000) != 0;
            if (down != s_prevNavKeys[k]) {
                io.AddKeyEvent(kNavKeys[k].key, down);
                s_prevNavKeys[k] = down;
            }
        }

        if (padCloseRequested && !s_anyItemActiveLastFrame) {
            visible = false;
            m_isVisible.store(false, std::memory_order_release);
        }
    } else if (s_wasVisible) {
        for (int b = 0; b < 3; ++b) {
            (void)GetAsyncKeyState(vks[b]);
            s_pendingAutoReleaseMouse[b] = false;
            if (s_prevMouseDown[b]) {
                io.AddMouseButtonEvent(b, false);
                s_prevMouseDown[b] = false;
            }
        }
        for (int k = 0; k < 8; ++k) {
            if (s_prevNavKeys[k]) {
                s_prevNavKeys[k] = false;
            }
        }
        s_anyItemActiveLastFrame = false;
        s_navVisibleLastFrame = false;
    } else {
        // Keep async transition bit drained while overlay stays closed
        for (int b = 0; b < 3; ++b) {
            (void)GetAsyncKeyState(vks[b]);
        }
    }
    s_wasVisible = visible;

    io.MouseDrawCursor = visible;

    // Start Dear ImGui frame AFTER DisplaySize & input events are populated!
    ImGui::NewFrame();

    if (!visible) {
        ImGui::EndFrame();
        return;
    }

    auto cfgManager = SubsystemContext::Get().GetConfig();
    if (!cfgManager) {
        ImGui::EndFrame();
        return;
    }
    auto& cfg = cfgManager->GetConfigMutable();

    // Keep dashboard comfortably within asymmetric canted eye bounds without clipping on nasal edge
    const float maxSafeW = (io.DisplaySize.x >= 800.0f) ? (io.DisplaySize.x * 0.68f) : (io.DisplaySize.x - 40.0f);
    const float maxSafeH = (io.DisplaySize.y >= 600.0f) ? (io.DisplaySize.y * 0.72f) : (io.DisplaySize.y - 40.0f);
    const float winW = (std::min)(940.0f, (std::max)(480.0f, maxSafeW));
    const float winH = (std::min)(760.0f, (std::max)(420.0f, maxSafeH));
    float posX = (io.DisplaySize.x - winW) * 0.5f;
    float posY = (io.DisplaySize.y - winH) * 0.5f;
    if (posX < 10.0f) posX = 10.0f;
    if (posY < 10.0f) posY = 10.0f;

    ImGui::SetNextWindowPos(ImVec2(posX, posY), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(winW, winH), ImGuiCond_Always);
    if (justOpened) {
        ImGui::SetNextWindowFocus();
    }

    ImGuiWindowFlags winFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;

    bool open = true;
    if (ImGui::Begin("Stereix Engine  |  In-Headset VR Dashboard", &open, winFlags)) {
        auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();
        const VrTelemetrySnapshot tel = vrOrch ? vrOrch->GetTelemetrySnapshot() : VrTelemetrySnapshot{};

        // Top status badge (truthful active tier & runtime)
        ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Stereix Engine");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f), "  |  %s", VrSessionOrchestrator::StereoTierName(tel.activeStereoTier));
        ImGui::SameLine();
        ImGui::TextDisabled("  |  Close: B / L3+R3 / HOME");
        if (tel.dlssFrameGenWarning) {
            ImGui::TextColored(ImVec4(1.00f, 0.65f, 0.15f, 1.0f),
                "WARNING: DLSS Frame Generation detected — disable Frame Gen in-game for stable VR pacing.");
        }

        ImGui::Spacing();

        // Scrollable body region so the bottom action bar is ALWAYS pinned and never clipped!
        if (ImGui::BeginChild("StereixTabBody", ImVec2(0.0f, -68.0f), false)) {
        if (ImGui::BeginTabBar("NexVRMainTabs")) {
            // TAB 1: Launcher VR Settings (Bidirectionally synced with vrinject.json)
            if (ImGui::BeginTabItem(" VR Settings ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Display & Graphics");
                ImGui::Separator();

                // 1. Match Headset Resolution
                bool useRecRes = cfg.useRecommendedResolution;
                if (ImGui::Checkbox("Match Headset Resolution (Recommended)", &useRecRes)) {
                    cfg.useRecommendedResolution = useRecRes;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Automatically render at your VR headset's native panel resolution for maximum clarity.");

                ImGui::Spacing();

                // 2. Color & Gamma Correction
                bool srgb = cfg.srgbCorrection;
                if (ImGui::Checkbox("Color & Gamma Correction (sRGB)", &srgb)) {
                    cfg.srgbCorrection = srgb;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Apply sRGB gamma correction for accurate colors in SDR games.");

                ImGui::Spacing();

                // 3. Depth Smoothing & ASW
                bool depthSub = cfg.depthSubmission;
                if (ImGui::Checkbox("Depth Smoothing (OpenXR Depth Submission)", &depthSub)) {
                    cfg.depthSubmission = depthSub;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Enable OpenXR depth submission for headset reprojection and ASW motion smoothing.");

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Controls & Motion");
                ImGui::Separator();

                // 4. Head Tracking Sensitivity
                float sens = cfg.motionAimSensitivity;
                ImGui::Text("Head Tracking Sensitivity: %.1fx", sens);
                if (ImGui::SliderFloat("##motionAimSens", &sens, 0.1f, 5.0f, "%.1fx")) {
                    cfg.motionAimSensitivity = sens;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##sensDefault")) {
                    cfg.motionAimSensitivity = 1.0f;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("1.5x##sensMed")) {
                    cfg.motionAimSensitivity = 1.5f;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("2.0x##sensFast")) {
                    cfg.motionAimSensitivity = 2.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Multiplier for VR head tracking to in-game camera movement.");

                ImGui::Spacing();

                // 5. Direct Input Mode
                bool rawInp = cfg.rawInputMode;
                if (ImGui::Checkbox("Direct Input Mode (Raw Input)", &rawInp)) {
                    cfg.rawInputMode = rawInp;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Bypass Windows mouse acceleration for 1:1 camera responsiveness.");

                ImGui::Spacing();

                // 6. Auto-Start in VR
                bool autoInj = cfg.autoInjectOnLaunch;
                if (ImGui::Checkbox("Auto-Start in VR", &autoInj)) {
                    cfg.autoInjectOnLaunch = autoInj;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Automatically launch VR injection when starting the game from your launcher.");

                ImGui::EndTabItem();
            }

            // TAB 2: 3D Depth & Comfort
            if (ImGui::BeginTabItem(" 3D Depth ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Stereoscopic Depth Controls");
                ImGui::Separator();

                // 1. 3D Pop-out / Depth
                float ipdMm = cfg.ipd * 1000.0f;
                ImGui::Text("3D Depth Separation: %.1f mm", ipdMm);
                if (ImGui::SliderFloat("##ipd", &ipdMm, 45.0f, 85.0f, "%.1f mm")) {
                    cfg.ipd = ipdMm / 1000.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Controls how intense the 3D effect is. Lower = subtle & relaxing, Higher = deeper 3D pop-out.");

                ImGui::Spacing();

                // 2. Character & World Scale
                float worldScale = cfg.vrScaleFactor;
                ImGui::Text("World & Character Scale: %.0f", worldScale);
                if (ImGui::SliderFloat("##worldscale", &worldScale, 30.0f, 250.0f, "%.0f units")) {
                    cfg.vrScaleFactor = worldScale;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("Default Size")) {
                    cfg.vrScaleFactor = 100.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Adjust if characters or castle hallways look too giant or too miniature.");

                ImGui::Spacing();

                // 3. Eye Comfort Distance
                float conv = cfg.convergence;
                ImGui::Text("Zero-Parallax Focus Distance: %.1f meters", conv);
                if (ImGui::SliderFloat("##conv", &conv, 1.0f, 30.0f, "%.1f m")) {
                    cfg.convergence = conv;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Distance in front of you where objects appear at natural resting depth.");

                ImGui::Spacing();

                // 4. Color & Contrast Calibration
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Display & Lighting Calibration");
                ImGui::Separator();

                // Contrast slider
                float contrastVal = cfg.contrast;
                ImGui::Text("Perceptual Contrast: %.2fx", contrastVal);
                if (ImGui::SliderFloat("##contrast", &contrastVal, 0.70f, 1.60f, "%.2fx")) {
                    cfg.contrast = contrastVal;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("Rich (1.20x)##btnContrastRich")) {
                    cfg.contrast = 1.20f;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##btnContrastReset")) {
                    cfg.contrast = 1.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Calibrates shadow depth and midtone richness to match the desktop monitor without black crush.");

                ImGui::Spacing();

                // Saturation slider
                float satVal = cfg.saturation;
                ImGui::Text("Color Saturation: %.2fx", satVal);
                if (ImGui::SliderFloat("##saturation", &satVal, 0.70f, 1.60f, "%.2fx")) {
                    cfg.saturation = satVal;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("Rich (1.15x)##btnSatRich")) {
                    cfg.saturation = 1.15f;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##btnSatReset")) {
                    cfg.saturation = 1.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Adjusts vibrant game colors using Rec.709 luminance preservation.");

                ImGui::Spacing();

                // Brightness slider
                float brightVal = cfg.brightness;
                ImGui::Text("VR Brightness: %.2fx", brightVal);
                if (ImGui::SliderFloat("##brightness", &brightVal, 0.70f, 1.40f, "%.2fx")) {
                    cfg.brightness = brightVal;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##btnBrightReset")) {
                    cfg.brightness = 1.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Scales overall scene brightness in headset.");

                ImGui::Spacing();

                bool srgb = cfg.srgbCorrection;
                if (ImGui::Checkbox("sRGB Display Gamma Calibration", &srgb)) {
                    cfg.srgbCorrection = srgb;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Applies exact 2.2 display gamma cancellation so headset shades and blacks match desktop 1:1.");

                ImGui::EndTabItem();
            }

            // TAB: Comfort & HUD (P0.2 / P1.1 / P1.2 / P2)
            if (ImGui::BeginTabItem(" Comfort & HUD ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Custom VR HUD & Original Game HUD Visibility");
                ImGui::Separator();

                bool showVrHud = cfg.showVrHud;
                if (ImGui::Checkbox("Show Custom VR HUD (Default ON) [F9 / L-Grip+L3]", &showVrHud)) {
                    cfg.showVrHud = showVrHud;
                    cfgManager->Save();
                }
                if (vrOrch) {
                    ImGui::SameLine();
                    if (ImGui::Button(vrOrch->IsVrHudToggleActive() ? "Hide VR HUD Now" : "Show VR HUD Now")) {
                        vrOrch->ToggleVrHud();
                    }
                }

                bool hideOrigHud = cfg.hideOriginalHud;
                if (ImGui::Checkbox("Hide Original PC HUD (Only When Selective Separation Verified)", &hideOrigHud)) {
                    cfg.hideOriginalHud = hideOrigHud;
                    cfgManager->Save();
                }
                if (vrOrch) {
                    ImGui::SameLine();
                    if (ImGui::Button(vrOrch->IsOriginalHudHideRequested() ? "Show Original HUD" : "Hide Original HUD")) {
                        vrOrch->ToggleOriginalHud();
                    }
                    if (!tel.hudSeparationVerified) {
                        ImGui::TextDisabled("Status: Original PC HUD preserved untouched (selective isolation not yet verified for this title).");
                    } else {
                        ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f),
                            "Status: Original PC HUD %s (selective isolation & restoration verified).",
                            tel.originalHudHidden ? "HIDDEN" : "VISIBLE");
                    }
                }

                float hudDeadzone = cfg.hudYawDeadzoneDeg;
                ImGui::Text("HUD Lazy-Follow Deadzone: %.0f deg", hudDeadzone);
                if (ImGui::SliderFloat("##hudDeadzone", &hudDeadzone, 15.0f, 90.0f, "%.0f deg")) {
                    cfg.hudYawDeadzoneDeg = hudDeadzone;
                    cfgManager->Save();
                }
                float hudScaleVal = cfg.hudScale;
                ImGui::Text("VR HUD Scale: %.2fx", hudScaleVal);
                if (ImGui::SliderFloat("##hudScale", &hudScaleVal, 0.65f, 1.35f, "%.2fx")) {
                    cfg.hudScale = hudScaleVal;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    cfgManager->Save();
                }

                float hudOpacityVal = cfg.hudOpacity;
                ImGui::Text("VR HUD Opacity: %.0f%%", hudOpacityVal * 100.0f);
                if (ImGui::SliderFloat("##hudOpacity", &hudOpacityVal, 0.25f, 1.0f, "%.2f")) {
                    cfg.hudOpacity = hudOpacityVal;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    cfgManager->Save();
                }

                float panBiasPct = cfg.horizontalPanBias * 100.0f;
                ImGui::Text("Character Framing Pan: %+.1f%%", panBiasPct);
                if (ImGui::SliderFloat("##panBias", &panBiasPct, -15.0f, 15.0f, "%+.1f%%")) {
                    cfg.horizontalPanBias = panBiasPct * 0.01f;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("Center 0%##btnPanZero")) {
                    cfg.horizontalPanBias = 0.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Centers over-the-shoulder characters in Full-FOV VR; set 0%% for First-Person view.");

                if (vrOrch) {
                    const auto fppTel = vrOrch->GetTelemetrySnapshot();
                    const auto fppPrereqs = vrOrch->GetFppViewmodelPrereqStatus();
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.25f, 1.0f), "First-Person VR & Katana Viewmodel");
                    if (ImGui::Button("Cycle FPP Camera [F5]")) {
                        const_cast<VrSessionOrchestrator*>(vrOrch)->CycleFirstPersonCamera();
                    }
                    ImGui::SameLine();
                    ImGui::Text("Requested: %s | Effective: %s",
                                DataSpaceCameraAdapter::PresetName(fppTel.requestedFppPreset),
                                DataSpaceCameraAdapter::PresetName(fppTel.effectiveFppPreset));
                    ImGui::Text("FPP Pipeline: %s (%s) | Write Auth: %s",
                                VrSessionOrchestrator::FppCameraStateName(fppTel.fppCameraState),
                                fppTel.fppCameraStateReason.c_str(),
                                fppTel.fppWriteAuthorized ? "YES" : "NO");
                    bool vmOn = vrOrch->IsFppViewmodelEnabled();
                    if (ImGui::Checkbox("Render STEREIX 3D Katana & Hands Viewmodel [F4]", &vmOn)) {
                        const_cast<VrSessionOrchestrator*>(vrOrch)->ToggleFppViewmodel();
                    }
                    ImGui::Text("F4 Viewmodel: %s (%s)",
                                fppPrereqs.allPassed ? "ACTIVE" : "BLOCKED",
                                fppPrereqs.denialReason.c_str());
                    ImGui::TextDisabled("F4 viewmodel stays gated unless profile opt-in, active FPP override, stereo depth/projection, gameplay scene, and unobstructed 3P view hold.");
                }

                bool autoMenu = cfg.autoTheaterMode;
                if (ImGui::Checkbox("Auto Curved Pause & Main Menu Screen [F8 Peek]", &autoMenu)) {
                    cfg.autoTheaterMode = autoMenu;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Automatically zooms out to a curved floating 16:9 screen when menus/cursor open (zero cropped options).");

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Floating Curved HUD");
                ImGui::Separator();

                bool curvedHud = cfg.curvedHud;
                if (ImGui::Checkbox("Enable Curved HUD", &curvedHud)) {
                    cfg.curvedHud = curvedHud;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Wraps flat HUD elements onto a virtual cylinder for comfortable corner viewing.");

                if (cfg.curvedHud) {
                    ImGui::Spacing();
                    float hudDist = cfg.hudDistance;
                    ImGui::Text("HUD Distance: %.1f m", hudDist);
                    if (ImGui::SliderFloat("##hudDist", &hudDist, 0.5f, 5.0f, "%.1f m")) {
                        cfg.hudDistance = hudDist;
                        cfgManager->Save();
                    }

                    float hudCurve = cfg.hudCurvature;
                    ImGui::Text("Curvature: %.2f", hudCurve);
                    if (ImGui::SliderFloat("##hudCurve", &hudCurve, 0.0f, 1.0f, "%.2f")) {
                        cfg.hudCurvature = hudCurve;
                        cfgManager->Save();
                    }
                    ImGui::TextDisabled("0 = flat screen, 1 = half cylinder wrap.");
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Comfort Vignette");
                ImGui::Separator();

                bool vigEn = cfg.comfortVignette;
                if (ImGui::Checkbox("Dynamic Comfort Vignette", &vigEn)) {
                    cfg.comfortVignette = vigEn;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Darkens peripheral vision during fast camera motion to reduce motion sickness.");

                if (cfg.comfortVignette) {
                    ImGui::Spacing();
                    float vigStr = cfg.vignetteStrength;
                    ImGui::Text("Vignette Intensity: %.0f%%", vigStr * 100.0f);
                    if (ImGui::SliderFloat("##vigStr", &vigStr, 0.1f, 1.0f, "%.0f%%")) {
                        cfg.vignetteStrength = vigStr;
                        cfgManager->Save();
                    }

                    float vigOnset = cfg.vignetteOnset;
                    ImGui::Text("Onset Speed: %.0f deg/s", vigOnset);
                    if (ImGui::SliderFloat("##vigOnset", &vigOnset, 10.0f, 120.0f, "%.0f deg/s")) {
                        cfg.vignetteOnset = vigOnset;
                        cfgManager->Save();
                    }
                    ImGui::TextDisabled("Lower = more sensitive, triggers vignette on slower head movements.");
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Virtual Cinema Mode (6DOF)");
                ImGui::Separator();

                bool forceCinema = cfg.forceCinemaMode;
                if (ImGui::Checkbox("Force Virtual Cinema Mode", &forceCinema)) {
                    cfg.forceCinemaMode = forceCinema;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Projects the 2D game onto an anchored 6DOF floating virtual cinema screen.");

                if (ImGui::Button("Recenter Cinema Screen [F12 / Ctrl+Alt+R]")) {
                    auto* fc = SubsystemContext::Get().GetFrameCoordinator();
                    if (fc) {
                        fc->RequestCinemaRecenter();
                    }
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Cutscene Auto-Theater");
                ImGui::Separator();

                bool theater = cfg.cutsceneTheater;
                if (ImGui::Checkbox("Auto-Theater Mode", &theater)) {
                    cfg.cutsceneTheater = theater;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Detects cinematic camera cuts and switches to a floating cinema screen in VR.");

                if (cfg.cutsceneTheater) {
                    ImGui::Spacing();
                    float thDist = cfg.theaterDistance;
                    ImGui::Text("Screen Distance: %.1f m", thDist);
                    if (ImGui::SliderFloat("##thDist", &thDist, 1.0f, 15.0f, "%.1f m")) {
                        cfg.theaterDistance = thDist;
                        cfgManager->Save();
                    }

                    float thThresh = cfg.theaterCutThreshold;
                    ImGui::Text("Cut Sensitivity: %.0f deg/s", thThresh);
                    if (ImGui::SliderFloat("##thThresh", &thThresh, 30.0f, 300.0f, "%.0f deg/s")) {
                        cfg.theaterCutThreshold = thThresh;
                        cfgManager->Save();
                    }
                    ImGui::TextDisabled("Lower = more sensitive cut detection.");
                }

                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Horizon Lock");
                ImGui::Separator();

                bool hLock = cfg.horizonLock;
                if (ImGui::Checkbox("Horizon Lock (Roll Stabilization)", &hLock)) {
                    cfg.horizonLock = hLock;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Prevents the world from tilting when games apply camera roll (explosions, motorcycle lean).");

                if (cfg.horizonLock) {
                    ImGui::Spacing();
                    float hStr = cfg.horizonLockStrength;
                    ImGui::Text("Lock Strength: %.0f%%", hStr * 100.0f);
                    if (ImGui::SliderFloat("##hStr", &hStr, 0.1f, 1.0f, "%.0f%%")) {
                        cfg.horizonLockStrength = hStr;
                        cfgManager->Save();
                    }
                    ImGui::TextDisabled("100%% = fully locked horizon, lower values allow subtle roll.");
                }

                ImGui::EndTabItem();
            }

            // TAB 2: Performance & Graphics
            if (ImGui::BeginTabItem(" Performance ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Resolution & Quality");
                ImGui::Separator();

                static float s_pendingResScale = -1.0f;
                if (s_pendingResScale < 0.0f) s_pendingResScale = cfg.resolutionScale;
                float resScale = s_pendingResScale;
                ImGui::Text("VR Render Sharpness: %.0f%%", resScale * 100.0f);
                ImGui::SliderFloat("##resScale", &resScale, 0.70f, 1.50f, "%.2fx");
                s_pendingResScale = resScale;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    cfg.resolutionScale = s_pendingResScale;
                    cfgManager->Save();
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset 100%")) {
                    s_pendingResScale = 1.0f;
                    cfg.resolutionScale = 1.0f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Adjust render resolution. 100%% is balanced, 120%%+ is ultra sharp on high-end GPUs.");

                ImGui::Spacing();

                bool inpainter = cfg.enableNeuralInpainter;
                if (ImGui::Checkbox("Smart Edge Smoothing (Disocclusion Inpainting)", &inpainter)) {
                    cfg.enableNeuralInpainter = inpainter;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Fills newly revealed background pixels during head movement to eliminate edge shimmering.");

                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Live Headset, Stereo Tier & VRAM Telemetry");
                ImGui::Separator();

                ImGui::Text("OpenXR Runtime: %s  |  Headset: %s", tel.activeOpenXrRuntime.c_str(), tel.activeSystemName.c_str());
                ImGui::Text("Controller Profile: %s", tel.activeInteractionProfile.c_str());
                ImGui::Text("Recommended Eye: %ux%u  |  Active Refresh: %.1f Hz (Target: %d Hz)",
                            tel.recommendedEyeWidth, tel.recommendedEyeHeight, tel.activeRefreshHz, cfg.targetRefreshHz);
                ImGui::Text("Active Stereo Tier: %s", VrSessionOrchestrator::StereoTierName(tel.activeStereoTier));
                ImGui::Text("Camera Control: %s", VrSessionOrchestrator::CameraModeName(tel.activeCameraMode));
                ImGui::Text("FPP Pipeline: %s (%s) | Req: %s -> Eff: %s",
                            VrSessionOrchestrator::FppCameraStateName(tel.fppCameraState),
                            tel.fppCameraStateReason.c_str(),
                            DataSpaceCameraAdapter::PresetName(tel.requestedFppPreset),
                            DataSpaceCameraAdapter::PresetName(tel.effectiveFppPreset));
                ImGui::Text("F4 Viewmodel: %s (%s)",
                            tel.fppViewmodelActive ? "ACTIVE" : "BLOCKED",
                            tel.fppViewmodelDenialReason.c_str());
                ImGui::Text("Dedicated VRAM: %.1f / %.1f MB  |  Shared VRAM: %.1f MB",
                            static_cast<double>(tel.dedicatedVramUsageBytes) / (1024.0 * 1024.0),
                            static_cast<double>(tel.dedicatedVramBudgetBytes) / (1024.0 * 1024.0),
                            static_cast<double>(tel.sharedVramUsageBytes) / (1024.0 * 1024.0));

                float targetMs = (cfg.targetRefreshHz > 0) ? (1000.0f / static_cast<float>(cfg.targetRefreshHz)) : 13.89f;
                float fps = io.Framerate > 0.0f ? io.Framerate : static_cast<float>(cfg.targetRefreshHz);
                float ms = 1000.0f / fps;
                ImGui::TextColored(ImVec4(0.35f, 0.90f, 0.45f, 1.0f),
                    "Framerate: %.1f FPS  |  CPU Frame: %.2f ms  |  GPU Stereo Pass: %.2f ms (Target: %.2f ms)",
                    fps, tel.cpuFrameMs > 0.0f ? tel.cpuFrameMs : ms, tel.gpuStereoPassMs, targetMs);
                ImGui::ProgressBar(ms / targetMs, ImVec2(-1, 24), "Frame Budget");

                ImGui::Spacing();
                ImGui::Text("Target Refresh Rate:");
                ImGui::SameLine();
                if (ImGui::Button("72 Hz (Recommended)")) { cfg.targetRefreshHz = 72; cfgManager->Save(); }
                ImGui::SameLine();
                if (ImGui::Button("80 Hz")) { cfg.targetRefreshHz = 80; cfgManager->Save(); }
                ImGui::SameLine();
                if (ImGui::Button("90 Hz")) { cfg.targetRefreshHz = 90; cfgManager->Save(); }

                ImGui::EndTabItem();
            }

            // TAB 3: Read-Only Live Diagnostics (M4.5)
            if (ImGui::BeginTabItem(" Diagnostics ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Read-Only Stereix Runtime Telemetry (M4.5)");
                ImGui::Separator();

                const double budgetMs = (cfg.targetRefreshHz > 0) ? (1000.0 / static_cast<double>(cfg.targetRefreshHz)) : 13.89;
                const double vramUsedMb = static_cast<double>(tel.dedicatedVramUsageBytes) / (1024.0 * 1024.0);
                const double vramBudMb = static_cast<double>(tel.dedicatedVramBudgetBytes) / (1024.0 * 1024.0);
                const char* vramClassStr = (tel.dedicatedVramBudgetBytes > 0ULL && tel.dedicatedVramBudgetBytes <= (6ULL * 1024ULL * 1024ULL * 1024ULL))
                    ? "Tight (<6 GiB)"
                    : (tel.dedicatedVramBudgetBytes >= (10ULL * 1024ULL * 1024ULL * 1024ULL) ? "High (>=10 GiB)" : "Mid (6-10 GiB)");

                ImGui::Text("OpenXR Runtime : %s | HMD: %s", tel.activeOpenXrRuntime.c_str(), tel.activeSystemName.c_str());
                ImGui::Text("Refresh Target : %.1f Hz active (Target %d Hz | Budget %.2f ms)", tel.activeRefreshHz, cfg.targetRefreshHz, budgetMs);
                ImGui::Text("Frame Timing   : CPU %.2f ms | GPU Stereo %.2f ms | p95 %.2f ms",
                            tel.cpuFrameMs, tel.gpuStereoPassMs, tel.p95FrameMs);
                ImGui::Text("VRAM Usage     : %.1f / %.1f MiB (Shared %.1f MiB | Class: %s)",
                            vramUsedMb, vramBudMb, static_cast<double>(tel.sharedVramUsageBytes) / (1024.0 * 1024.0), vramClassStr);
                ImGui::Text("Stereo Tier    : %s", VrSessionOrchestrator::StereoTierName(tel.activeStereoTier));
                ImGui::Text("Camera Control : %s", VrSessionOrchestrator::CameraModeName(tel.activeCameraMode));
                ImGui::Text("VRS FFR State  : %s | ASW/Warp: %s", tel.vrsMode.c_str(), tel.aswState.c_str());
                ImGui::Text("OpenXR Layers  : Depth=%s | SpaceWarp=%s",
                            tel.depthLayerActive ? "ON" : "OFF",
                            tel.spaceWarpLayerActive ? "ON" : "OFF");
                ImGui::Text("L2 Breaker     : %s (Faults: %u/3)",
                            tel.adapterBreakerState.c_str(),
                            tel.adapterFaultCount);
                ImGui::Text("Build Key      : %s", tel.buildKey.c_str());
                ImGui::EndTabItem();
            }

            // TAB 4: Controls & Help
            if (ImGui::BeginTabItem(" Controls ")) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.00f, 0.85f, 1.00f, 1.0f), "Quick Controls & Shortcuts");
                ImGui::Separator();

                ImGui::BulletText("Gamepad: Click L3 + R3 (both thumbsticks) OR press Back + Start to toggle.");
                ImGui::BulletText("VR Controllers: Click Both Thumbsticks (L3 + R3) OR press Left Menu Button.");
                ImGui::BulletText("Keyboard: Press HOME, INSERT, or F11 to toggle.");
                ImGui::BulletText("Menu Navigation: D-Pad / Left Stick to navigate, A to select/toggle, B to cancel/close.");
                ImGui::BulletText("Mouse: Point and click on sliders or buttons directly.");

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (ImGui::Button("Reset All Settings to Recommended VR Defaults", ImVec2(-1, 42))) {
                    cfg.ipd = 0.064f;
                    cfg.convergence = 10.0f;
                    cfg.vrScaleFactor = 100.0f;
                    cfg.resolutionScale = 1.0f;
                    cfg.contrast = 1.0f;
                    cfg.saturation = 1.0f;
                    cfg.brightness = 1.0f;
                    cfg.srgbCorrection = true;
                    cfg.useRecommendedResolution = true;
                    cfg.depthSubmission = false;
                    cfg.motionAimSensitivity = 1.0f;
                    cfg.rawInputMode = true;
                    cfg.enableNeuralInpainter = true;
                    // P0.2/P1.1/P1.2/P2 defaults
                    cfg.curvedHud = true;
                    cfg.hudDistance = 1.8f;
                    cfg.hudCurvature = 0.35f;
                    cfg.comfortVignette = true;
                    cfg.vignetteStrength = 0.6f;
                    cfg.vignetteOnset = 45.0f;
                    cfg.cutsceneTheater = true;
                    cfg.theaterDistance = 5.0f;
                    cfg.theaterCutThreshold = 120.0f;
                    cfg.horizonLock = false;
                    cfg.horizonLockStrength = 0.85f;
                    cfgManager->Save();
                }
                ImGui::TextDisabled("Restores optimal eye comfort, natural character proportions, and vibrant colors.");

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
        }
        ImGui::EndChild();

        // Bottom Action Bar (Pinned and visible from every tab)
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        float availWidth = ImGui::GetContentRegionAvail().x;
        float btnWidth = (availWidth - 14.0f) * 0.5f;

        // Reset to Defaults Button (Requested by User)
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.35f, 0.18f, 0.22f, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.55f, 0.22f, 0.28f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.70f, 0.25f, 0.32f, 1.00f));

        if (ImGui::Button("  Reset to Recommended Defaults  ", ImVec2(btnWidth, 46))) {
            cfg.ipd = 0.064f;
            cfg.convergence = 10.0f;
            cfg.vrScaleFactor = 100.0f;
            cfg.resolutionScale = 1.0f;
            cfg.contrast = 1.0f;
            cfg.saturation = 1.0f;
            cfg.brightness = 1.0f;
            cfg.srgbCorrection = true;
            cfg.useRecommendedResolution = true;
            cfg.depthSubmission = false;
            cfg.motionAimSensitivity = 1.0f;
            cfg.rawInputMode = true;
            cfg.enableNeuralInpainter = true;
            cfg.curvedHud = true;
            cfg.hudDistance = 1.8f;
            cfg.hudCurvature = 0.35f;
            cfg.comfortVignette = true;
            cfg.vignetteStrength = 0.6f;
            cfg.vignetteOnset = 45.0f;
            cfg.cutsceneTheater = true;
            cfg.theaterDistance = 5.0f;
            cfg.theaterCutThreshold = 120.0f;
            cfg.horizonLock = false;
            cfg.horizonLockStrength = 0.85f;
            cfgManager->Save();
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.05f, 0.45f, 0.75f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.08f, 0.58f, 0.95f, 1.00f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.00f, 0.75f, 1.00f, 1.00f));

        if (ImGui::Button("  Resume Game (B / L3+R3 / HOME)  ", ImVec2(btnWidth, 46))) {
            open = false;
        }

        ImGui::PopStyleColor(3);
    }
    s_anyItemActiveLastFrame = ImGui::IsAnyItemActive();
    s_navVisibleLastFrame = io.NavVisible;
    ImGui::End();
    if (!open) {
        m_isVisible.store(false, std::memory_order_release);
    }

    ImGui::Render();
}

} // namespace vrinject
