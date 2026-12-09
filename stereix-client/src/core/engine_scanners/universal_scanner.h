#pragma once

#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>
#include <cstdint>
#include <DirectXMath.h>

namespace vrinject {
namespace engine_scanners {

struct CbvCameraLayout {
    uint64_t bufferKey = 0;
    size_t   bufferSize = 0;
    uint32_t viewOffset = 0;
    bool     isCompact3x4 = false;
    bool     rowMajorInMemory = false;
    bool     viewSlotIsWorld = false;
    bool     isLeftHanded = true;
    bool     hasWorld = false;
    int32_t  worldOffset = 0;
    bool     hasProj = false;
    int32_t  projOffset = 0;
    bool     hasViewProj = false;
    int32_t  viewProjOffset = 0;
    bool     hasInvViewProj = false;
    int32_t  invViewProjOffset = 0;
    bool     hasCamPos = false;
    int32_t  camPosOffset = 0;
};

// UniversalScanner locates active View / Projection / Compact-3x4 camera transforms inside
// DX12/DX11 GPU upload constant buffers (hkUnmap and SetGraphicsRootConstantBufferView)
// and applies controlled, non-accumulating FPP + HMD offsets prior to GPU execution.
class UniversalScanner {
public:
    UniversalScanner() = default;
    ~UniversalScanner() = default;

    bool Initialize();
    void Shutdown();
    void Reset();

    // Per-frame control & anti-drift state updated by VrSessionOrchestrator
    void SetFppOverride(bool enableFpp, float forwardMeters, float upMeters, float rightMeters, bool isLeftHanded, bool rowMajorHint, bool writeAuthorized = false);
    void SetWriteAuthorized(bool authorized);
    void BeginFrame();

    // Queue a persistently-mapped CBV slice bound via SetGraphicsRootConstantBufferView
    void RecordBoundConstantBuffer(void* cpuData, size_t size, uint64_t gpuVA);
    void ProcessPendingBoundConstantBuffers();

    // Analyze a mapped buffer on Unmap or ExecuteCommandLists.
    // Returns true when an FPP override was safely written to the active camera CBV.
    bool ProcessConstantBuffer(void* data, size_t size, uint64_t bufferKey = 0);

    bool HasLockedCamera() const;
    bool WasLastWriteApplied() const;
    bool IsWriteAuthorized() const;
    size_t GetCandidateCount() const;
    bool IsValidatingCandidates() const;
    bool WasOverrideAttemptFailed() const;
    uint64_t GetLockedBufferKey() const;
    uint32_t GetLockedMatrixOffset() const;
    bool IsLockedRange(uint64_t bufferKey, uint64_t spanBytes) const;

    struct DiscoveryDiagnostics {
        uint64_t totalSlicesObserved = 0;
        uint64_t slicesAnalyzed = 0;
        uint64_t projSlicesDetected = 0;
        uint64_t bonePaletteRejections = 0;
        uint64_t negativeCooldownHits = 0;
        size_t candidateCount = 0;
        bool hasLockedCamera = false;
        float lockedScore = 0.0f;
        bool lockedHasSameSliceProj = false;
        bool lockedHasCrossSliceProj = false;
        bool lockedHasInversePair = false;
        uint32_t lockedMotionMatches = 0;
        bool descriptorTableHooksActive = false;
        bool copyBufferRegionHooksActive = false;
    };
    DiscoveryDiagnostics GetDiscoveryDiagnostics() const;

private:
    struct CandidateMotion {
        float prevView[16] = {};
        bool hasPrev = false;
        uint64_t bufferKey = 0;
        size_t bufferSize = 0;
        uint32_t viewOffset = 0;
        bool rowMajor = false;
        bool compact3x4 = false;
        bool isWorld = false;
        uint32_t seenCount = 0;
        uint32_t changedCount = 0;
        uint32_t motionMatches = 0;
        float score = 0.0f;
        float lastRotDelta = 0.0f;
        float lastTransDelta = 0.0f;
        bool hasProj = false;
        bool hasCrossProj = false;
        bool hasPair = false;
        bool hasViewProj = false;
        float projM00 = 0.0f;
        float projM11 = 0.0f;
    };

    struct PendingBoundSlice {
        void* data = nullptr;
        size_t size = 0;
        uint64_t gpuVA = 0;
    };

    bool ProcessConstantBufferInternal(void* data, size_t size, uint64_t bufferKey, bool countObserved);
    bool AnalyzeBufferForCamera(const void* data, size_t size, uint64_t bufferKey, CbvCameraLayout& outLayout, float& outScore);
    bool ApplyOrRestoreOnLayout(void* data, size_t size, const CbvCameraLayout& layout);

    bool m_initialized = false;
    mutable std::mutex m_mutex;

    // Runtime FPP override parameters pushed each frame (read-lockless fast path available via mutex)
    bool  m_fppEnabled = false;
    bool  m_writeAuthorized = false;
    bool  m_overrideAttemptFailed = false;
    float m_fppForward = 0.0f;
    float m_fppUp = 0.0f;
    float m_fppRight = 0.0f;
    bool  m_isLeftHandedHint = true;
    bool  m_rowMajorHint = false;

    // Lock state & fast-path atomic bounds check for SetGraphicsRootConstantBufferView
    bool m_hasLock = false;
    CbvCameraLayout m_lockedLayout{};
    std::atomic<uint64_t> m_fastLockedBaseVA{0};
    std::atomic<uint64_t> m_fastLockedEndVA{0};
    uint32_t m_lockedInvalidStreak = 0;
    bool m_lastWriteApplied = false;
    bool m_loggedOverrideEnabled = false;

    // Anti-accumulation baseline state
    bool  m_hasBaseline = false;
    float m_lastOriginalView[16] = {};
    float m_lastWrittenView[16] = {};
    float m_lastOriginalWorld[16] = {};
    float m_lastOriginalViewProj[16] = {};
    float m_lastOriginalInvViewProj[16] = {};
    float m_lastOriginalCamPos[3] = {};

    // Per-frame bounded discovery state (v0.1.147 perf + Phase B1 determinism invariants)
    uint32_t m_unknownScansThisFrame = 0;
    uint64_t m_frameCounter = 0;
    uint64_t m_diagCount = 0;
    uint64_t m_totalSlicesObserved = 0;
    uint64_t m_slicesAnalyzed = 0;
    uint64_t m_projSlicesDetected = 0;
    uint64_t m_bonePaletteRejections = 0;
    uint64_t m_negativeCooldownHits = 0;
    bool m_lockedHasCrossSliceProj = false;
    float m_lockedScore = 0.0f;
    uint32_t m_lockedMotionMatches = 0;
    bool m_lockedHasInversePair = false;
    bool m_hasObservedProj = false;
    float m_lastObservedProj[16] = {};
    std::vector<PendingBoundSlice> m_pendingSlices;
    std::unordered_map<uint64_t, CandidateMotion> m_candidateStats;
    std::unordered_map<uint64_t, uint64_t> m_negativeCooldownUntilFrame;
    std::unordered_set<uint64_t> m_rejectedKeys;
};

} // namespace engine_scanners
} // namespace vrinject
