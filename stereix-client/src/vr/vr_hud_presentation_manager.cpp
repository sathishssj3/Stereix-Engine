#include "vr/vr_hud_presentation_manager.h"
#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

float WrapAngleRad(float angle) {
    while (angle >  kPi) angle -= 2.0f * kPi;
    while (angle < -kPi) angle += 2.0f * kPi;
    return angle;
}

float SanitizeFinite(float v, float fallback, float lo, float hi) {
    if (!std::isfinite(v)) return fallback;
    return (std::min)(hi, (std::max)(lo, v));
}

HudPresentationState ResolveCategoryState(
    bool surfaceFound,
    bool detected,
    bool enabledByUser,
    bool adaptingActive,
    bool originalPreserved,
    bool originalCleared) {
    if (!surfaceFound) {
        return HudPresentationState::UNKNOWN;
    }
    if (!enabledByUser && originalCleared) {
        return HudPresentationState::HIDDEN_WITH_VERIFICATION;
    }
    if (adaptingActive && !originalPreserved && originalCleared) {
        return detected ? HudPresentationState::ADAPTED : HudPresentationState::IDENTIFIED;
    }
    if (originalPreserved) {
        return detected ? HudPresentationState::ORIGINAL : HudPresentationState::IDENTIFIED;
    }
    return detected ? HudPresentationState::CLASSIFIED : HudPresentationState::IDENTIFIED;
}
} // namespace

const char* HudPresentationStateName(HudPresentationState state) {
    switch (state) {
        case HudPresentationState::ORIGINAL:                 return "ORIGINAL";
        case HudPresentationState::IDENTIFIED:               return "IDENTIFIED";
        case HudPresentationState::CLASSIFIED:               return "CLASSIFIED";
        case HudPresentationState::ADAPTED:                  return "ADAPTED";
        case HudPresentationState::HIDDEN_WITH_VERIFICATION: return "HIDDEN_WITH_VERIFICATION";
        case HudPresentationState::UNSUPPORTED:              return "UNSUPPORTED";
        case HudPresentationState::UNKNOWN:
        default:                                             return "UNKNOWN";
    }
}

const char* HudElementCategoryName(HudElementCategory category) {
    switch (category) {
        case HudElementCategory::CombatHud:             return "CombatHud";
        case HudElementCategory::SurvivalVitals:        return "SurvivalVitals";
        case HudElementCategory::DialogueSubtitles:     return "DialogueSubtitles";
        case HudElementCategory::ObjectiveTutorial:     return "ObjectiveTutorial";
        case HudElementCategory::TutorialModal:         return "TutorialModal";
        case HudElementCategory::CurrencyInventory:     return "CurrencyInventory";
        case HudElementCategory::SystemMenu:            return "SystemMenu";
        case HudElementCategory::WorldSpacePostProcess: return "WorldSpacePostProcess";
        case HudElementCategory::Count:
        default:                                        return "Unknown";
    }
}

const char* HudGameplayContextName(HudGameplayContext ctx) {
    switch (ctx) {
        case HudGameplayContext::Exploration:         return "Exploration";
        case HudGameplayContext::Combat:              return "Combat";
        case HudGameplayContext::Dialogue:            return "Dialogue";
        case HudGameplayContext::TutorialModalPaused: return "TutorialModalPaused";
        case HudGameplayContext::MenuInventory:       return "MenuInventory";
        case HudGameplayContext::TheaterCurtain:      return "TheaterCurtain";
        default:                                      return "Exploration";
    }
}

const char* HudAnchorTypeName(HudAnchorType anchor) {
    switch (anchor) {
        case HudAnchorType::LowerPeripheral:     return "LowerPeripheral";
        case HudAnchorType::RightPeripheral:     return "RightPeripheral";
        case HudAnchorType::BelowSightlineCurved:return "BelowSightlineCurved";
        case HudAnchorType::TemporaryWorldPanel: return "TemporaryWorldPanel";
        case HudAnchorType::WristVerified:       return "WristVerified";
        case HudAnchorType::OriginalUntouched:
        default:                                 return "OriginalUntouched";
    }
}

