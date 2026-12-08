#include "memory_scanner/camera_delta_tracker.h"
#include "memory_scanner/page_scanner.h"
#include "memory_scanner/pointer_chain_resolver.h"
#include "hooks/input_hook.h"
#include "core/seh_shield.h"
#include "core/engine_detector.h"
#include "core/config_manager.h"
#include "core/subsystem_context.h"
#include "core/logger.h"
#include <cmath>
#include <algorithm>
#include <unordered_set>

namespace vrinject {

namespace {
Matrix4x4 TransposeMatrix4x4(const Matrix4x4& src) {
    Matrix4x4 dst{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            dst.m[r][c] = src.m[c][r];
        }
    }
    return dst;
}

bool ShouldTransposeColumnMajor() {
    const auto* cfgMgr = SubsystemContext::Get().GetConfig();
    if (cfgMgr) {
        const auto& cfg = cfgMgr->GetConfig();
        if (cfg.hasRowMajorOverride && !cfg.rowMajorMatrices) {
            return true;
        }
    }
    return false;
}

bool IsColumnMajorProjectionLayout(const Matrix4x4& m) {
    // Column-major perspective stores +-1 at m[3][2] (index 14) and 0 at m[2][3] (index 11)
    return (std::abs(std::abs(m.m[3][2]) - 1.0f) <= 0.05f && std::abs(m.m[2][3]) < 0.05f && std::abs(m.m[3][3]) <= 0.01f);
}

bool ShouldTransposeReadMatrix(const Matrix4x4& raw, bool configPrefersColMajor) {
    // Perspective projection matrices carry +-1 in m[2][3] (row-major) vs m[3][2] (col-major).
    if (std::abs(raw.m[3][3]) <= 0.05f) {
        const bool rowMajorProj = (std::abs(std::abs(raw.m[2][3]) - 1.0f) <= 0.05f &&
                                   std::abs(std::abs(raw.m[3][2]) - 1.0f) > 0.05f);
        if (rowMajorProj) return false;
        if (IsColumnMajorProjectionLayout(raw)) return true;
        return configPrefersColMajor;
    }

    // Rigid View / World transforms store translation cleanly in row 3 (row-major) or col 3 (col-major).
    if (std::abs(raw.m[3][3] - 1.0f) <= 0.08f) {
        const float colTrans = std::abs(raw.m[0][3]) + std::abs(raw.m[1][3]) + std::abs(raw.m[2][3]);
        const float rowTrans = std::abs(raw.m[3][0]) + std::abs(raw.m[3][1]) + std::abs(raw.m[3][2]);
        if ((rowTrans > 0.05f && colTrans <= 0.05f) || (rowTrans > colTrans * 2.0f && rowTrans > 0.10f)) {
            return false; // Already row-major in memory; never double-transpose
        }
        if ((colTrans > 0.05f && rowTrans <= 0.05f) || (colTrans > rowTrans * 2.0f && colTrans > 0.10f)) {
            return true; // Column-major in memory -> normalize to canonical row-major
        }
    }

    return configPrefersColMajor;
}

bool IsLandscapeWidescreenProjection(const Matrix4x4& testMat) {
    if (!PageScanner::IsValidProjectionMatrixFloat(&testMat.m[0][0], 90.0f)) return false;
    const float m00 = std::abs(testMat.m[0][0]);
    const float m11 = std::abs(testMat.m[1][1]);
    if (m00 < 0.1f || m11 < 0.1f) return false;
    // Shadow cascades/cubemaps are square (1.0); portrait projections have m11 < m00 (e.g. 0.562).
    // Standard landscape game cameras (16:9, 16:10, 21:9) strictly satisfy 1.25 <= m11/m00 <= 2.8.
    const float aspect = m11 / m00;
    return (aspect >= 1.25f && aspect <= 2.8f);
}

bool IsLikely2dUiOrthoTransform(const Matrix4x4& m) {
    // Screen-pixel UI/HUD transforms keep exact planar Z=(0,0,1) while X/Y translate across pixels
    // in either row 3 (row-major) or column 3 (column-major).
    const bool planarZ = std::abs(m.m[2][2] - 1.0f) < 0.01f &&
                         std::abs(m.m[2][0]) < 0.01f &&
                         std::abs(m.m[2][1]) < 0.01f &&
                         std::abs(m.m[0][2]) < 0.01f &&
                         std::abs(m.m[1][2]) < 0.01f;
    if (!planarZ) return false;

    const float rowX = std::abs(m.m[3][0]);
    const float rowY = std::abs(m.m[3][1]);
    const float rowZ = std::abs(m.m[3][2]);
    const bool rowUi = (rowX > 150.0f || rowY > 150.0f) && rowZ < 0.02f;

    const float colX = std::abs(m.m[0][3]);
    const float colY = std::abs(m.m[1][3]);
    const float colZ = std::abs(m.m[2][3]);
    const bool colUi = (colX > 150.0f || colY > 150.0f) && colZ < 0.02f;

    return rowUi || colUi;
}
} // namespace

