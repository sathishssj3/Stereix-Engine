#pragma once
// VrHudPresentationManager — Modular Category-Aware VR HUD Presentation Architecture
//
// Separates 8 responsibilities for clean, deterministic, game-agnostic VR UI adaptation:
//   1. HUD element discovery intake (multi-zone alpha probe on native UI RT)
//   2. Element classification (Combat, SurvivalVitals, Subtitles, Objectives, TutorialModal, Currency, Menu, WorldSpacePostProcess)
//   3. Visibility and lifecycle tracking (hysteresis, persistence hold, smooth fade-in/out)
//   4. Spatial layout (peripheral placement, comfortable distance/scale/offset, lazy-follow yaw, curvature)
//   5. Stereo rendering parameter emission (identical geometry and depth parameters for both eyes)
//   6. Input & pause/modal interaction awareness (cursor, menu, wrist-tracking truthfulness)
//   7. User configuration & original-HUD fallback (category toggles, duplicate-suppression guard)
//   8. Diagnostics & telemetry (per-category state reporting without overclaiming adaptation)

#include <cstdint>
#include "vr/vr_pose_rig.h"

namespace vrinject {

/// Lifecycle state for an individual HUD element category.
/// Never report ADAPTED when only detected or when duplicate original HUD remains visible.
enum class HudPresentationState : uint8_t {
    ORIGINAL = 0,
    IDENTIFIED,
    CLASSIFIED,
    ADAPTED,
    HIDDEN_WITH_VERIFICATION,
    UNSUPPORTED,
    UNKNOWN
};

/// Functional UI category handled independently by layout and visibility policies.
enum class HudElementCategory : uint8_t {
    CombatHud = 0,
    SurvivalVitals,
    DialogueSubtitles,
    ObjectiveTutorial,
    TutorialModal,
    CurrencyInventory,
    SystemMenu,
    WorldSpacePostProcess,
    Count
};

/// High-level gameplay/UI context inferred strictly from UI zone & session signals.
enum class HudGameplayContext : uint8_t {
    Exploration = 0,
    Combat,
    Dialogue,
    TutorialModalPaused,
    MenuInventory,
    TheaterCurtain
};

/// Anchor placement strategy used for a category.
enum class HudAnchorType : uint8_t {
    LowerPeripheral = 0,
    RightPeripheral,
    BelowSightlineCurved,
    TemporaryWorldPanel,
    WristVerified,
    OriginalUntouched
};

const char* HudPresentationStateName(HudPresentationState state);
const char* HudElementCategoryName(HudElementCategory category);
const char* HudGameplayContextName(HudGameplayContext ctx);
const char* HudAnchorTypeName(HudAnchorType anchor);

/// Zero-stall GPU readback zone occupancy sampled from the native transparent UI render target.
/// Uses the existing 32-point single-buffer readback with 1-frame async latency and 0 GPU stalls.
struct UiZoneOccupancy {
    bool valid = false;
    uint32_t interiorOpaque = 0;      // Samples [0..15]: 4x4 interior grid alpha >= 48/255
    uint32_t interiorSolid = 0;       // Samples [0..15]: 4x4 interior grid alpha >= 200/255
    uint32_t interiorTotal = 16;

    uint32_t subtitleOpaque = 0;      // Samples [16..20]: lower-center band u=[0.32..0.68], v=[0.82..0.88]
    uint32_t subtitleSolid = 0;
    uint32_t subtitleTotal = 5;

    uint32_t objectiveOpaque = 0;     // Samples [21..24]: right band u=[0.72..0.90], v=[0.40..0.52]
    uint32_t objectiveSolid = 0;
    uint32_t objectiveTotal = 4;

    uint32_t lowerLeftOpaque = 0;     // Samples [25..27]: lower-left peripheral u=[0.06..0.22], v=[0.86..0.91]
    uint32_t lowerLeftSolid = 0;
    uint32_t lowerLeftTotal = 3;

    uint32_t lowerRightOpaque = 0;    // Samples [28..30]: lower-right peripheral u=[0.78..0.94], v=[0.86..0.91]
    uint32_t lowerRightSolid = 0;
    uint32_t lowerRightTotal = 3;

    uint32_t outerBackdropOpaque = 0; // Sample [31]: outer screen backdrop corner u=0.04, v=0.06
    uint32_t outerBackdropSolid = 0;
    uint32_t outerBackdropTotal = 1;
};

/// User-configurable VR HUD settings synchronized with ConfigManager and launcher schema.
struct VrHudPresentationConfig {
    bool  showVrHud = true;
    bool  hideOriginalHud = true;
    bool  fallbackToOriginalHud = false;
    bool  peripheralAdaptationEnabled = true;
    bool  curvedHud = true;

    float hudDistance = 1.70f;
    float hudScale = 0.88f;
    float hudCurvature = 0.24f;
    float hudOpacity = 0.92f;
    float hudVerticalOffset = -0.08f;
    float hudHorizontalOffset = 0.0f;
    float hudYawDeadzoneDeg = 18.0f;
    float hudBrightnessCap = 0.90f;
    float fadeInSec = 0.18f;
    float fadeOutSec = 0.35f;

    bool  combatHudEnabled = true;
    bool  survivalHudEnabled = true;
    bool  currencyHudEnabled = true;

    bool  subtitlesEnabled = true;
    float subtitleDistance = 1.65f;
    float subtitleScale = 0.88f;
    float subtitleVerticalOffset = -0.22f;
    float subtitleCurvature = 0.28f;
    float subtitlePersistenceSec = 0.35f;