float VrHudPresentationManager::AdvanceFade(float current, float target, float fadeSec, float dt) {
    const float clampedCur = SanitizeFinite(current, 0.0f, 0.0f, 1.0f);
    const float clampedTgt = SanitizeFinite(target, 0.0f, 0.0f, 1.0f);
    if (fadeSec <= 0.005f) {
        return clampedTgt;
    }
    const float maxStep = dt / fadeSec;
    if (clampedTgt > clampedCur) {
        return (std::min)(clampedTgt, clampedCur + maxStep);
    }
    return (std::max)(clampedTgt, clampedCur - maxStep);
}

void VrHudPresentationManager::Reset() {
    m_initialized = false;
    m_catchingUp = false;
    m_anchoredYawRad = 0.0f;
    m_anchoredPitchRad = 0.0f;
    m_modalAnchorValid = false;
    m_modalAnchorYawRad = 0.0f;
    m_modalAnchorPitchRad = 0.0f;

    m_modalEnterStreak = 0;
    m_modalExitStreak = 0;
    m_modalLatched = false;
    m_modalAlpha = 0.0f;

    m_subtitleEnterStreak = 0;
    m_subtitleLatched = false;
    m_subtitleHoldRemaining = 0.0f;
    m_subtitleAlpha = 0.0f;

    m_objectiveEnterStreak = 0;
    m_objectiveLatched = false;
    m_objectiveHoldRemaining = 0.0f;
    m_objectiveAlpha = 0.0f;

    m_combatAlpha = 0.0f;
    m_vitalsAlpha = 0.0f;
    m_currencyAlpha = 0.0f;
}