bool CameraDeltaTracker::SafeReadMatrix(uint8_t* address, bool isDouble, bool isCompact3x4, Matrix4x4& outMatrix) {
    if (!address) return false;

    if (isCompact3x4 && !isDouble) {
        float raw12[12]{};
        if (!seh::SafeReadMemory(address, raw12, sizeof(raw12))) return false;
        for (int i = 0; i < 12; ++i) {
            if (!std::isfinite(raw12[i]) || std::abs(raw12[i]) > 50000.0f) return false;
        }
        Matrix4x4 padded{};
        padded.m[0][0] = raw12[0]; padded.m[0][1] = raw12[1]; padded.m[0][2] = raw12[2];  padded.m[0][3] = raw12[3];
        padded.m[1][0] = raw12[4]; padded.m[1][1] = raw12[5]; padded.m[1][2] = raw12[6];  padded.m[1][3] = raw12[7];
        padded.m[2][0] = raw12[8]; padded.m[2][1] = raw12[9]; padded.m[2][2] = raw12[10]; padded.m[2][3] = raw12[11];
        padded.m[3][0] = 0.0f;     padded.m[3][1] = 0.0f;     padded.m[3][2] = 0.0f;      padded.m[3][3] = 1.0f;
        outMatrix = TransposeMatrix4x4(padded);
        return true;
    }

    if (isDouble) {
        double dmat[16];
        if (!seh::SafeReadMemory(address, dmat, sizeof(dmat))) return false;
        // Convert to float Matrix4x4
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const double v = dmat[r * 4 + c];
                if (!std::isfinite(v) || std::abs(v) > 50000.0) return false;
                outMatrix.m[r][c] = static_cast<float>(v);
            }
        }
    } else {
        if (!seh::SafeReadMemory(address, &outMatrix, sizeof(Matrix4x4))) return false;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (!std::isfinite(outMatrix.m[r][c]) || std::abs(outMatrix.m[r][c]) > 50000.0f) return false;
            }
        }
    }

    // Normalize column-major matrices into canonical internal row-major form without double-transposing row-major data
    if (ShouldTransposeReadMatrix(outMatrix, ShouldTransposeColumnMajor())) {
        outMatrix = TransposeMatrix4x4(outMatrix);
    }
    return true;
}

float CameraDeltaTracker::CalculateHmdAngularDelta(const XrPosef& p1, const XrPosef& p2) const {
    float dot = std::abs(p1.orientation.x * p2.orientation.x +
                         p1.orientation.y * p2.orientation.y +
                         p1.orientation.z * p2.orientation.z +
                         p1.orientation.w * p2.orientation.w);
    if (dot > 1.0f) dot = 1.0f;
    float angleRad = 2.0f * std::acos(dot);
    return angleRad * (180.0f / 3.1415926535f); // degrees
}

void CameraDeltaTracker::IngestCandidates(uint64_t sweepGeneration, const std::vector<MemoryMatrixCandidate>& dynamicCands) {
    if (sweepGeneration == 0 || sweepGeneration == m_lastSyncedSweepGen) {
        return;
    }

    // Build sorted set of candidate addresses from the new sweep
    std::unordered_set<uint8_t*> incomingAddrs;
    incomingAddrs.reserve(dynamicCands.size());
    for (const auto& dc : dynamicCands) {
        if (dc.address) incomingAddrs.insert(dc.address);
    }

    // Remove unlocked dormant entries no longer reported in the new sweep, while preserving
    // active/correlating or locked candidates' temporal scores and previous matrices.
    for (auto it = m_candidates.begin(); it != m_candidates.end();) {
        const bool keepLocked = (it->first == m_lockedPointer);
        const bool stillPresent = (incomingAddrs.find(it->first) != incomingAddrs.end());
        const bool activeMatch = (it->second.consecutiveMatches > 0 || it->second.temporalScore >= 0.50f);
        if (!keepLocked && !stillPresent && !activeMatch) {
            it = m_candidates.erase(it);
        } else {
            ++it;
        }
    }

    auto tryAddCandidate = [&](const MemoryMatrixCandidate& dc) {
        if (!dc.address) return;
        if (m_rejectedUntilFrame.count(dc.address) && m_rejectedUntilFrame[dc.address] > m_trackerFrame) {
            return;
        }
        if (m_candidates.find(dc.address) != m_candidates.end()) return;
        DynamicCandidate c;
        c.staticPointer = dc.address;
        c.isDoublePrecision = dc.isDoublePrecision;
        c.isViewMatrix = dc.isViewMatrix;
        c.isProjectionMatrix = dc.isProjectionMatrix;
        c.isCompact3x4 = dc.isCompact3x4;
        c.temporalScore = 0.4f;
        c.hasPrevious = false;
        c.consecutiveMatches = 0;
        c.idlePollCount = 0;
        c.nextPollFrame = 0;
        m_candidates[dc.address] = c;
    };

    // Prioritize View candidates first so projection candidates cannot crowd them out
    for (const auto& dc : dynamicCands) {
        if (m_candidates.size() >= 512) break;
        if (dc.isViewMatrix) tryAddCandidate(dc);
    }
    for (const auto& dc : dynamicCands) {
        if (m_candidates.size() >= 640) break;
        if (!dc.isViewMatrix) tryAddCandidate(dc);
    }

    m_pollOrder.clear();
    m_pollOrder.reserve(m_candidates.size());
    for (const auto& kv : m_candidates) {
        m_pollOrder.push_back(kv.first);
    }
    std::sort(m_pollOrder.begin(), m_pollOrder.end());
    m_pollCursor = 0;
    m_lastSyncedSweepGen = sweepGeneration;
}

