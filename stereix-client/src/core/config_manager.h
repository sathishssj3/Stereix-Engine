#pragma once

#include <atomic>
#include <string>
#include <windows.h>

namespace vrinject {

struct VRConfig {
    VRConfig() = default;
    
    float ipd = 0.064f; // Meters
    float convergence = 10.0f; // Focal plane distance
    float resolutionScale = 1.0f;
    bool enableNeuralInpainter = true;
    bool enableImGuiOverlay = true;
    float motionAimSensitivity = 1.0f;
    bool useRecommendedResolution = true;
    bool srgbCorrection = true;
    float contrast = 1.0f;
    float saturation = 1.0f;
    float brightness = 1.0f;
    bool depthSubmission = false;
    bool rawInputMode = true;
    bool autoInjectOnLaunch = false;
    float vrScaleFactor = 100.0f; // Game units per meter (e.g., 100 for UE cm scale, 1 for meters)
    int vrThreadPriority = THREAD_PRIORITY_HIGHEST; // VR render thread priority
    std::string shaderDir = ""; // Custom shader directory (empty = use moduleDir + "\\shaders")
    std::string modelDir = "";  // Custom model directory (empty = use moduleDir + "\\models")
    float depthBufferMaxSizeMultiplier = 16.0f; // Max depth buffer size as multiple of backbuffer (16.0 = 16x supersampling)
    
    // Per-game engine profile overrides (isolates games from global heuristic drift)
    std::string engineType = ""; // Optional override: "UnrealEngine4", "UnrealEngine5", "Unity", "Generic"
    std::string api = "";        // Optional API override: "DX11", "DX12", "Vulkan"
    std::string apiType = "";    // Canonical alias matching engineType naming
    std::string matrixPrecision = "Float32"; // "Float32", "Double64", "Auto"
    bool hasReverseZOverride = false;
    bool reverseZ = true;
    bool hasRowMajorOverride = false;
    bool rowMajorMatrices = true;

    // P0.2: Floating Curved HUD in World Space
    bool curvedHud = true;               // Enable curved HUD reprojection for corner elements
    float hudDistance = 1.8f;             // Virtual HUD distance in meters
    float hudCurvature = 0.35f;           // Cylinder curvature (0 = flat, 1 = half cylinder)

    // P1.1: Cutscene Auto-Theater Mode & Virtual Cinema
    bool cutsceneTheater = false;         // Disabled by default to prevent camera turns from boxing the game
    bool forceCinemaMode = false;         // Force 2D virtual cinema mode always
    float theaterDistance = 2.5f;          // Virtual cinema screen distance in meters
    float theaterCutThreshold = 120.0f;   // Degrees/sec rotational jerk threshold for cut detection

    // P1.2: Dynamic Comfort Vignette
    bool comfortVignette = false;         // Enable dynamic peripheral FOV restriction
    float vignetteStrength = 0.6f;        // Max vignette intensity [0, 1]
    float vignetteOnset = 45.0f;          // Angular velocity (deg/s) where vignette starts

    // P2: 6DOF Camera Decoupling & Horizon Lock
    bool horizonLock = false;             // Lock camera roll to gravity (stabilize horizon)
    float horizonLockStrength = 0.85f;    // Blend factor for roll dampening [0, 1]

    // Milestone 1: Universal VR Foundation controls (synced with Launcher TS)
    std::string stereoModePreference = "Auto"; // "Auto", "NativeDualEye", "AER", "OSR", "DepthReproj", "MonoTheater"
    int targetRefreshHz = 72;                  // Locked stability target (72 / 80 / 90 Hz)
    bool showVrHud = true;                     // Custom VR HUD default ON
    bool hideOriginalHud = true;               // Hide PC HUD ONLY when selective isolation+restore is verified
    float hudScale = 1.0f;                     // Custom VR HUD size multiplier [0.5, 2.0]
    float hudOpacity = 0.92f;                  // Custom VR HUD opacity [0.1, 1.0]
    float hudYawDeadzoneDeg = 18.0f;           // Lazy-follow yaw deadzone cone [8, 90 deg]
    bool autoTheaterMode = true;               // Multi-signal automatic Theater fallback (menus/cutscenes)

