#include "rendering/adaptive_quality_controller.h"

#include <algorithm>
#include <cmath>

namespace vrinject {

AdaptiveQualityController::AdaptiveQualityController(AdaptiveQualityLevel initialLevel) {
    Reset(initialLevel);
}

AdaptiveQualitySettings AdaptiveQualityController::Update(const FrameTimingSnapshot& timing) {
    const bool overBudget = timing.overBudget || timing.droppedFrameRatio > 0.02;
    const bool hasHeadroom =
        timing.gpuFrameMs > 0.0 && timing.gpuFrameMs < (timing.targetFrameMs * 0.70) &&
        timing.cpuFrameMs < (timing.targetFrameMs * 0.85) &&
        timing.droppedFrameRatio == 0.0;

    if (overBudget) {
        m_overBudgetFrames++;
        m_headroomFrames = 0;
    } else if (hasHeadroom) {
        m_headroomFrames++;
        m_overBudgetFrames = 0;
    } else {
        m_overBudgetFrames = 0;
        m_headroomFrames = 0;
    }

    if (m_overBudgetFrames >= 3) {
        StepDown();
        m_overBudgetFrames = 0;
    } else if (m_headroomFrames >= 90) {
        StepUp();
        m_headroomFrames = 0;
    }

    return m_settings;
}

void AdaptiveQualityController::Reset(AdaptiveQualityLevel level) {
    m_settings.level = level;
    m_overBudgetFrames = 0;
    m_headroomFrames = 0;
    ApplyLevel();
}

void AdaptiveQualityController::StepDown() {
    switch (m_settings.level) {
        case AdaptiveQualityLevel::Ultra: m_settings.level = AdaptiveQualityLevel::High; break;
        case AdaptiveQualityLevel::High: m_settings.level = AdaptiveQualityLevel::Medium; break;
        case AdaptiveQualityLevel::Medium: m_settings.level = AdaptiveQualityLevel::Low; break;
        case AdaptiveQualityLevel::Low: m_settings.level = AdaptiveQualityLevel::Emergency; break;
        case AdaptiveQualityLevel::Emergency: break;
    }
    ApplyLevel();
}

void AdaptiveQualityController::StepUp() {
    switch (m_settings.level) {
        case AdaptiveQualityLevel::Emergency: m_settings.level = AdaptiveQualityLevel::Low; break;
        case AdaptiveQualityLevel::Low: m_settings.level = AdaptiveQualityLevel::Medium; break;
        case AdaptiveQualityLevel::Medium: m_settings.level = AdaptiveQualityLevel::High; break;
        case AdaptiveQualityLevel::High: m_settings.level = AdaptiveQualityLevel::Ultra; break;
        case AdaptiveQualityLevel::Ultra: break;
    }
    ApplyLevel();
}

void AdaptiveQualityController::ApplyLevel() {
    m_settings.emergency2DRecommended = false;
    switch (m_settings.level) {
        case AdaptiveQualityLevel::Ultra:
            m_settings.renderScale = 1.0f;
            m_settings.reconstructionRadius = 4;
            m_settings.warpQuality = 4;
            break;
        case AdaptiveQualityLevel::High:
            m_settings.renderScale = 1.0f;
            m_settings.reconstructionRadius = 3;
            m_settings.warpQuality = 3;
            break;
        case AdaptiveQualityLevel::Medium:
            m_settings.renderScale = 0.85f;
            m_settings.reconstructionRadius = 2;
            m_settings.warpQuality = 2;
            break;
        case AdaptiveQualityLevel::Low:
            m_settings.renderScale = 0.70f;
            m_settings.reconstructionRadius = 1;
            m_settings.warpQuality = 1;
            break;
        case AdaptiveQualityLevel::Emergency:
            m_settings.renderScale = 0.50f;
            m_settings.reconstructionRadius = 0;
            m_settings.warpQuality = 0;
            m_settings.emergency2DRecommended = true;
            break;
    }
}

const char* ToString(AdaptiveQualityLevel level) {
    switch (level) {
        case AdaptiveQualityLevel::Ultra: return "Ultra";
        case AdaptiveQualityLevel::High: return "High";
        case AdaptiveQualityLevel::Medium: return "Medium";
        case AdaptiveQualityLevel::Low: return "Low";
        case AdaptiveQualityLevel::Emergency: return "Emergency";
        default: return "Unknown";
    }
}

VramTierClass ClassifyVramTier(uint64_t dedicatedVramBudgetBytes) {
    constexpr uint64_t k6GiB = 6ULL * 1024ULL * 1024ULL * 1024ULL;
    constexpr uint64_t k10GiB = 10ULL * 1024ULL * 1024ULL * 1024ULL;
    if (dedicatedVramBudgetBytes > 0ULL && dedicatedVramBudgetBytes <= k6GiB) {
        return VramTierClass::Tight_Under6GiB;
    }
    if (dedicatedVramBudgetBytes >= k10GiB) {
        return VramTierClass::High_10GiBPlus;
    }
    return VramTierClass::Mid_6To10GiB;
}

const char* ToString(VrsFoveationPreset preset) {
    switch (preset) {
        case VrsFoveationPreset::Mild: return "Mild";
        case VrsFoveationPreset::Balanced: return "Balanced";
        case VrsFoveationPreset::Aggressive: return "Aggressive";
        case VrsFoveationPreset::Off:
        default:
            return "Off";
    }
}

ClosedLoopQualityController::ClosedLoopQualityController(
    QualityStereoTier initialTier,
    float initialRenderScale) {
    Reset(initialTier, initialRenderScale);
}

void ClosedLoopQualityController::Reset(QualityStereoTier initialTier, float initialRenderScale) {
    m_initialTier = initialTier;
    m_initialRenderScale = std::clamp(initialRenderScale, 0.50f, 1.50f);
    m_decision = ClosedLoopQualityDecision{};
    m_decision.stereoTier = m_initialTier;
    m_decision.renderScale = m_initialRenderScale;
    m_decision.vrsPreset = VrsFoveationPreset::Off;
    m_windowSamples.fill(0.0);
    m_windowCursor = 0;
    m_windowCount = 0;
    m_secondsSinceTransition = kMinDwellSeconds;
    m_headroomSeconds = 0.0;
}

double ClosedLoopQualityController::ComputeP95() const {
    if (m_windowCount == 0u) {
        return 0.0;
    }
    std::array<double, kWindowFrames> sorted{};
    std::copy_n(m_windowSamples.begin(), m_windowCount, sorted.begin());
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(m_windowCount));
    const size_t idx = (m_windowCount > 1u) ? ((m_windowCount * 95u - 1u) / 100u) : 0u;
    return sorted[idx];
}