void CameraDeltaTracker::PollAndTrackCandidates() {
    ++m_trackerFrame;

    // Determine engine type and explicit matrix precision from config
    const auto* engineDetector = SubsystemContext::Get().GetEngineDetector();
    m_isEngineUE5 = (engineDetector && engineDetector->GetEngineType() == EngineType::UnrealEngine5);

    bool isDoubleExpected = m_isEngineUE5;
    const auto* configMgr = SubsystemContext::Get().GetConfig();
    if (configMgr) {
        const auto& config = configMgr->GetConfig();
        if (config.matrixPrecision == "Double64") {
            isDoubleExpected = true;
        } else if (config.matrixPrecision == "Float32") {
            isDoubleExpected = false;
        }
    }

    bool lockedHasPairedProj = false;
    if (m_lockedPointer) {
        auto it = m_candidates.find(m_lockedPointer);
        if (it != m_candidates.end()) {
            if (!it->second.hasProbedProjNeighbor) {
                it->second.hasNearbyWidescreenProj = HasNearbyWidescreenProjection(m_lockedPointer, it->second.isDoublePrecision);
                it->second.hasProbedProjNeighbor = true;
            }
            lockedHasPairedProj = it->second.hasNearbyWidescreenProj;
        }
    }

    // Pull candidates by sweep generation counter (never skipped just because cap size remained 608)
    // Allow PageScanner refreshes whenever unlocked OR periodically (1/30 frames) when holding an unpaired fallback.
    uint64_t sweepGen = 0;
    std::vector<MemoryMatrixCandidate> dynamicCands;
    if (auto* pageScanner = SubsystemContext::Get().GetPageScanner();
        (!m_lockedPointer || (!lockedHasPairedProj && (m_trackerFrame % 30ULL) == 0ULL)) &&
        pageScanner && pageScanner->GetDynamicCandidatesWithGeneration(sweepGen, dynamicCands)) {
        if (sweepGen != 0 && sweepGen != m_lastSyncedSweepGen && !dynamicCands.empty()) {
            IngestCandidates(sweepGen, dynamicCands);
        }
    }

    // Read real physical mouse and controller input
    float mouseDelta = 0.0f;
    float stickDelta = 0.0f;
    InputHook::GetInstance().ConsumeAccumulatedInputDeltas(mouseDelta, stickDelta);

    // Compute HMD angular delta
    float hmdAngularDelta = 0.0f;
    if (m_hasPrevHeadsetPose) {
        hmdAngularDelta = CalculateHmdAngularDelta(m_prevHeadsetPose, m_cachedHeadsetPose);
    }
    m_prevHeadsetPose = m_cachedHeadsetPose;
    m_hasPrevHeadsetPose = true;

    // Combined input motion energy + 18-frame hold window so round-robin polling (~7 frames across 640 cands)
    // and 1-3 frames of engine latency never let input energy expire between candidate samples.
    const float instantEnergy = (mouseDelta * 0.1f) + (stickDelta * 8.0f) + (hmdAngularDelta * 1.5f);
    if (instantEnergy > 0.15f) {
        m_recentInputEnergy = (std::max)(m_recentInputEnergy, instantEnergy);
        m_inputEnergyHoldFrames = 18u;
    } else if (m_inputEnergyHoldFrames > 0u) {
        --m_inputEnergyHoldFrames;
        m_recentInputEnergy *= 0.93f;
    } else {
        m_recentInputEnergy = 0.0f;
    }
    float inputMotionEnergy = m_recentInputEnergy;

    bool lockedStillValid = false;
    if (m_lockedPointer) {
        auto it = m_candidates.find(m_lockedPointer);
        if (it != m_candidates.end()) {
            Matrix4x4 lockedMat;
            if (SafeReadMatrix(m_lockedPointer, it->second.isDoublePrecision, it->second.isCompact3x4, lockedMat) &&
                PageScanner::IsValidViewMatrixFloat(&lockedMat.m[0][0])) {
                m_invalidLockedFrames = 0;
                const uint32_t prevMatches = it->second.consecutiveMatches;
                UpdateCandidateMotion(it->second, lockedMat, inputMotionEnergy);
                if (inputMotionEnergy > 0.25f && it->second.consecutiveMatches == 0 && prevMatches == 0) {
                    ++m_staleLockedMotionSamples;
                } else if (it->second.consecutiveMatches > 0) {
                    m_staleLockedMotionSamples = 0;
                }

                // If the player actively moved mouse/stick/HMD for >=10 samples and this matrix
                // stayed 100% frozen (e.g. static (0,0,-1) UI/fallback matrix from menu load),
                // evict the stale lock so PageScanner wakes up and locks the true moving camera!
                if (m_staleLockedMotionSamples >= 10 && it->second.temporalScore < 0.25f) {
                    LOG_WARN("[CAM-LOCK-EVICT] Evicting static non-moving View matrix %p (staleMotion=%u score=%.2f t=(%.2f,%.2f,%.2f)) — waking PageScanner for real camera.",
                             m_lockedPointer, m_staleLockedMotionSamples, it->second.temporalScore,
                             lockedMat.m[3][0], lockedMat.m[3][1], lockedMat.m[3][2]);
                    m_rejectedUntilFrame[m_lockedPointer] = m_trackerFrame + (it->second.hasNearbyWidescreenProj ? 120ULL : 1800ULL);
                    m_candidates.erase(it);
                    m_lockedPointer = nullptr;
                    m_lockedProjPointer = nullptr;
                    m_lockedConfidence = 0.0f;
                    m_staleLockedMotionSamples = 0;
                    lockedHasPairedProj = false;
                } else {
                    lockedStillValid = true;
                }
            } else {
                ++m_invalidLockedFrames;
                if (m_invalidLockedFrames >= 4) {
                    LOG_WARN("[CAM-LOCK-EVICT] Evicting transiently corrupted View matrix %p after %u non-orthonormal frames.",
                             m_lockedPointer, m_invalidLockedFrames);
                    m_rejectedUntilFrame[m_lockedPointer] = m_trackerFrame + 600ULL;
                    m_candidates.erase(it);
                    m_lockedPointer = nullptr;
                    m_lockedProjPointer = nullptr;
                    m_lockedConfidence = 0.0f;
                    m_staleLockedMotionSamples = 0;
                    m_invalidLockedFrames = 0;
                } else {
                    lockedStillValid = true;
                }
            }
        }
    }

    // Fast-path: When camera is already locked on a paired View+Proj struct and memory remains valid,
    // return immediately every frame. When holding an unpaired fallback, skip re-eval on 29/30 frames
    // so render-thread cost stays near zero while paired preemption can still trigger every 30th frame.
    if (lockedStillValid && (lockedHasPairedProj || (m_trackerFrame % 30ULL) != 0ULL)) {
        m_lockedConfidence = (std::max)(m_lockedConfidence, 0.90f);
        return;
    }

    uint8_t* bestPointer = nullptr;
    float bestScore = -1.0f;
    size_t viewCandCount = 0;
    uint32_t bestMatches = 0;
    int projProbesThisPoll = 0;

    if (m_pollOrder.size() != m_candidates.size()) {
        m_pollOrder.clear();
        m_pollOrder.reserve(m_candidates.size());
        for (const auto& kv : m_candidates) {
            m_pollOrder.push_back(kv.first);
        }
        std::sort(m_pollOrder.begin(), m_pollOrder.end());
        if (m_pollCursor >= m_pollOrder.size()) {
            m_pollCursor = 0;
        }
    }

    auto evaluateCandidate = [&](uint8_t* ptr, DynamicCandidate& cand) {
        if (cand.isViewMatrix) {
            ++viewCandCount;
        }
        Matrix4x4 currentMatrix;
        if (!SafeReadMatrix(ptr, cand.isDoublePrecision, cand.isCompact3x4, currentMatrix)) {
            cand.consecutiveMatches = 0;
            cand.hasPrevious = false;
            cand.temporalScore = (std::max)(0.0f, cand.temporalScore - 0.15f);
            cand.nextPollFrame = m_trackerFrame + 8ULL;
            return;
        }

        if (cand.isViewMatrix && !PageScanner::IsValidViewMatrixFloat(&currentMatrix.m[0][0])) {
            cand.consecutiveMatches = 0;
            cand.hasPrevious = false;
            cand.temporalScore = (std::max)(0.0f, cand.temporalScore - 0.15f);
            cand.nextPollFrame = m_trackerFrame + 8ULL;
            return;
        }

        const uint32_t prevMatches = cand.consecutiveMatches;
        const uint64_t framesSinceLastPoll = (cand.lastPollFrame > 0ULL && m_trackerFrame > cand.lastPollFrame)
            ? (m_trackerFrame - cand.lastPollFrame)
            : 1ULL;
        cand.lastPollFrame = m_trackerFrame;
        UpdateCandidateMotion(cand, currentMatrix, inputMotionEnergy, framesSinceLastPoll);
        if (cand.consecutiveMatches > 0 || cand.consecutiveMatches > prevMatches) {
            cand.idlePollCount = 0;
            cand.nextPollFrame = 0;
        } else if (inputMotionEnergy > 0.25f && cand.temporalScore <= 0.45f) {
            if (cand.idlePollCount < 16u) {
                ++cand.idlePollCount;
            }
            if (cand.idlePollCount >= 3u) {
                cand.nextPollFrame = m_trackerFrame + 8ULL;
            }
        }

        float score = cand.temporalScore;
        bool farPlaneFloatAnchor = false;
        if (cand.isViewMatrix) {
            score += 2.0f;
            const float tMag = std::abs(currentMatrix.m[3][0]) + std::abs(currentMatrix.m[3][1]) + std::abs(currentMatrix.m[3][2]);
            farPlaneFloatAnchor = (!cand.isDoublePrecision && tMag > 10000.0f);
            if (tMag > 1.5f && !farPlaneFloatAnchor) {
                score += 0.15f;
            }
            if (!cand.isLikelyUiOrtho && !farPlaneFloatAnchor &&
                (cand.consecutiveMatches >= 1 || cand.temporalScore >= 0.50f) &&
                !cand.hasProbedProjNeighbor &&
                projProbesThisPoll < 4) {
                ++projProbesThisPoll;
                cand.hasNearbyWidescreenProj = HasNearbyWidescreenProjection(ptr, cand.isDoublePrecision);
                cand.hasProbedProjNeighbor = true;
            }
            if (cand.hasNearbyWidescreenProj) {
                score += 0.65f;
            } else if (cand.isCompact3x4) {
                score -= 0.30f;
            }
        }
        if (isDoubleExpected && cand.isDoublePrecision) {
            score += 0.5f;
        } else if (!isDoubleExpected && !cand.isDoublePrecision) {
            score += 0.5f;
        }
        if (cand.isViewMatrix && cand.consecutiveMatches < 2) {
            score -= 0.40f;
        }

        if (score > bestScore && cand.isViewMatrix && !cand.isLikelyUiOrtho && !farPlaneFloatAnchor) {
            bestScore = score;
            bestPointer = ptr;
            bestMatches = cand.consecutiveMatches;
        }
    };

    constexpr size_t kMaxPollsPerFrame = 96;
    if (m_pollOrder.size() <= kMaxPollsPerFrame) {
        for (uint8_t* ptr : m_pollOrder) {
            auto candIt = m_candidates.find(ptr);
            if (candIt != m_candidates.end()) {
                evaluateCandidate(ptr, candIt->second);
            }
        }
    } else {
        size_t pollsBudget = kMaxPollsPerFrame;
        // Priority pass: re-check active/moving candidates immediately so lock converges in 2 frames
        for (uint8_t* ptr : m_pollOrder) {
            auto candIt = m_candidates.find(ptr);
            if (candIt == m_candidates.end()) continue;
            if (candIt->second.isViewMatrix) {
                ++viewCandCount;
            }
            if (candIt->second.consecutiveMatches > 0 || candIt->second.temporalScore > 0.55f) {
                if (candIt->second.isViewMatrix) --viewCandCount; // avoid double counting in evaluateCandidate
                evaluateCandidate(ptr, candIt->second);
                if (--pollsBudget == 0) break;
            }
        }
        // Round-robin background pass: scan dormant pool within per-frame budget (~8-10x less SEH overhead)
        const size_t total = m_pollOrder.size();
        size_t visited = 0;
        while (pollsBudget > 0 && visited < total) {
            uint8_t* ptr = m_pollOrder[m_pollCursor];
            m_pollCursor = (m_pollCursor + 1) % total;
            ++visited;

            auto candIt = m_candidates.find(ptr);
            if (candIt == m_candidates.end()) continue;
            if (candIt->second.consecutiveMatches > 0 || candIt->second.temporalScore > 0.55f) {
                continue; // already handled in priority pass
            }
            if (candIt->second.nextPollFrame > m_trackerFrame) {
                continue;
            }
            if (candIt->second.isViewMatrix) --viewCandCount; // avoid double counting in evaluateCandidate
            evaluateCandidate(ptr, candIt->second);
            --pollsBudget;
        }
    }

    if (m_trackerFrame == 1 || (m_trackerFrame % 240ULL) == 0ULL) {
        LOG_INFO("[CAM-TRACK-DIAG] frame=%llu cands=%zu views=%zu best=%p score=%.2f matches=%u energy=%.2f",
                 static_cast<unsigned long long>(m_trackerFrame), m_candidates.size(), viewCandCount,
                 bestPointer, bestScore, bestMatches, inputMotionEnergy);
    }

    if (m_trackerFrame == 60ULL || (m_trackerFrame % 180ULL) == 0ULL) {
        struct RankedView {
            const DynamicCandidate* cand = nullptr;
            float rankScore = -1.0f;
        };
        std::vector<RankedView> topViews;
        topViews.reserve(m_candidates.size());
        const DynamicCandidate* bestProj = nullptr;
        float bestProjScore = -1.0f;
        for (const auto& kv : m_candidates) {
            const auto& dc = kv.second;
            if (dc.isViewMatrix && dc.hasPrevious) {
                float rs = dc.temporalScore + (dc.isLikelyUiOrtho ? -1.0f : 0.25f * static_cast<float>(dc.consecutiveMatches));
                topViews.push_back({ &dc, rs });
            } else if (dc.isProjectionMatrix && dc.temporalScore > bestProjScore) {
                bestProjScore = dc.temporalScore;
                bestProj = &dc;
            }
        }
        std::sort(topViews.begin(), topViews.end(), [](const RankedView& a, const RankedView& b) {
            return a.rankScore > b.rankScore;
        });
        const size_t nLog = (std::min)(topViews.size(), static_cast<size_t>(3));
        for (size_t i = 0; i < nLog; ++i) {
            const DynamicCandidate* dc = topViews[i].cand;
            MEMORY_BASIC_INFORMATION mbi{};
            DWORD memType = 0, memProt = 0;
            size_t memSz = 0;
            if (VirtualQuery(dc->staticPointer, &mbi, sizeof(mbi)) != 0) {
                memType = mbi.Type;
                memProt = mbi.Protect;
                memSz = mbi.RegionSize;
            }
            const Matrix4x4& m = dc->previousMatrix;
            const char* cls = dc->isLikelyUiOrtho ? "UI-Ortho-2D"
                : (dc->consecutiveMatches >= 2 ? "World-3D-LockedCand" : "World-3D-Cand");
            LOG_INFO("[RAM-CAND-DIAG] frame=%llu rank=%zu addr=%p mem=(t=0x%X,p=0x%X,sz=0x%zX) dbl=%d c34=%d obs=%u chg=%u match=%u score=%.2f rotD=%.4f posD=%.4f t=(%.2f,%.2f,%.2f) energy=%.2f class=%s",
                     static_cast<unsigned long long>(m_trackerFrame), i + 1, dc->staticPointer,
                     static_cast<unsigned>(memType), static_cast<unsigned>(memProt), memSz,
                     dc->isDoublePrecision ? 1 : 0, dc->isCompact3x4 ? 1 : 0,
                     dc->observedPolls, dc->changedPolls, dc->consecutiveMatches, dc->temporalScore,
                     dc->lastRotDelta, dc->lastTransDelta,
                     m.m[3][0], m.m[3][1], m.m[3][2], inputMotionEnergy, cls);
        }
        if (bestProj) {
            Matrix4x4 pMat{};
            if (SafeReadMatrix(bestProj->staticPointer, bestProj->isDoublePrecision, false, pMat)) {
                const float am00 = std::abs(pMat.m[0][0]);
                const float am11 = std::abs(pMat.m[1][1]);
                const float asp = (am00 > 0.05f && am11 > 0.05f) ? (am11 / am00) : 0.0f;
                const char* pCls = (asp >= 1.25f && asp <= 2.8f) ? "Widescreen-Proj" : "SquareOrOther-Proj";
                LOG_INFO("[RAM-PROJ-DIAG] frame=%llu addr=%p m00=%.4f m11=%.4f m22=%.4f m23=%.4f m32=%.4f asp=%.3f score=%.2f class=%s",
                         static_cast<unsigned long long>(m_trackerFrame), bestProj->staticPointer,
                         pMat.m[0][0], pMat.m[1][1], pMat.m[2][2], pMat.m[2][3], pMat.m[3][2],
                         asp, bestProj->temporalScore, pCls);
            }
        }
    }

    if (bestPointer && bestMatches >= 2 && bestScore >= 2.75f) { // require >= 2 correlated matches (no static 0-match hijacks)
        if (m_lockedPointer != bestPointer) {
            auto& lockCand = m_candidates[bestPointer];
            if (!lockCand.hasProbedProjNeighbor) {
                lockCand.hasNearbyWidescreenProj = HasNearbyWidescreenProjection(bestPointer, lockCand.isDoublePrecision);
                lockCand.hasProbedProjNeighbor = true;
            }
            // Only switch to a different pointer if we don't have a valid lock,
            // or if we hold an unpaired fallback and a true View+Proj camera struct beats it cleanly.
            const bool canPreemptUnpaired = (lockedStillValid && !lockedHasPairedProj && lockCand.hasNearbyWidescreenProj && bestScore >= 3.10f);
            if (!lockedStillValid || canPreemptUnpaired) {
                Matrix4x4 lockedPreview{};
                SafeReadMatrix(bestPointer, lockCand.isDoublePrecision, lockCand.isCompact3x4, lockedPreview);
                LOG_INFO("[OK] Camera Tracking: 6DOF View Matrix Locked addr=%p dbl=%d compact=%d pairedProj=%d (Confidence: %.0f%%, matches=%u, t=(%.2f,%.2f,%.2f))",
                         bestPointer,
                         lockCand.isDoublePrecision ? 1 : 0,
                         lockCand.isCompact3x4 ? 1 : 0,
                         lockCand.hasNearbyWidescreenProj ? 1 : 0,
                         (std::min)(100.0f, (bestScore - 2.0f) * 100.0f),
                         lockCand.consecutiveMatches,
                         lockedPreview.m[3][0], lockedPreview.m[3][1], lockedPreview.m[3][2]);
                m_lockedPointer = bestPointer;
                m_staleLockedMotionSamples = 0;
                m_invalidLockedFrames = 0;
                FindMatchingProjection(m_lockedPointer, lockCand.isDoublePrecision);
            }
        }
        m_lockedConfidence = (std::min)(1.0f, (bestScore - 2.0f) / 1.0f);

        // Persistent caching only after >= 5 consecutive look-correlated frames & non-unit translation
        if (!m_cachedThisSession && m_lockedConfidence >= 0.85f && m_lockedPointer &&
            m_candidates[m_lockedPointer].consecutiveMatches >= 5) {
            Matrix4x4 cacheMat{};
            if (SafeReadMatrix(m_lockedPointer, m_candidates[m_lockedPointer].isDoublePrecision, m_candidates[m_lockedPointer].isCompact3x4, cacheMat)) {
                const float tMag = std::abs(cacheMat.m[3][0]) + std::abs(cacheMat.m[3][1]) + std::abs(cacheMat.m[3][2]);
                if (tMag > 1.5f) {
                    char exePath[MAX_PATH] = {};
                    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0) {
                        std::string fullPath(exePath);
                        size_t lastSlash = fullPath.find_last_of("\\/");
                        std::string exeName = (lastSlash != std::string::npos) ? fullPath.substr(lastSlash + 1) : fullPath;

                        PointerChain chain;
                        chain.isDoublePrecision = m_candidates[m_lockedPointer].isDoublePrecision;
                        if (auto* resolver = SubsystemContext::Get().GetPointerChainResolver();
                            resolver && resolver->ResolveChain(m_lockedPointer, chain)) {
                            resolver->SaveCache(exeName, chain);
                            m_cachedThisSession = true;
                        }
                    }
                }
            }
        }
    } else if (lockedStillValid) {
        // Hysteresis: An established lock remains valid even when the player is idle or walking with WASD!
        // Do NOT drop the camera lock simply because the player stopped moving the mouse!
        m_lockedConfidence = (std::max)(m_lockedConfidence, 0.90f);
    } else {
        // Memory address is no longer valid or no longer an orthonormal matrix
        m_lockedConfidence = (std::max)(0.0f, m_lockedConfidence - 0.05f);
        if (m_lockedConfidence <= 0.0f) {
            m_lockedPointer = nullptr;
            m_lockedProjPointer = nullptr;
        }
    }
}

