#pragma once

#include "rendering/frame_timing_manager.h"

#include <array>
#include <cstdint>

namespace vrinject {

enum class AdaptiveQualityLevel {
    Ultra,
    High,
    Medium,
    Low,
    Emergency
};

struct AdaptiveQualitySettings {
    AdaptiveQualityLevel level = AdaptiveQualityLevel::High;
    float renderScale = 1.0f;
    uint32_t reconstructionRadius = 3;
    uint32_t warpQuality = 3;
    bool emergency2DRecommended = false;
};

class AdaptiveQualityController {
public:
    explicit AdaptiveQualityController(AdaptiveQualityLevel initialLevel = AdaptiveQualityLevel::High);

    AdaptiveQualitySettings Update(const FrameTimingSnapshot& timing);
    AdaptiveQualitySettings GetSettings() const { return m_settings; }
    void Reset(AdaptiveQualityLevel level = AdaptiveQualityLevel::High);

private:
    void StepDown();
    void StepUp();
    void ApplyLevel();

    AdaptiveQualitySettings m_settings{};
    uint32_t m_overBudgetFrames = 0;
    uint32_t m_headroomFrames = 0;
};

const char* ToString(AdaptiveQualityLevel level);

// M4.2: VRS-First Closed-Loop Quality Controller (p95 over 120 frames + DXGI VRAM guard)
enum class VrsFoveationPreset : uint32_t {
    Off = 0,
    Mild = 1,
    Balanced = 2,
    Aggressive = 3,
};

enum class QualityStereoTier : uint32_t {
    T0_Native = 0,
    T1_SyncSeq = 1,
    T2_AER = 2,
    T3_OSR = 3,
    T4_Mono = 4,
};

enum class VramTierClass : uint32_t {
    Tight_Under6GiB = 0,
    Mid_6To10GiB = 1,
    High_10GiBPlus = 2,
};

struct ClosedLoopQualityInput {
    double frameTimeMs = 0.0;
    double targetBudgetMs = 13.889; // 72 Hz default
    uint64_t vramUsageBytes = 0;
    uint64_t vramBudgetBytes = 0;
    bool vrsTier2Supported = true;
    double deltaSeconds = 1.0 / 72.0;
    float minRenderScaleFloor = 0.70f;
};

struct ClosedLoopQualityDecision {
    VrsFoveationPreset vrsPreset = VrsFoveationPreset::Off;
    float renderScale = 1.0f;
    QualityStereoTier stereoTier = QualityStereoTier::T3_OSR;
    bool force8BitLowVram = false;
    double p95FrameMs = 0.0;
    bool vramPressureActive = false;
    VramTierClass vramClass = VramTierClass::Mid_6To10GiB;
};

VramTierClass ClassifyVramTier(uint64_t dedicatedVramBudgetBytes);
const char* ToString(VrsFoveationPreset preset);

class ClosedLoopQualityController {
public:
    static constexpr size_t kWindowFrames = 120u;
    static constexpr double kStepDownBudgetFraction = 0.90;
    static constexpr double kStepUpBudgetFraction = 0.70;
    static constexpr double kStepUpHoldSeconds = 10.0;
    static constexpr double kMinDwellSeconds = 5.0;

    explicit ClosedLoopQualityController(
        QualityStereoTier initialTier = QualityStereoTier::T3_OSR,
        float initialRenderScale = 1.0f);

    ClosedLoopQualityDecision Update(const ClosedLoopQualityInput& input);
    ClosedLoopQualityDecision GetDecision() const { return m_decision; }
    void Reset(QualityStereoTier initialTier = QualityStereoTier::T3_OSR, float initialRenderScale = 1.0f);

private:
    double ComputeP95() const;

    QualityStereoTier m_initialTier = QualityStereoTier::T3_OSR;
    float m_initialRenderScale = 1.0f;
    ClosedLoopQualityDecision m_decision{};

    std::array<double, kWindowFrames> m_windowSamples{};
    size_t m_windowCursor = 0;
    size_t m_windowCount = 0;

    double m_secondsSinceTransition = kMinDwellSeconds;
    double m_headroomSeconds = 0.0;
};

} // namespace vrinject