VrHudFrameOutput VrHudPresentationManager::Update(
    const VrHudPresentationConfig& config,
    const VrHudFrameInput& input) {
    VrHudFrameOutput out{};
    const float dt = SanitizeFinite(input.dtSeconds, 1.0f / 72.0f, 0.001f, 0.25f);
    const float safeHeadYaw = std::isfinite(input.headYawRad) ? WrapAngleRad(input.headYawRad) : 0.0f;
    const float safeHeadPitch = SanitizeFinite(input.headPitchRad, 0.0f, -1.45f, 1.45f);

    // Initialize category descriptors cleanly
    for (size_t i = 0; i < static_cast<size_t>(HudElementCategory::Count); ++i) {
        out.categories[i].category = static_cast<HudElementCategory>(i);
    }

    // Sanitize user configuration parameters
    const float cfgHudDist = SanitizeFinite(config.hudDistance, 1.70f, 0.80f, 4.00f);
    const float cfgHudScale = SanitizeFinite(config.hudScale, 0.88f, 0.40f, 2.00f);
    const float cfgHudCurv = config.curvedHud ? SanitizeFinite(config.hudCurvature, 0.24f, 0.0f, 0.45f) : 0.0f;
    const float cfgHudOpacity = SanitizeFinite(config.hudOpacity, 0.92f, 0.05f, 1.00f);
    const float cfgHudVOff = SanitizeFinite(config.hudVerticalOffset, -0.08f, -0.50f, 0.50f);
    const float cfgHudHOff = SanitizeFinite(config.hudHorizontalOffset, 0.0f, -0.50f, 0.50f);
    const float cfgBrightCap = SanitizeFinite(config.hudBrightnessCap, 0.90f, 0.50f, 1.00f);
    const float cfgFadeIn = SanitizeFinite(config.fadeInSec, 0.18f, 0.0f, 2.00f);
    const float cfgFadeOut = SanitizeFinite(config.fadeOutSec, 0.35f, 0.0f, 3.00f);

    const float cfgSubDist = SanitizeFinite(config.subtitleDistance, 1.65f, 0.80f, 4.00f);
    const float cfgSubScale = SanitizeFinite(config.subtitleScale, 0.88f, 0.40f, 1.60f);
    const float cfgSubVOff = SanitizeFinite(config.subtitleVerticalOffset, -0.22f, -0.55f, 0.10f);
    const float cfgSubCurv = config.curvedHud ? SanitizeFinite(config.subtitleCurvature, 0.28f, 0.0f, 0.45f) : 0.0f;
    const float cfgSubPersist = SanitizeFinite(config.subtitlePersistenceSec, 0.35f, 0.0f, 3.00f);

    const float cfgObjDist = SanitizeFinite(config.objectiveDistance, 1.75f, 0.80f, 4.00f);
    const float cfgObjScale = SanitizeFinite(config.objectiveScale, 0.84f, 0.40f, 1.60f);
    const float cfgObjHOff = SanitizeFinite(config.objectiveHorizontalOffset, 0.10f, -0.50f, 0.50f);
    const float cfgObjVOff = SanitizeFinite(config.objectiveVerticalOffset, -0.04f, -0.45f, 0.45f);
    const float cfgObjPersist = SanitizeFinite(config.objectivePersistenceSec, 0.80f, 0.0f, 4.00f);

    const float cfgModalDist = SanitizeFinite(config.tutorialModalDistance, 1.85f, 1.00f, 4.00f);
    const float cfgModalScale = SanitizeFinite(config.tutorialModalScale, 0.78f, 0.45f, 1.35f);
    const float cfgModalVOff = SanitizeFinite(config.tutorialModalVerticalOffset, -0.07f, -0.40f, 0.40f);
    const float cfgModalCurv = config.curvedHud ? SanitizeFinite(config.tutorialModalCurvature, 0.18f, 0.0f, 0.42f) : 0.0f;

    // 1. Lazy-follow gameplay yaw anchor (stable inside tight cone, smooth exponential catchup outside)
    const float halfDeadzoneRad = SanitizeFinite(config.hudYawDeadzoneDeg, 18.0f, 8.0f, 120.0f) * 0.5f * kDegToRad;
    if (!m_initialized || input.forceRecenter) {
        m_anchoredYawRad = safeHeadYaw;
        m_anchoredPitchRad = safeHeadPitch;
        m_catchingUp = false;
        m_initialized = true;
    } else {
        const float deltaYaw = WrapAngleRad(safeHeadYaw - m_anchoredYawRad);
        const float absDelta = std::fabs(deltaYaw);
        if (!m_catchingUp && absDelta > halfDeadzoneRad) {
            m_catchingUp = true;
        }
        if (m_catchingUp) {
            constexpr float kCatchupRatePerSec = 4.5f;
            const float blend = 1.0f - std::exp(-kCatchupRatePerSec * dt);
            if (absDelta <= 0.5f * kDegToRad) {
                m_anchoredYawRad = safeHeadYaw;
                m_catchingUp = false;
            } else {
                m_anchoredYawRad = WrapAngleRad(m_anchoredYawRad + deltaYaw * blend);
            }
        }
        // Slowly settle reference pitch toward neutral horizon during gameplay
        m_anchoredPitchRad += (safeHeadPitch - m_anchoredPitchRad) * (std::min)(1.0f, dt * 1.2f);
    }

    // 2. Category discovery signals from zero-stall multi-zone alpha probe
    const UiZoneOccupancy& z = input.zones;
    const bool zonesReady = input.uiSurfaceFound && z.valid;

    const bool rawTutorialModal =
        zonesReady && !input.theaterModeActive && !input.opaqueCurtainLatched && config.tutorialModalEnabled &&
        (z.interiorOpaque >= 8u && z.interiorOpaque <= 16u && z.interiorSolid <= 12u) &&
        (input.gameCursorVisible || z.outerBackdropOpaque >= 1u || input.translucentMenuLatched);

    if (rawTutorialModal) {
        m_modalExitStreak = 0;
        if (++m_modalEnterStreak >= 2u) {
            m_modalLatched = true;
        }
    } else {
        m_modalEnterStreak = 0;
        if (++m_modalExitStreak >= 3u) {
            m_modalLatched = false;
        }
    }

    // Never leave the tutorial modal visible after the game closes it
    if (m_modalLatched) {
        m_modalAlpha = AdvanceFade(m_modalAlpha, 1.0f, cfgFadeIn, dt);
        if (!m_modalAnchorValid) {
            m_modalAnchorYawRad = safeHeadYaw;
            m_modalAnchorPitchRad = safeHeadPitch;
            m_modalAnchorValid = true;
        }
    } else {
        m_modalAlpha = 0.0f;
        m_modalAnchorValid = false;
    }

    const bool rawSystemMenu =
        input.uiSurfaceFound && !m_modalLatched &&
        (input.opaqueCurtainLatched || input.translucentMenuLatched);

    const bool rawSubtitle =
        zonesReady && !m_modalLatched && !rawSystemMenu && (z.subtitleOpaque >= 1u);
    if (rawSubtitle) {
        if (++m_subtitleEnterStreak >= 2u) {
            m_subtitleLatched = true;
            m_subtitleHoldRemaining = cfgSubPersist;
        }
    } else {
        m_subtitleEnterStreak = 0;
        m_subtitleLatched = false;
        if (m_subtitleHoldRemaining > 0.0f) {
            m_subtitleHoldRemaining = (std::max)(0.0f, m_subtitleHoldRemaining - dt);
        }
    }
    const bool subtitleTargetOn = config.subtitlesEnabled && (m_subtitleLatched || m_subtitleHoldRemaining > 0.0f);
    m_subtitleAlpha = config.subtitlesEnabled
        ? AdvanceFade(m_subtitleAlpha, subtitleTargetOn ? cfgHudOpacity : 0.0f, subtitleTargetOn ? cfgFadeIn : cfgFadeOut, dt)
        : 0.0f;

    const bool rawObjective =
        zonesReady && !m_modalLatched && !rawSystemMenu && (z.objectiveOpaque >= 1u);
    if (rawObjective) {
        if (++m_objectiveEnterStreak >= 2u) {
            m_objectiveLatched = true;
            m_objectiveHoldRemaining = cfgObjPersist;
        }
    } else {
        m_objectiveEnterStreak = 0;
        m_objectiveLatched = false;
        if (m_objectiveHoldRemaining > 0.0f) {
            m_objectiveHoldRemaining = (std::max)(0.0f, m_objectiveHoldRemaining - dt);
        }
    }
    const bool objectiveTargetOn = config.objectivesEnabled && (m_objectiveLatched || m_objectiveHoldRemaining > 0.0f);
    m_objectiveAlpha = config.objectivesEnabled
        ? AdvanceFade(m_objectiveAlpha, objectiveTargetOn ? cfgHudOpacity : 0.0f, objectiveTargetOn ? cfgFadeIn : cfgFadeOut, dt)
        : 0.0f;

    const bool rawVitals = zonesReady && !m_modalLatched && !rawSystemMenu && (z.lowerLeftOpaque >= 1u);
    const bool rawCombat = zonesReady && !m_modalLatched && !rawSystemMenu &&
                           (z.lowerRightOpaque >= 1u || z.interiorOpaque >= 1u);
    const bool rawCurrency = zonesReady && !m_modalLatched && !rawSystemMenu && (z.lowerRightOpaque >= 1u);

    m_vitalsAlpha = config.survivalHudEnabled
        ? AdvanceFade(m_vitalsAlpha, rawVitals ? cfgHudOpacity : 0.0f, rawVitals ? cfgFadeIn : cfgFadeOut, dt)
        : 0.0f;
    m_combatAlpha = config.combatHudEnabled
        ? AdvanceFade(m_combatAlpha, rawCombat ? cfgHudOpacity : 0.0f, rawCombat ? cfgFadeIn : cfgFadeOut, dt)
        : 0.0f;
    m_currencyAlpha = config.currencyHudEnabled
        ? AdvanceFade(m_currencyAlpha, rawCurrency ? (cfgHudOpacity * 0.85f) : 0.0f, rawCurrency ? cfgFadeIn : cfgFadeOut, dt)
        : 0.0f;

    // 3. Context classification
    if (input.theaterModeActive || input.opaqueCurtainLatched) {
        out.context = HudGameplayContext::TheaterCurtain;
    } else if (m_modalLatched) {
        out.context = HudGameplayContext::TutorialModalPaused;
    } else if (rawSystemMenu) {
        out.context = HudGameplayContext::MenuInventory;
    } else if (m_subtitleLatched) {
        out.context = HudGameplayContext::Dialogue;
    } else if (rawCombat && z.interiorOpaque >= 1u) {
        out.context = HudGameplayContext::Combat;
    } else {
        out.context = HudGameplayContext::Exploration;
    }

    // 4. Anti-duplication & category-aware original HUD policy
    const bool userWantsFallback = config.fallbackToOriginalHud || !config.showVrHud;
    const bool nonAdaptedContext = input.theaterModeActive || input.opaqueCurtainLatched;
    if (userWantsFallback || nonAdaptedContext) {
        out.requestMidFrameUiClear = false;
        out.renderAdaptedShaderHud = false;
        out.allowOxrQuadFallback = false;
        out.suppressDuplicateOverlay = false;
        out.originalHudPreserved = true;
    } else {
        out.requestMidFrameUiClear = input.uiSurfaceFound && config.hideOriginalHud && input.preUiSceneActive;
        if (input.uiSurfaceFound && !input.originalHudClearedThisFrame) {
            // Game UI RT was NOT suppressed on the backbuffer -> suppress Stereix duplicate overlay!
            out.suppressDuplicateOverlay = true;
            out.renderAdaptedShaderHud = false;
            out.allowOxrQuadFallback = false;
            out.originalHudPreserved = true;
        } else if (input.uiSurfaceFound && input.originalHudClearedThisFrame) {
            out.suppressDuplicateOverlay = false;
            out.originalHudPreserved = false;
            out.renderAdaptedShaderHud = config.peripheralAdaptationEnabled;
            out.allowOxrQuadFallback = !config.peripheralAdaptationEnabled;
        } else {
            out.suppressDuplicateOverlay = false;
            out.originalHudPreserved = true;
            out.renderAdaptedShaderHud = false;
            out.allowOxrQuadFallback = false;
        }
    }

    // 5. Spatial layout & identical per-eye shader parameters
    out.wristTrackingVerified = input.leftHandTracked;
    out.shader.hudBrightnessCap = cfgBrightCap;
    out.shader.subtitleDistance = cfgSubDist;
    out.shader.subtitleScale = cfgSubScale;
    out.shader.subtitleVerticalOffset = cfgSubVOff;
    out.shader.subtitleOpacity = m_subtitleAlpha;
    out.shader.objectiveDistance = cfgObjDist;
    out.shader.objectiveScale = cfgObjScale;
    out.shader.objectiveHorizontalOffset = cfgObjHOff;
    out.shader.objectiveVerticalOffset = cfgObjVOff;
    out.shader.objectiveOpacity = m_objectiveAlpha;
    out.shader.modalOpacity = m_modalAlpha;

    if (m_modalLatched) {
        out.shader.hudPresentationMode = 2u; // Temporary tutorial modal panel
        out.shader.hudYawDelta = WrapAngleRad(safeHeadYaw - m_modalAnchorYawRad);
        out.shader.hudPitchDelta = SanitizeFinite(safeHeadPitch - m_modalAnchorPitchRad, 0.0f, -1.20f, 1.20f);
        out.shader.hudVerticalOffset = cfgModalVOff;
        out.shader.hudHorizontalOffset = 0.0f;
        out.shader.effectiveDistance = cfgModalDist;
        out.shader.effectiveScale = cfgModalScale;
        out.shader.effectiveCurvature = cfgModalCurv;
        out.shader.effectiveOpacity = m_modalAlpha;
        // Temporary modal sits intentionally slightly below center sightline in a comfortable frame
        out.centerSightlineClear = (cfgModalVOff <= -0.05f && cfgModalScale <= 0.90f);
    } else if (config.peripheralAdaptationEnabled && out.renderAdaptedShaderHud) {
        out.shader.hudPresentationMode = 1u; // Multi-region peripheral adaptation
        out.shader.hudYawDelta = WrapAngleRad(safeHeadYaw - m_anchoredYawRad);
        out.shader.hudPitchDelta = 0.0f; // Horizon-level non-tilting HUD in gameplay
        out.shader.hudVerticalOffset = cfgHudVOff;
        out.shader.hudHorizontalOffset = cfgHudHOff;
        out.shader.effectiveDistance = cfgHudDist;
        out.shader.effectiveScale = cfgHudScale;
        out.shader.effectiveCurvature = cfgHudCurv;
        out.shader.effectiveOpacity = cfgHudOpacity;
        out.centerSightlineClear = true;
    } else {
        out.shader.hudPresentationMode = 0u; // Legacy single-panel / curved menu mode
        out.shader.hudYawDelta = WrapAngleRad(safeHeadYaw - m_anchoredYawRad);
        out.shader.hudPitchDelta = 0.0f;
        out.shader.hudVerticalOffset = 0.0f;
        out.shader.hudHorizontalOffset = 0.0f;
        out.shader.effectiveDistance = cfgHudDist;
        out.shader.effectiveScale = cfgHudScale;
        out.shader.effectiveCurvature = cfgHudCurv;
        out.shader.effectiveOpacity = cfgHudOpacity;
        out.centerSightlineClear = !out.allowOxrQuadFallback && !out.suppressDuplicateOverlay;
    }

    // 6. Populate truthful per-category telemetry records
    const bool adapting = (out.renderAdaptedShaderHud || out.allowOxrQuadFallback);
    const bool cleared = input.originalHudClearedThisFrame;

    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::CombatHud)];
        st.detected = rawCombat;
        st.visible = rawCombat || (m_combatAlpha > 0.01f);
        st.alpha = m_combatAlpha;
        st.anchor = adapting ? HudAnchorType::LowerPeripheral : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgHudDist;
        st.scale = cfgHudScale;
        st.horizontalOffsetM = cfgHudHOff;
        st.verticalOffsetM = cfgHudVOff;
        st.curvature = cfgHudCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.combatHudEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::SurvivalVitals)];
        st.detected = rawVitals;
        st.visible = rawVitals || (m_vitalsAlpha > 0.01f);
        st.alpha = m_vitalsAlpha;
        st.wristAnchorAvailable = input.leftHandTracked;
        st.anchor = adapting
            ? (input.leftHandTracked ? HudAnchorType::WristVerified : HudAnchorType::LowerPeripheral)
            : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgHudDist;
        st.scale = cfgHudScale;
        st.horizontalOffsetM = cfgHudHOff;
        st.verticalOffsetM = cfgHudVOff;
        st.curvature = cfgHudCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.survivalHudEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::DialogueSubtitles)];
        st.detected = m_subtitleLatched || rawSubtitle;
        st.visible = m_subtitleAlpha > 0.01f;
        st.alpha = m_subtitleAlpha;
        st.anchor = adapting ? HudAnchorType::BelowSightlineCurved : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgSubDist;
        st.scale = cfgSubScale;
        st.horizontalOffsetM = 0.0f;
        st.verticalOffsetM = cfgSubVOff;
        st.curvature = cfgSubCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.subtitlesEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::ObjectiveTutorial)];
        st.detected = m_objectiveLatched || rawObjective;
        st.visible = m_objectiveAlpha > 0.01f;
        st.alpha = m_objectiveAlpha;
        st.anchor = adapting ? HudAnchorType::RightPeripheral : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgObjDist;
        st.scale = cfgObjScale;
        st.horizontalOffsetM = cfgObjHOff;
        st.verticalOffsetM = cfgObjVOff;
        st.curvature = cfgHudCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.objectivesEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::TutorialModal)];
        st.detected = m_modalLatched || rawTutorialModal;
        st.visible = m_modalAlpha > 0.01f;
        st.alpha = m_modalAlpha;
        st.anchor = adapting ? HudAnchorType::TemporaryWorldPanel : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgModalDist;
        st.scale = cfgModalScale;
        st.horizontalOffsetM = 0.0f;
        st.verticalOffsetM = cfgModalVOff;
        st.curvature = cfgModalCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.tutorialModalEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::CurrencyInventory)];
        st.detected = rawCurrency;
        st.visible = rawCurrency || (m_currencyAlpha > 0.01f);
        st.alpha = m_currencyAlpha;
        st.anchor = adapting ? HudAnchorType::LowerPeripheral : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgHudDist;
        st.scale = cfgHudScale;
        st.horizontalOffsetM = cfgHudHOff;
        st.verticalOffsetM = cfgHudVOff;
        st.curvature = cfgHudCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, st.detected, config.currencyHudEnabled, adapting, out.originalHudPreserved, cleared);
    }
    {
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::SystemMenu)];
        st.detected = rawSystemMenu;
        st.visible = rawSystemMenu;
        st.alpha = rawSystemMenu ? 1.0f : 0.0f;
        st.anchor = rawSystemMenu && input.translucentMenuLatched
            ? HudAnchorType::TemporaryWorldPanel
            : HudAnchorType::OriginalUntouched;
        st.distanceMeters = cfgHudDist;
        st.scale = 1.0f;
        st.curvature = cfgHudCurv;
        st.state = ResolveCategoryState(
            input.uiSurfaceFound, rawSystemMenu, true, adapting && !input.opaqueCurtainLatched, out.originalHudPreserved, cleared);
    }
    {
        // 3D world icons / screen-space hit flashes & blood splatter share scene geometry or post-process
        // and cannot be cleanly relocated without engine-specific UI hooks -> honestly UNSUPPORTED.
        auto& st = out.categories[static_cast<size_t>(HudElementCategory::WorldSpacePostProcess)];
        st.detected = false;
        st.visible = false;
        st.alpha = 0.0f;
        st.anchor = HudAnchorType::OriginalUntouched;
        st.state = HudPresentationState::UNSUPPORTED;
    }

    return out;
}

} // namespace vrinject