std::vector<uint8_t*> CameraDeltaTracker::GetSiblingViewAddresses() const {
    std::vector<uint8_t*> siblings;
    siblings.reserve(m_candidates.size());
    for (const auto& kv : m_candidates) {
        if (kv.second.isViewMatrix && kv.first != nullptr && kv.first != m_lockedPointer) {
            siblings.push_back(kv.first);
        }
    }
    return siblings;
}

bool CameraDeltaTracker::HasNearbyWidescreenProjection(uint8_t* viewAddress, bool isDouble) {
    if (!viewAddress) return false;
    const int nearbyOffsets[] = { 64, -64, 128, -128, 192, -192, 256, -256 };
    for (int offset : nearbyOffsets) {
        uint8_t* probeAddr = viewAddress + offset;
        Matrix4x4 testMat;
        if (SafeReadMatrix(probeAddr, isDouble, false, testMat) && IsLandscapeWidescreenProjection(testMat)) {
            return true;
        }
    }
    return false;
}

void CameraDeltaTracker::FindMatchingProjection(uint8_t* viewAddress, bool isDouble) {
    if (!viewAddress) return;

    // First, inspect nearby struct offsets: cameras frequently store View and Proj adjacently
    const int nearbyOffsets[] = { 64, -64, 128, -128, 192, -192, 256, -256, 320, 384, 512 };
    for (int offset : nearbyOffsets) {
        uint8_t* probeAddr = viewAddress + offset;
        Matrix4x4 testMat;
        if (SafeReadMatrix(probeAddr, isDouble, false, testMat)) {
            if (IsLandscapeWidescreenProjection(testMat)) {
                m_lockedProjPointer = probeAddr;
                LOG_DEBUG("CameraDeltaTracker: Found paired widescreen projection matrix at offset %d (%p)", offset, probeAddr);
                return;
            }
        }
    }

    // Second, inspect candidates collected by PageScanner for stable widescreen projection matrices
    for (const auto& pair : m_candidates) {
        if (pair.second.isProjectionMatrix && pair.second.temporalScore > 0.5f) {
            Matrix4x4 testMat;
            if (SafeReadMatrix(pair.first, pair.second.isDoublePrecision, false, testMat)) {
                if (IsLandscapeWidescreenProjection(testMat)) {
                    m_lockedProjPointer = pair.first;
                    LOG_DEBUG("CameraDeltaTracker: Found matching widescreen projection matrix candidate at %p", pair.first);
                    return;
                }
            }
        }
    }

    // Do NOT bind square shadow maps or cubemaps! Leave null so FrameCoordinator synthesizes clean perspective
    m_lockedProjPointer = nullptr;
}

