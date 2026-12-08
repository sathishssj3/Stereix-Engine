#include "rendering/dx12/dx12_depth_heuristics.h"

#include <algorithm>
#include <cmath>

namespace vrinject {

namespace {

bool IsSceneAspectAndSizeCompatible(
    uint32_t candW,
    uint32_t candH,
    uint32_t bbW,
    uint32_t bbH)
{
    if (candW == 0u || candH == 0u || bbW == 0u || bbH == 0u) {
        return false;
    }
    const double scaleW = static_cast<double>(candW) / static_cast<double>(bbW);
    const double scaleH = static_cast<double>(candH) / static_cast<double>(bbH);
    if (scaleW < 0.45 || scaleW > 2.25 || scaleH < 0.45 || scaleH > 2.25) {
        return false;
    }
    const double candAspect = static_cast<double>(candW) / static_cast<double>(candH);
    const double bbAspect = static_cast<double>(bbW) / static_cast<double>(bbH);
    const double relAspectDiff = std::fabs(candAspect - bbAspect) / std::max(0.1, bbAspect);
    return relAspectDiff <= 0.15;
}

} // namespace

bool ShouldCopyDepthBeforeClear(
    const DX12DepthCandidateStats& stats,
    uint32_t backbufferW,
    uint32_t backbufferH,
    uint32_t minSceneDraws)
{
    if (stats.copiedBeforeClear) {
        return false;
    }
    if (!IsSceneAspectAndSizeCompatible(stats.width, stats.height, backbufferW, backbufferH)) {
        return false;
    }
    return stats.drawCallsBeforeClear >= minSceneDraws;
}

double ScoreDepthCandidate(
    const DX12DepthCandidateStats& stats,
    uint32_t backbufferW,
    uint32_t backbufferH)
{
    if (stats.width < 128u || stats.height < 128u || backbufferW == 0u || backbufferH == 0u) {
        return -1000.0;
    }

    double score = 0.0;

    if (stats.width == backbufferW && stats.height == backbufferH) {
        score += 500.0;
    } else if (IsSceneAspectAndSizeCompatible(stats.width, stats.height, backbufferW, backbufferH)) {
        score += 220.0;
    } else {
        score -= 400.0;
    }

    // Penalize square textures (typically shadow atlases / reflection probes) when backbuffer is non-square.
    if (stats.width == stats.height && backbufferW != backbufferH) {
        score -= 350.0;
    }

    // Draw-call and vertex weighting (ReShade DisplayDepth heuristic).
    const double clampedDraws = static_cast<double>(std::min<uint32_t>(stats.drawCallsBeforeClear, 4000u));
    const double clampedVertsK = static_cast<double>(std::min<uint32_t>(stats.verticesBeforeClear, 5000000u)) / 1000.0;
    score += clampedDraws * 2.5;
    score += clampedVertsK * 0.25;

    if (stats.copiedBeforeClear) {
        score += 600.0;
    } else if (stats.clearCount > 0u && stats.drawCallsBeforeClear == 0u) {
        score -= 500.0;
    }

    if (stats.isLikelyReverseZ) {
        score += 50.0;
    }

    return score;
}

const DX12DepthCandidateStats* SelectBestDepthCandidate(
    const std::vector<DX12DepthCandidateStats>& candidates,
    uint32_t backbufferW,
    uint32_t backbufferH)
{
    const DX12DepthCandidateStats* best = nullptr;
    double bestScore = 0.0;

    for (const auto& cand : candidates) {
        const double s = ScoreDepthCandidate(cand, backbufferW, backbufferH);
        if (s <= 0.0) {
            continue;
        }
        if (!best || s > bestScore) {
            best = &cand;
            bestScore = s;
        }
    }

    return best;
}

} // namespace vrinject
