#include "heuristics/depth_lock_manager.h"
#include "heuristics/depth_candidate_collector.h"
#include "heuristics/depth_classifier.h"
#include "heuristics/depth_delta_tracker.h"
#include "heuristics/depth_validator.h"
#include "heuristics/depth_ranking_engine.h"
#include "heuristics/reverse_z_detector.h"
#include "core/subsystem_context.h"
#include "core/logger.h"
#include <algorithm>
#include <cstdio>
#include <string>

namespace vrinject {

void DepthLockManager::OnDeviceLost() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_state = DepthLockState::LOST;
    m_snapshot = DepthSnapshot();
    m_verificationFrames = 0;
    m_missedFrames = 0;
    m_lastReleasedWidth = 0;
    m_lastReleasedHeight = 0;
    SubsystemContext::Get().GetDepthCandidateCollector()->Clear();
}

void DepthLockManager::OnDepthSurfaceReleased(void* resourcePointer) {
    if (!resourcePointer) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_snapshot.identity.nativeHandle == resourcePointer) {
        m_lastReleasedWidth = m_snapshot.identity.width;
        m_lastReleasedHeight = m_snapshot.identity.height;
        m_snapshot = DepthSnapshot();
        m_verificationFrames = 0;
        m_missedFrames = 0;
        if (m_state == DepthLockState::LOCKED ||
            m_state == DepthLockState::VERIFYING ||
            m_state == DepthLockState::REVERIFYING) {
            m_state = DepthLockState::LOST;
        }
    }
}