void CameraDeltaTracker::UpdateHeadsetPose(const XrPosef& pose) {
    m_cachedHeadsetPose = pose;
}

void CameraDeltaTracker::RejectLockedAddress(uint64_t cooldownFrames) {
    if (!m_lockedPointer) return;
    m_rejectedUntilFrame[m_lockedPointer] = m_trackerFrame + cooldownFrames;
    m_candidates.erase(m_lockedPointer);
    m_pollOrder.clear();
    m_pollCursor = 0;
    m_lockedPointer = nullptr;
    m_lockedProjPointer = nullptr;
    m_lockedConfidence = 0.0f;
    m_staleLockedMotionSamples = 0;
    m_invalidLockedFrames = 0;
}

static Matrix4x4 Multiply(const Matrix4x4& a, const Matrix4x4& b) {
    Matrix4x4 result;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            result.m[i][j] = a.m[i][0] * b.m[0][j] +
                             a.m[i][1] * b.m[1][j] +
                             a.m[i][2] * b.m[2][j] +
                             a.m[i][3] * b.m[3][j];
        }
    }
    return result;
}

bool CameraDeltaTracker::GetLockedCamera(Matrix4x4& outMatrix) {
    Matrix4x4 dummyProj;
    return GetLockedCamera(outMatrix, dummyProj);
}

