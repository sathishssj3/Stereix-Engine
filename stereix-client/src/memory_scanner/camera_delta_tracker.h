#pragma once
#include "heuristics/camera_candidate.h"
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <DirectXMath.h>
#include "openxr/openxr_types.h"

namespace vrinject {

struct DynamicCandidate {
    uint8_t* staticPointer = nullptr;
    bool isDoublePrecision = false;
    bool isViewMatrix = false;
    bool isProjectionMatrix = false;
    bool isCompact3x4 = false;
    bool isLikelyUiOrtho = false;
    bool hasProbedProjNeighbor = false;
    bool hasNearbyWidescreenProj = false;
    float temporalScore = 0.0f;
    Matrix4x4 previousMatrix = {};
    bool hasPrevious = false;
    uint32_t consecutiveMatches = 0;
    uint32_t observedPolls = 0;
    uint32_t changedPolls = 0;
    float lastRotDelta = 0.0f;
    float lastTransDelta = 0.0f;
    uint32_t idlePollCount = 0;
    uint64_t nextPollFrame = 0;
    uint64_t lastPollFrame = 0;
};

class CameraDeltaTracker {
public:
    CameraDeltaTracker() = default;

    // Pulls new candidates from PageScanner and tracks them over time with physical/HMD input correlation
    void PollAndTrackCandidates();

    // Synchronizes a new PageScanner sweep generation deterministically (public for tests; safe at fixed cap sizes)
    void IngestCandidates(uint64_t sweepGeneration, const std::vector<struct MemoryMatrixCandidate>& dynamicCands);
    uint64_t GetLastSyncedSweepGeneration() const { return m_lastSyncedSweepGen; }

    // Returns the highest confidence locked camera view matrix
    bool GetLockedCamera(Matrix4x4& outMatrix);

    // Returns both locked view and projection matrices
    bool GetLockedCamera(Matrix4x4& outView, Matrix4x4& outProj);

    // Checks if the camera is currently locked with high confidence
    bool IsLocked() const { return m_lockedPointer != nullptr && m_lockedConfidence >= 0.80f; }
    float GetConfidence() const { return m_lockedConfidence; }

    // Read-only locked address inspection for Layer 2 DataSpaceCameraAdapter
    uint8_t* GetLockedViewAddress() const { return m_lockedPointer; }
    uint8_t* GetLockedProjAddress() const { return m_lockedProjPointer; }
    std::vector<uint8_t*> GetSiblingViewAddresses() const;
    bool IsLockedDoublePrecision() const {
        if (!m_lockedPointer) return false;
        auto it = m_candidates.find(m_lockedPointer);
        return (it != m_candidates.end()) ? it->second.isDoublePrecision : false;
    }
    bool IsLockedCompact3x4() const {
        if (!m_lockedPointer) return false;
        auto it = m_candidates.find(m_lockedPointer);
        return (it != m_candidates.end()) ? it->second.isCompact3x4 : false;
    }

    // Update the tracker with the latest headset pose
    void UpdateHeadsetPose(const XrPosef& pose);

    // Rejects the currently locked view address for a cooldown window (e.g. non-persisting staging buffers)
    void RejectLockedAddress(uint64_t cooldownFrames = 2400ULL);

    // Read-only candidate/validation status for honest FppCameraState reporting (Stage A)
    size_t GetCandidateCount() const { return m_candidates.size(); }
    bool IsValidating() const { return m_lockedPointer == nullptr && !m_candidates.empty(); }

private:
    std::unordered_map<uint8_t*, DynamicCandidate> m_candidates;
    std::unordered_map<uint8_t*, uint64_t> m_rejectedUntilFrame;
    std::vector<uint8_t*> m_pollOrder;
    size_t m_pollCursor = 0;
    uint8_t* m_lockedPointer = nullptr;
    uint8_t* m_lockedProjPointer = nullptr;
    float m_lockedConfidence = 0.0f;
    uint32_t m_staleLockedMotionSamples = 0;
    uint32_t m_invalidLockedFrames = 0;
    uint64_t m_trackerFrame = 0;
    bool m_cachedThisSession = false;
    float m_recentInputEnergy = 0.0f;
    uint32_t m_inputEnergyHoldFrames = 0;
    uint64_t m_lastSyncedSweepGen = 0;
    
    // Cached OpenXR pose to apply to the locked matrix
    XrPosef m_cachedHeadsetPose = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    XrPosef m_prevHeadsetPose = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    bool m_hasPrevHeadsetPose = false;
    
    // Float vs Double disambiguation (Gap 3)
    bool m_isEngineUE5 = false; 

    float CalculateDelta(const Matrix4x4& m1, const Matrix4x4& m2) const;
    float CalculateHmdAngularDelta(const XrPosef& p1, const XrPosef& p2) const;
    void UpdateCandidateMotion(DynamicCandidate& candidate, const Matrix4x4& currentMatrix, float inputMotionEnergy, uint64_t framesSinceLastPoll = 1ULL);
    
    // Helper to read float, double, or compact 3x4 matrix safely
    bool SafeReadMatrix(uint8_t* address, bool isDouble, bool isCompact3x4, Matrix4x4& outMatrix);
    bool HasNearbyWidescreenProjection(uint8_t* viewAddress, bool isDouble);
    void FindMatchingProjection(uint8_t* viewAddress, bool isDouble);
};

} // namespace vrinject