    // Universal VR Swapchain / Window / Camera / Sharpness controls (all GPUs & all games)
    uint32_t vrRenderWidth = 0u;               // Optional Layer 1 DXGI swapchain override width (0 = disabled, [640, 4096], align 8)
    uint32_t vrRenderHeight = 0u;              // Optional Layer 1 DXGI swapchain override height (0 = disabled, [640, 4096], align 8)
    bool blockAltEnterFullscreen = true;       // Prevent DXGI Alt+Enter exclusive fullscreen transitions during VR
    float fppHeadBobScale = 0.0f;              // Animated FPP head-bob blend factor [0.0, 1.0] (0 = zero-bob root anchor)
    bool autoDisableHostilePostFx = true;      // Auto-disable MotionBlur / LensDistortion / LensFlare in Layer 2 adapters
    float sharpenStrength = 0.55f;             // Pre-compositor neighborhood-clamped sharpen strength [0.0, 1.0]
    bool enableHandInteraction = false;        // Opt-in tracked-hand object interaction (default OFF)
    bool handInteractionControllerFallback = true; // Preserve controller fallback when hands lose tracking
    bool handInteractionAllowInputActivateFallback = false; // Allow poke/pinch -> Use fallback (never fakes grabs)

    // Category-Aware VR HUD Presentation Controls
    bool fallbackToOriginalHud = false;        // User-selectable original PC HUD fallback
    bool peripheralHudAdaptation = true;       // Category-aware peripheral multi-region stereo adaptation
    float hudVerticalOffset = -0.08f;          // Peripheral HUD vertical offset (m) [-0.5, 0.5]
    float hudHorizontalOffset = 0.0f;          // Peripheral HUD horizontal offset (m) [-0.5, 0.5]
    float hudBrightnessCap = 0.90f;            // Comfort luminance cap in dark scenes [0.5, 1.0]
    float hudFadeInSec = 0.18f;                // Smooth fade-in duration (s) [0.0, 2.0]
    float hudFadeOutSec = 0.35f;               // Smooth fade-out duration (s) [0.0, 3.0]
    bool combatHudEnabled = true;
    bool survivalHudEnabled = true;
    bool currencyHudEnabled = true;
    bool subtitlesEnabled = true;
    float subtitleDistance = 1.65f;            // Subtitle curved panel distance (m) [0.8, 4.0]
    float subtitleScale = 0.88f;               // Subtitle scale [0.4, 1.6]
    float subtitleVerticalOffset = -0.22f;     // Subtitle offset below sightline (m) [-0.55, 0.1]
    float subtitleCurvature = 0.28f;           // Subtitle panel curvature [0.0, 0.45]
    float subtitlePersistenceSec = 0.35f;      // Subtitle hold before fade-out (s) [0.0, 3.0]
    bool objectivesEnabled = true;
    float objectiveDistance = 1.75f;           // Objective panel distance (m) [0.8, 4.0]
    float objectiveScale = 0.84f;              // Objective panel scale [0.4, 1.6]
    float objectiveHorizontalOffset = 0.10f;   // Objective panel horizontal offset (m) [-0.5, 0.5]
    float objectiveVerticalOffset = -0.04f;    // Objective panel vertical offset (m) [-0.45, 0.45]
    float objectivePersistenceSec = 0.80f;     // Objective hold before fade-out (s) [0.0, 4.0]
    bool tutorialModalEnabled = true;
    float tutorialModalDistance = 1.85f;       // Temporary modal distance (m) [1.0, 4.0]
    float tutorialModalScale = 0.78f;          // Temporary modal scale [0.45, 1.35]
    float tutorialModalVerticalOffset = -0.07f;// Temporary modal vertical offset (m) [-0.4, 0.4]
    float tutorialModalCurvature = 0.18f;      // Temporary modal curvature [0.0, 0.42]
    float horizontalPanBias = 0.0f;            // Optional horizontal pan offset in Full-FOV gameplay [-0.18, 0.18]
    bool seatedMode = true;                    // LOCAL (seated) vs STAGE (standing) reference space
    bool enableDredDiagnostics = false;        // Opt-in DX12 DRED breadcrumbs/page-fault diagnostics
    bool enableLayer2Adapter = false;          // Opt-in Layer 2 engine adapter deployment (verified titles only)
    bool enableStageTelemetry = false;         // Opt-in enum-only stage telemetry (disabled by default)
    bool allowSyntheticFppViewmodel = false;   // Opt-in capability gate allowing F4 synthetic FPP viewmodel when prerequisites hold
    bool thirdPersonObstructionCleared = false;// Profile/runtime assertion that 3rd-person character body is hidden/cleared in FPP
    bool readOnlyCameraDiscovery = false;      // Phase B2+: strict read-only discovery mode blocking speculative camera/CBV writes