bool CameraDeltaTracker::GetLockedCamera(Matrix4x4& outView, Matrix4x4& outProj) {
    if (!m_lockedPointer) return false;
    
    auto it = m_candidates.find(m_lockedPointer);
    if (it == m_candidates.end()) return false;

    if (!SafeReadMatrix(m_lockedPointer, it->second.isDoublePrecision, it->second.isCompact3x4, outView)) {
        return false;
    }

    // Validate that the view matrix rotation block remains orthonormal
    if (!PageScanner::IsValidViewMatrixFloat(&outView.m[0][0])) {
        return false;
    }

    // Retrieve projection matrix if paired and valid widescreen
    bool hasValidProj = false;
    if (m_lockedProjPointer) {
        if (SafeReadMatrix(m_lockedProjPointer, it->second.isDoublePrecision, false, outProj)) {
            if (IsColumnMajorProjectionLayout(outProj)) {
                outProj = TransposeMatrix4x4(outProj);
            }
            if (IsLandscapeWidescreenProjection(outProj)) {
                hasValidProj = true;
            }
        }
    }

    if (!hasValidProj) {
        std::memset(&outProj, 0, sizeof(Matrix4x4));
    }

    return true;
}

float CameraDeltaTracker::CalculateDelta(const Matrix4x4& m1, const Matrix4x4& m2) const {
    float diff = 0.0f;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            diff += std::abs(m1.m[r][c] - m2.m[r][c]);
        }
    }
    return diff;
}