    bool  objectivesEnabled = true;
    float objectiveDistance = 1.75f;
    float objectiveScale = 0.84f;
    float objectiveHorizontalOffset = 0.10f;
    float objectiveVerticalOffset = -0.04f;
    float objectivePersistenceSec = 0.80f;

    bool  tutorialModalEnabled = true;
    float tutorialModalDistance = 1.85f;
    float tutorialModalScale = 0.78f;
    float tutorialModalVerticalOffset = -0.07f;
    float tutorialModalCurvature = 0.18f;
};

/// Per-frame inputs collected from graphics surface tracker, OpenXR poses, and game window/cursor state.
struct VrHudFrameInput {
    bool uiSurfaceFound = false;
    bool freshUiSnapshot = false;
    bool originalHudClearedThisFrame = false;
    bool preUiSceneActive = false;
    bool theaterModeActive = false;
    bool opaqueCurtainLatched = false;
    bool translucentMenuLatched = false;
    bool gameCursorVisible = false;
    bool leftHandTracked = false; // Must come strictly from verified OpenXR hand/controller tracking
    float headYawRad = 0.0f;
    float headPitchRad = 0.0f;
    float dtSeconds = 1.0f / 72.0f;
    bool forceRecenter = false;
    UiZoneOccupancy zones{};
};

/// Diagnostic status record per UI element category.
struct HudCategoryStatus {
    HudElementCategory category = HudElementCategory::CombatHud;
    HudPresentationState state = HudPresentationState::UNKNOWN;
    HudAnchorType anchor = HudAnchorType::OriginalUntouched;
    bool  detected = false;
    bool  visible = false;
    float alpha = 0.0f;
    float distanceMeters = 1.70f;
    float scale = 0.88f;
    float horizontalOffsetM = 0.0f;
    float verticalOffsetM = 0.0f;
    float curvature = 0.24f;
    bool  wristAnchorAvailable = false;
};

/// GPU-ready parameters shared identically across left and right eyes in DX12/OSR stereo shaders.
struct VrHudShaderParams {
    uint32_t hudPresentationMode = 0; // 0=legacy/single, 1=multi-region peripheral, 2=temporary tutorial modal
    float hudYawDelta = 0.0f;
    float hudPitchDelta = 0.0f;
    float hudVerticalOffset = -0.08f;
    float hudHorizontalOffset = 0.0f;
    float hudBrightnessCap = 0.90f;

    float subtitleOpacity = 0.0f;
    float subtitleDistance = 1.65f;
    float subtitleScale = 0.88f;
    float subtitleVerticalOffset = -0.22f;

    float objectiveOpacity = 0.0f;
    float objectiveDistance = 1.75f;
    float objectiveScale = 0.84f;
    float objectiveHorizontalOffset = 0.10f;
    float objectiveVerticalOffset = -0.04f;

    float modalOpacity = 0.0f;

    float effectiveDistance = 1.70f;
    float effectiveScale = 0.88f;
    float effectiveCurvature = 0.24f;
    float effectiveOpacity = 0.92f;
};

/// Full frame decision output emitted by VrHudPresentationManager::Update.
struct VrHudFrameOutput {
    HudGameplayContext context = HudGameplayContext::Exploration;
    bool renderAdaptedShaderHud = false;
    bool allowOxrQuadFallback = false;
    bool requestMidFrameUiClear = false;
    bool suppressDuplicateOverlay = false;
    bool originalHudPreserved = true;
    bool centerSightlineClear = true;
    bool wristTrackingVerified = false;
    VrHudShaderParams shader{};
    HudCategoryStatus categories[static_cast<size_t>(HudElementCategory::Count)]{};

    const HudCategoryStatus& GetCategory(HudElementCategory cat) const {
        return categories[static_cast<size_t>(cat)];
    }
};

/// Coordinates discovery intake, category classification, lifecycle fades, spatial layout,
/// and anti-duplication original-HUD policy without GPU sync stalls or allocations.
class VrHudPresentationManager {
public:
    VrHudFrameOutput Update(const VrHudPresentationConfig& config, const VrHudFrameInput& input);
    void Reset();

    float GetAnchoredYawRad() const { return m_anchoredYawRad; }
    bool IsCatchingUp() const { return m_catchingUp; }
    bool IsTutorialModalLatched() const { return m_modalLatched; }

private:
    static float AdvanceFade(float current, float target, float fadeSec, float dt);

    bool m_initialized = false;
    bool m_catchingUp = false;
    float m_anchoredYawRad = 0.0f;
    float m_anchoredPitchRad = 0.0f;

    bool m_modalAnchorValid = false;
    float m_modalAnchorYawRad = 0.0f;
    float m_modalAnchorPitchRad = 0.0f;

    // Lifecycle hysteresis & persistence state
    uint32_t m_modalEnterStreak = 0;
    uint32_t m_modalExitStreak = 0;
    bool m_modalLatched = false;
    float m_modalAlpha = 0.0f;

    uint32_t m_subtitleEnterStreak = 0;
    bool m_subtitleLatched = false;
    float m_subtitleHoldRemaining = 0.0f;
    float m_subtitleAlpha = 0.0f;

    uint32_t m_objectiveEnterStreak = 0;
    bool m_objectiveLatched = false;
    float m_objectiveHoldRemaining = 0.0f;
    float m_objectiveAlpha = 0.0f;

    float m_combatAlpha = 0.0f;
    float m_vitalsAlpha = 0.0f;
    float m_currencyAlpha = 0.0f;
};

} // namespace vrinject
