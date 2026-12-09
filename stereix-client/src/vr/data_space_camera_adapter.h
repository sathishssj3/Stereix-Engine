#pragma once
// DataSpaceCameraAdapter — Layer 2 Data-Space 6DOF First-Person Camera Adapter
//
// Architectural Invariants:
// - Implements the versioned C ABI IStereixEngineAdapter (stereix/engine_adapter_abi.h).
// - Strictly operates on verified PAGE_READWRITE data-space heap memory discovered by
//   Layer 1 CameraDeltaTracker (NEVER patches executable code or touches PAGE_EXECUTE* pages).
// - Discovers coherent camera struct neighbors (World, View, Proj, ViewProj, InvViewProj, CameraPos)
//   around the locked View matrix and updates them consistently when First-Person VR mode ([F5]) is active.
// - Guarantees exact RestoreOriginalState() on Pause/Menu/Theater/Disable/Shutdown and reports
//   camera persistence truthfully without false capability promotion.

#include "stereix/engine_adapter_abi.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace vrinject {

enum class FirstPersonPreset : int {
    OffThirdPerson = 0,
    CloseOverShoulder = 1, // +1.35m forward, +0.12m up
    EyeLevelFirstPerson = 2, // +2.10m forward, +0.18m up
    WideFirstPerson = 3    // +2.65m forward, +0.22m up
};

struct DiscoveredCameraStructLayout {
    uint8_t* viewAddress = nullptr;
    bool isDoublePrecision = false;
    bool isLeftHanded = true;
    bool rowMajorInMemory = true;
    bool isCompact3x4 = false;
    bool viewSlotIsWorld = false;
    bool writablePageVerified = false;
    bool handednessFromProj = false;

    int32_t worldMatrixOffset = 0;    // 0 = not found
    int32_t projMatrixOffset = 0;     // 0 = not found
    int32_t viewProjOffset = 0;       // 0 = not found
    int32_t invViewProjOffset = 0;    // 0 = not found
    int32_t cameraPosOffset = 0;      // 0 = not found

    bool hasWorld = false;
    bool hasProj = false;
    bool hasViewProj = false;
    bool hasInvViewProj = false;
    bool hasCameraPos = false;
};

class DataSpaceCameraAdapter {
public:
    DataSpaceCameraAdapter() = default;
    ~DataSpaceCameraAdapter();

    // Update the currently locked data-space camera pointers from CameraDeltaTracker
    void UpdateLockedAddresses(
        uint8_t* viewAddress,
        uint8_t* projAddress,
        bool isDoublePrecision,
        bool isLeftHanded,
        bool rowMajorInMemory,
        const std::vector<uint8_t*>& siblingViewAddresses = {},
        bool isCompact3x4 = false);

    // Build an IStereixEngineAdapter C ABI descriptor bound to this instance
    IStereixEngineAdapter MakeCAbiAdapter();

    // Runtime [F5] First-Person preset cycling
    FirstPersonPreset CycleFirstPersonPreset();
    void SetFirstPersonPreset(FirstPersonPreset preset);
    FirstPersonPreset GetFirstPersonPreset() const;
    static const char* PresetName(FirstPersonPreset preset);

    // Inspect discovered layout & write persistence diagnostics (for telemetry & unit tests)
    DiscoveredCameraStructLayout GetDiscoveredLayout() const;
    bool DidLastWritePersist() const;
    uint64_t GetSuccessfulWrites() const;
    uint32_t GetNonPersistingWriteStreak() const;

    // Pure math helper (exposed for deterministic unit tests):
    // Given canonical row-major View matrix V and camera-local offset (right, up, forward),
    // computes updated View V', World W', and World Camera Position P'.
    static void ComputeShiftedCameraMatrices(
        const float inViewRowMajor[16],
        float rightMeters,
        float upMeters,
        float forwardMeters,
        bool isLeftHanded,
        float outViewRowMajor[16],
        float outWorldRowMajor[16],
        float outCamPosWorld[3]);

    static void InvertRigid4x4(const float in[16], float out[16]);
    static bool LooksLikeWorldTransform(const float m[16]);

    void SetWriteAuthorized(bool authorized);
    bool IsWriteAuthorized() const;
    bool HasAttachedCamera() const;
    bool DidOverrideFail() const;

private:
    static int  StaticProbeCapabilities(void* ctx, StereixAdapterDescriptor* outDesc);
    static int  StaticOnFrameUpdate(void* ctx, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);
    static void StaticRestoreOriginalState(void* ctx);
    static void StaticShutdown(void* ctx);

    int  ProbeCapabilitiesImpl(StereixAdapterDescriptor* outDesc);
    int  OnFrameUpdateImpl(const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);
    void RestoreOriginalStateImpl();

    void ProbeNeighborhoodLocked(uint8_t* viewAddr, uint8_t* hintProjAddr);
    void RestoreOriginalLocked();

    mutable std::mutex m_mutex;
    DiscoveredCameraStructLayout m_layout{};
    FirstPersonPreset m_preset = FirstPersonPreset::OffThirdPerson;

    // Snapshot of the exact original bytes/matrices we modified, for guaranteed bit-exact restoration
    bool m_writeAuthorized = false;
    bool m_hasAppliedWrite = false;
    bool m_lastWritePersisted = false;
    uint64_t m_successfulWrites = 0;
    uint32_t m_nonPersistingWrites = 0;
    uint64_t m_diagFrameCounter = 0;
    bool m_hasRoPrev = false;
    uint64_t m_roDiagCounter = 0;
    float m_roPrevPrimary[16]{};
    float m_lastOriginalView[16]{};
    float m_lastWrittenView[16]{};
    float m_lastOriginalWorld[16]{};
    float m_lastOriginalViewProj[16]{};
    float m_lastOriginalInvViewProj[16]{};
    float m_lastOriginalCamPos[3]{};

    struct SiblingViewRecord {
        uint8_t* address = nullptr;
        bool rowMajor = true;
        bool isCompact3x4 = false;
        bool isWorld = false;
        bool hasWritten = false;
        float originalView[16]{};
        float writtenView[16]{};
    };
    std::vector<SiblingViewRecord> m_siblings;
};

} // namespace vrinject