    // Phase 0.5: Runtime A/B debug toggles & one-shot eye/color/depth PNG dump (vrinject.json hot-reloadable)
    bool debugBypassCAS = false;             // Skip CAS sharpening in OSR & stereo reprojection shaders
    bool debugBypassCASGate = false;         // Bypass H1 local-contrast gate (original ungated CAS)
    bool debugBypassBilateral = false;       // Bypass joint-bilateral depth upsampling (wired for Fix A)
    bool debugBypassPass3Blur = false;       // Skip OSR Pass 3 5-tap seam-polish box blur
    bool debugBypassCatmullRom = false;      // Bypass Fix E 5-tap Catmull-Rom (fallback to plain bilinear)
    bool debugDumpEyeTextures = false;       // One-shot PNG dump trigger (also triggered via Ctrl+F10)
};

class ConfigManager {
public:

    // Loads configuration from a vrinject.json file located in the provided moduleDir,
    // with hierarchical fallback to hostExeDir or the host process executable directory.
    bool Load(const std::string& moduleDir, const std::string& hostExeDir = "");
    
    // Saves current configuration to vrinject.json.
    bool Save();

    const VRConfig& GetConfig() const { return m_config; }
    VRConfig& GetConfigMutable() { return m_config; }

    // Polls vrinject.json mtime (throttled to ~500 ms) and live-reloads debug A/B toggles without restarting.
    void PollHotReload();
    void RequestDebugDump() { m_pendingDebugDump.store(true, std::memory_order_release); }
    bool ConsumeDebugDumpRequest() { return m_pendingDebugDump.exchange(false, std::memory_order_acq_rel); }
    bool ToggleVideoCapture() {
        bool prev = m_videoCaptureActive.load(std::memory_order_acquire);
        while (!m_videoCaptureActive.compare_exchange_weak(prev, !prev, std::memory_order_acq_rel)) {}
        return !prev;
    }
    void SetVideoCaptureActive(bool active) { m_videoCaptureActive.store(active, std::memory_order_release); }
    bool IsVideoCaptureActive() const { return m_videoCaptureActive.load(std::memory_order_acquire); }
    const std::string& GetModuleDir() const { return m_moduleDir; }
    const std::string& GetConfigPath() const { return m_configPath; }

public:
    ConfigManager() = default;
    ~ConfigManager() = default;

    VRConfig m_config;
    std::string m_configPath;
    std::string m_moduleDir;
    std::atomic<bool> m_pendingDebugDump{false};
    std::atomic<bool> m_videoCaptureActive{false};
    ULONGLONG m_lastHotReloadCheckMs = 0;
    FILETIME m_lastConfigWriteTime{};
};

} // namespace vrinject
