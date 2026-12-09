#pragma once

#include <cstdint>
#include <vector>

namespace vrinject {

struct DX12DepthCandidateStats {
    uint64_t resourceKey = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dxgiFormat = 0;
    uint32_t drawCallsBeforeClear = 0;
    uint32_t verticesBeforeClear = 0;
    uint32_t clearCount = 0;
    bool copiedBeforeClear = false;
    bool isLikelyReverseZ = true;
};

// ReShade-grade copy-before-clear gate: returns true when a depth resource
// has matching scene aspect/resolution and accumulated enough 3D geometry draws prior to ClearDepthStencilView.
bool ShouldCopyDepthBeforeClear(
    const DX12DepthCandidateStats& stats,
    uint32_t backbufferW,
    uint32_t backbufferH,
    uint32_t minSceneDraws = 10u);

// Draw-call-weighted depth candidate scorer favoring scene-sized, pre-clear copied depth buffers
// while penalizing small square shadow maps or uncopied cleared targets.
double ScoreDepthCandidate(
    const DX12DepthCandidateStats& stats,
    uint32_t backbufferW,
    uint32_t backbufferH);

const DX12DepthCandidateStats* SelectBestDepthCandidate(
    const std::vector<DX12DepthCandidateStats>& candidates,
    uint32_t backbufferW,
    uint32_t backbufferH);

} // namespace vrinject