void CameraDeltaTracker::UpdateCandidateMotion(DynamicCandidate& candidate, const Matrix4x4& currentMatrix, float inputMotionEnergy, uint64_t framesSinceLastPoll) {
    ++candidate.observedPolls;
    if (!candidate.hasPrevious) {
        candidate.previousMatrix = currentMatrix;
        candidate.hasPrevious = true;
        candidate.isLikelyUiOrtho = candidate.isViewMatrix && IsLikely2dUiOrthoTransform(currentMatrix);
        return;
    }

    // Compute rotation delta specifically across the 3x3 orthonormal block
    float rotDelta = 0.0f;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            rotDelta += std::abs(currentMatrix.m[r][c] - candidate.previousMatrix.m[r][c]);
        }
    }
    const float transDelta =
        std::abs(currentMatrix.m[3][0] - candidate.previousMatrix.m[3][0]) +
        std::abs(currentMatrix.m[3][1] - candidate.previousMatrix.m[3][1]) +
        std::abs(currentMatrix.m[3][2] - candidate.previousMatrix.m[3][2]);
    float fullDelta = CalculateDelta(candidate.previousMatrix, currentMatrix);
    candidate.previousMatrix = currentMatrix;
    candidate.lastRotDelta = rotDelta;
    candidate.lastTransDelta = transDelta;
    if (rotDelta > 0.0002f || transDelta > 0.002f) {
        ++candidate.changedPolls;
    }

    const float tMag = std::abs(currentMatrix.m[3][0]) + std::abs(currentMatrix.m[3][1]) + std::abs(currentMatrix.m[3][2]);
    if (candidate.isViewMatrix && (IsLikely2dUiOrthoTransform(currentMatrix) || (!candidate.isDoublePrecision && tMag > 10000.0f))) {
        candidate.isLikelyUiOrtho = true;
        candidate.consecutiveMatches = 0;
        candidate.temporalScore = (std::min)(candidate.temporalScore, 0.20f);
        return;
    }
    candidate.isLikelyUiOrtho = false;
    
    bool hasPhysicalMotion = (inputMotionEnergy > 0.15f);
    const float pollScale = static_cast<float>((std::min<uint64_t>)(8ULL, (std::max<uint64_t>)(1ULL, framesSinceLastPoll)));
    const float maxInputRotDelta = (std::min)(5.0f, 2.5f * pollScale);

    if (candidate.isViewMatrix) {
        if (rotDelta > 0.0002f && rotDelta < maxInputRotDelta && hasPhysicalMotion) {
            candidate.temporalScore = (std::min)(candidate.temporalScore + 0.20f, 1.0f);
            candidate.consecutiveMatches++;
        } else if (rotDelta < 0.0001f && transDelta < 0.005f && hasPhysicalMotion) {
            // Player moved view, but matrix didn't rotate (static object / HUD)
            candidate.temporalScore = (std::max)(candidate.temporalScore - 0.10f, 0.0f);
            candidate.consecutiveMatches = 0;
        } else if (rotDelta > 0.0003f && rotDelta < (std::min)(1.8f, 0.65f * pollScale) && !hasPhysicalMotion && tMag > 1.5f) {
            // Smooth camera orbit from SteamInput / WGI / controller even if raw mouse/XInput delta wasn't seen
            candidate.temporalScore = (std::min)(candidate.temporalScore + 0.18f, 1.0f);
            candidate.consecutiveMatches++;
        } else if (rotDelta > (std::min)(1.8f, 0.65f * pollScale) && !hasPhysicalMotion) {
            // Hard discontinuity without physical input (camera cut)
            candidate.temporalScore = (std::max)(candidate.temporalScore - 0.08f, 0.0f);
            candidate.consecutiveMatches = 0;
        } else if (rotDelta < 0.0001f && !hasPhysicalMotion) {
            // Static as expected when idle or walking with WASD
        }
    } else if (candidate.isProjectionMatrix) {
        // Projection matrices should remain static during normal camera look
        if (fullDelta < 0.0001f) {
            candidate.temporalScore = (std::min)(candidate.temporalScore + 0.05f, 1.0f);
        } else {
            candidate.temporalScore = (std::max)(candidate.temporalScore - 0.10f, 0.0f);
        }
    }
}

} // namespace vrinject