ClosedLoopQualityDecision ClosedLoopQualityController::Update(const ClosedLoopQualityInput& input) {
    const double safeDt = (std::isfinite(input.deltaSeconds) && input.deltaSeconds > 0.0 && input.deltaSeconds < 1.0)
        ? input.deltaSeconds
        : (1.0 / 72.0);
    const double safeBudgetMs = (std::isfinite(input.targetBudgetMs) && input.targetBudgetMs > 1.0)
        ? input.targetBudgetMs
        : 13.889;
    const double safeFrameMs = (std::isfinite(input.frameTimeMs) && input.frameTimeMs > 0.0)
        ? input.frameTimeMs
        : 0.0;

    if (safeFrameMs > 0.0) {
        m_windowSamples[m_windowCursor] = safeFrameMs;
        m_windowCursor = (m_windowCursor + 1u) % kWindowFrames;
        if (m_windowCount < kWindowFrames) {
            ++m_windowCount;
        }
    }

    m_secondsSinceTransition += safeDt;

    m_decision.vramClass = ClassifyVramTier(input.vramBudgetBytes);
    const double vramFrac = (input.vramBudgetBytes > 0ULL)
        ? (static_cast<double>(input.vramUsageBytes) / static_cast<double>(input.vramBudgetBytes))
        : 0.0;
    m_decision.vramPressureActive = (vramFrac >= 0.92);
    m_decision.force8BitLowVram =
        (vramFrac >= 0.96) ||
        (m_decision.vramClass == VramTierClass::Tight_Under6GiB && m_decision.vramPressureActive);

    const bool windowFull = (m_windowCount >= kWindowFrames);
    const double p95 = ComputeP95();
    m_decision.p95FrameMs = p95;

    const bool latencyOver = windowFull && (p95 > safeBudgetMs * kStepDownBudgetFraction);
    const bool overBudget = latencyOver || m_decision.vramPressureActive;
    const bool belowStepUp = windowFull &&
                             (p95 < safeBudgetMs * kStepUpBudgetFraction) &&
                             !m_decision.vramPressureActive &&
                             (vramFrac < 0.80);

    const float scaleFloor = std::clamp(input.minRenderScaleFloor, 0.50f, m_initialRenderScale);

    if (overBudget) {
        m_headroomSeconds = 0.0;
        if (m_secondsSinceTransition >= kMinDwellSeconds) {
            bool transitioned = false;
            if (input.vrsTier2Supported && m_decision.vrsPreset != VrsFoveationPreset::Aggressive) {
                switch (m_decision.vrsPreset) {
                    case VrsFoveationPreset::Off: m_decision.vrsPreset = VrsFoveationPreset::Mild; break;
                    case VrsFoveationPreset::Mild: m_decision.vrsPreset = VrsFoveationPreset::Balanced; break;
                    case VrsFoveationPreset::Balanced: m_decision.vrsPreset = VrsFoveationPreset::Aggressive; break;
                    case VrsFoveationPreset::Aggressive: break;
                }
                transitioned = true;
            } else if (m_decision.renderScale > (scaleFloor + 0.005f)) {
                m_decision.renderScale = std::max(scaleFloor, m_decision.renderScale - 0.05f);
                transitioned = true;
            } else if (m_decision.stereoTier != QualityStereoTier::T4_Mono) {
                const uint32_t nextTier = static_cast<uint32_t>(m_decision.stereoTier) + 1u;
                m_decision.stereoTier = static_cast<QualityStereoTier>(std::min<uint32_t>(4u, nextTier));
                transitioned = true;
            }
            if (transitioned) {
                m_secondsSinceTransition = 0.0;
            }
        }
    } else if (belowStepUp) {
        m_headroomSeconds += safeDt;
        if (m_headroomSeconds >= kStepUpHoldSeconds && m_secondsSinceTransition >= kMinDwellSeconds) {
            bool transitioned = false;
            if (static_cast<uint32_t>(m_decision.stereoTier) > static_cast<uint32_t>(m_initialTier)) {
                const uint32_t upTier = static_cast<uint32_t>(m_decision.stereoTier) - 1u;
                m_decision.stereoTier = static_cast<QualityStereoTier>(upTier);
                transitioned = true;
            } else if (m_decision.renderScale < (m_initialRenderScale - 0.005f)) {
                m_decision.renderScale = std::min(m_initialRenderScale, m_decision.renderScale + 0.05f);
                transitioned = true;
            } else if (m_decision.vrsPreset != VrsFoveationPreset::Off) {
                switch (m_decision.vrsPreset) {
                    case VrsFoveationPreset::Aggressive: m_decision.vrsPreset = VrsFoveationPreset::Balanced; break;
                    case VrsFoveationPreset::Balanced: m_decision.vrsPreset = VrsFoveationPreset::Mild; break;
                    case VrsFoveationPreset::Mild: m_decision.vrsPreset = VrsFoveationPreset::Off; break;
                    case VrsFoveationPreset::Off: break;
                }
                transitioned = true;
            }
            if (transitioned) {
                m_secondsSinceTransition = 0.0;
                m_headroomSeconds = 0.0;
            }
        }
    } else {
        m_headroomSeconds = 0.0;
    }

    return m_decision;
}

} // namespace vrinject