void DepthLockManager::OnFrameEnd(uint64_t frameNumber, uint32_t deviceGeneration, uint32_t swapchainGeneration, uint32_t swapchainWidth, uint32_t swapchainHeight) {
    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_snapshot.IsValid() && (m_snapshot.deviceGeneration != deviceGeneration || m_snapshot.swapchainGeneration != swapchainGeneration)) {
        m_state = DepthLockState::RECOVERING;
        m_snapshot = DepthSnapshot();
        m_verificationFrames = 0;
        m_missedFrames = 0;
        m_lastReleasedWidth = 0;
        m_lastReleasedHeight = 0;
    }

    auto candidates = SubsystemContext::Get().GetDepthCandidateCollector()->GetCandidatesSnapshot();
    const size_t rawCandidatesCount = candidates.size();
    
    size_t validAfterValidateCount = 0;
    for (auto& cand : candidates) {
        DepthClassifier::Classify(cand);
        DepthValidator::Validate(cand, swapchainWidth, swapchainHeight);
        DepthDeltaTracker::Track(cand, frameNumber);
        if (cand.valid) {
            ++validAfterValidateCount;
        }
    }
    
    DepthRankingEngine::Rank(candidates);
    
    DepthCandidate* bestCandidate = nullptr;
    if (!candidates.empty() && candidates[0].valid && candidates[0].confidence > 0.0f) {
        bestCandidate = &candidates[0];
    }

    switch (m_state) {
        case DepthLockState::UNLOCKED:
        case DepthLockState::SEARCHING:
        case DepthLockState::LOST:
        case DepthLockState::RECOVERING:
            if (bestCandidate && bestCandidate->confidence > 50.0f) {
                const bool instantSameResRecovery =
                    (m_state == DepthLockState::LOST || m_state == DepthLockState::RECOVERING) &&
                    m_lastReleasedWidth > 0 && m_lastReleasedHeight > 0 &&
                    bestCandidate->identity.width == m_lastReleasedWidth &&
                    bestCandidate->identity.height == m_lastReleasedHeight;

                m_snapshot.identity = bestCandidate->identity;
                m_snapshot.confidence = bestCandidate->confidence;
                m_snapshot.convention = ReverseZDetector::Detect(*bestCandidate, bestCandidate->lastClearDepth);
                m_snapshot.deviceGeneration = deviceGeneration;
                m_snapshot.swapchainGeneration = swapchainGeneration;
                m_snapshot.depthGeneration = m_currentDepthGeneration++;
                m_missedFrames = 0;

                if (instantSameResRecovery) {
                    m_state = DepthLockState::LOCKED;
                    m_verificationFrames = REQUIRED_VERIFICATION_FRAMES;
                    m_lastReleasedWidth = 0;
                    m_lastReleasedHeight = 0;
                } else {
                    m_state = DepthLockState::VERIFYING;
                    m_verificationFrames = 1;
                }
            } else {
                m_state = DepthLockState::SEARCHING;
            }
            break;
            
        case DepthLockState::VERIFYING:
        case DepthLockState::REVERIFYING: {
            const DepthCandidate* lockedCand = nullptr;
            for (const auto& cand : candidates) {
                if (cand.identity == m_snapshot.identity && cand.valid) {
                    lockedCand = &cand;
                    break;
                }
            }
            if (bestCandidate && bestCandidate->identity == m_snapshot.identity) {
                m_missedFrames = 0;
                m_verificationFrames++;
                m_snapshot.confidence = bestCandidate->confidence;
                m_snapshot.convention = ReverseZDetector::Detect(*bestCandidate, bestCandidate->lastClearDepth);
                
                if (m_verificationFrames >= REQUIRED_VERIFICATION_FRAMES) {
                    DepthLockState prevState = m_state;
                    m_state = DepthLockState::LOCKED;
                    if (prevState != DepthLockState::REVERIFYING) {
                        LOG_INFO("[OK] Depth Buffer Locked: %ux%u (Format: %lld, Confidence: %.1f%%)",
                                 m_snapshot.identity.width, m_snapshot.identity.height,
                                 m_snapshot.identity.format, m_snapshot.confidence);
                    }
                }
            } else if (lockedCand && lockedCand->confidence >= 40.0f) {
                // Still active in frame (e.g., transient secondary DSV tied in score)
                m_missedFrames = 0;
                m_verificationFrames++;
                if (m_verificationFrames >= REQUIRED_VERIFICATION_FRAMES) {
                    m_state = DepthLockState::LOCKED;
                }
            } else if (m_missedFrames < 1) {
                // Tolerate 1 transient frame miss during verification
                m_missedFrames++;
            } else {
                // Lost tracking or best candidate changed
                m_state = DepthLockState::SEARCHING;
                m_snapshot = DepthSnapshot();
                m_verificationFrames = 0;
                m_missedFrames = 0;
            }
            break;
        }
            
        case DepthLockState::LOCKED: {
            if (bestCandidate && bestCandidate->identity == m_snapshot.identity) {
                m_missedFrames = 0;
                m_snapshot.confidence = bestCandidate->confidence;
                // Still locked - only re-verify if confidence drops below usable stereo threshold
                if (m_snapshot.confidence < 50.0f) {
                    m_state = DepthLockState::REVERIFYING;
                }
                break;
            }

            // Hold lock if our buffer is still valid this frame (even if transiently outranked by a sibling DSV)
            const DepthCandidate* lockedCand = nullptr;
            for (const auto& cand : candidates) {
                if (cand.identity == m_snapshot.identity && cand.valid && cand.confidence >= 40.0f) {
                    lockedCand = &cand;
                    break;
                }
            }
            if (lockedCand) {
                m_missedFrames = 0;
                m_snapshot.confidence = lockedCand->confidence;
                break;
            }

            // Seamlessly hand off across ping-pong / swap same-resolution scene DSVs without wiping m_snapshot
            if (bestCandidate && bestCandidate->valid && bestCandidate->confidence > 50.0f &&
                bestCandidate->identity.width == m_snapshot.identity.width &&
                bestCandidate->identity.height == m_snapshot.identity.height) {
                m_missedFrames++;
                if (m_missedFrames >= 2) {
                    m_snapshot.identity = bestCandidate->identity;
                    m_snapshot.confidence = bestCandidate->confidence;
                    m_snapshot.convention = ReverseZDetector::Detect(*bestCandidate, bestCandidate->lastClearDepth);
                    m_snapshot.deviceGeneration = deviceGeneration;
                    m_snapshot.swapchainGeneration = swapchainGeneration;
                    m_snapshot.depthGeneration = m_currentDepthGeneration++;
                    m_missedFrames = 0;
                }
                break;
            }

            // Grace window for transient frame dips before falling back to mono
            m_missedFrames++;
            if (m_missedFrames > MAX_LOCKED_MISS_FRAMES) {
                m_state = DepthLockState::LOST;
                m_snapshot = DepthSnapshot();
                m_verificationFrames = 0;
                m_missedFrames = 0;
            }
            break;
        }
    }

    if (m_state != DepthLockState::LOCKED) {
        static uint64_t s_lastUnlockedDiagFrame = 0;
        if (s_lastUnlockedDiagFrame == 0 || frameNumber >= s_lastUnlockedDiagFrame + 90ULL) {
            s_lastUnlockedDiagFrame = frameNumber;
            const DepthCandidate* sampleCand = nullptr;
            std::string candSummary;
            if (!candidates.empty()) {
                // Sort diagnostic copy so valid/non-array/aspect-matched/larger candidates appear first
                // (prevents square shadow cascade arrays like 768x768 from hiding scene depth buffers)
                std::vector<const DepthCandidate*> ranked;
                ranked.reserve(candidates.size());
                for (const auto& c : candidates) ranked.push_back(&c);
                std::sort(ranked.begin(), ranked.end(), [](const DepthCandidate* a, const DepthCandidate* b) {
                    if (a->valid != b->valid) return a->valid > b->valid;
                    const bool aArr = (a->identity.arraySize > 2);
                    const bool bArr = (b->identity.arraySize > 2);
                    if (aArr != bArr) return !aArr;
                    const bool aSq = (a->identity.width == a->identity.height);
                    const bool bSq = (b->identity.width == b->identity.height);
                    if (aSq != bSq) return !aSq;
                    const uint64_t aArea = static_cast<uint64_t>(a->identity.width) * a->identity.height;
                    const uint64_t bArea = static_cast<uint64_t>(b->identity.width) * b->identity.height;
                    if (aArea != bArea) return aArea > bArea;
                    return a->bindCount > b->bindCount;
                });
                sampleCand = ranked[0];

                // Summarize up to 4 distinct (w x h, fmt, arr, reason) entries
                int shown = 0;
                for (const DepthCandidate* c : ranked) {
                    char entry[128];
                    std::snprintf(entry, sizeof(entry), "%ux%u/f%lld/a%u/b%u(%s)",
                                  c->identity.width, c->identity.height,
                                  static_cast<long long>(c->identity.format),
                                  c->identity.arraySize, c->bindCount,
                                  c->rejectionReason ? c->rejectionReason : (c->valid ? "ok" : "rej"));
                    if (candSummary.find(entry) == std::string::npos) {
                        if (!candSummary.empty()) candSummary += ", ";
                        candSummary += entry;
                        if (++shown >= 4) break;
                    }
                }
            }
            if (sampleCand) {
                LOG_INFO("[DEPTH-DIAG] state=%d frame=%llu swap=%ux%u raw=%zu valid=%zu top=(%ux%u fmt=%lld arr=%u clears=%u binds=%u conf=%.1f reason=%s) | cands=[%s]",
                         static_cast<int>(m_state), static_cast<unsigned long long>(frameNumber),
                         swapchainWidth, swapchainHeight, rawCandidatesCount, validAfterValidateCount,
                         sampleCand->identity.width, sampleCand->identity.height,
                         static_cast<long long>(sampleCand->identity.format),
                         sampleCand->identity.arraySize,
                         sampleCand->clearCount, sampleCand->bindCount, sampleCand->confidence,
                         sampleCand->rejectionReason ? sampleCand->rejectionReason : (sampleCand->valid ? "valid_below_lock" : "unknown"),
                         candSummary.c_str());
            } else {
                LOG_INFO("[DEPTH-DIAG] state=%d frame=%llu swap=%ux%u raw=0 valid=0 (no DSV bindings observed)",
                         static_cast<int>(m_state), static_cast<unsigned long long>(frameNumber),
                         swapchainWidth, swapchainHeight);
            }
        }
    }
}

DepthSnapshot DepthLockManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_snapshot;
}

} // namespace vrinject
