#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <type_traits>

namespace vrinject {

constexpr uint32_t kFlightRecorderMagic = 0x53545846u; // 'STXF'
constexpr uint32_t kFlightRecorderVersion = 1u;

enum class FlightStage : uint32_t {
    None = 0,
    DllAttach = 1,
    BackgroundInit = 2,
    ConfigLoaded = 3,
    HooksInstalling = 4,
    HooksActive = 5,
    Running = 6,
    TeardownStart = 7,
    TeardownComplete = 8,
    InitError = 9,
    AntiCheatAbort = 10,
    VehHardwareFault = 11,
};

enum FlightFeatureBits : uint64_t {
    kFeatureNone = 0ULL,
    kFeatureLayer2Adapter = 1ULL << 0,
    kFeatureNeuralInpainter = 1ULL << 1,
    kFeatureHandInteraction = 1ULL << 2,
    kFeatureDredDiagnostics = 1ULL << 3,
    kFeatureSafeMode = 1ULL << 4,
    kFeatureDepthSubmission = 1ULL << 5,
    kFeatureStageTelemetry = 1ULL << 6,
};

struct alignas(8) FlightRecorderRecord {
    uint32_t magic;                     // offset 0
    uint32_t version;                   // offset 4
    uint32_t pid;                       // offset 8
    uint32_t cleanDetach;               // offset 12 (0 = active/crashed, 1 = clean)
    uint64_t processCreateTime100ns;    // offset 16 (FILETIME uint64)
    uint32_t lastStage;                 // offset 24 (FlightStage)
    uint32_t failureStage;              // offset 28 (FlightStage)
    uint32_t stereoTier;                // offset 32 (0=Unknown,1=T0..5=T4)
    uint32_t adapterState;              // offset 36 (0=Disabled,1=Loaded,2=Active,3=Faulted,4=Tripped)
    uint64_t activeFeaturesMask;        // offset 40 (FlightFeatureBits)
    uint32_t lastHardwareExceptionCode; // offset 48 (NTSTATUS / Win32 exception)
    int32_t lastDeviceRemovedHr;        // offset 52 (HRESULT)
    uint64_t lastFramePoseId;           // offset 56
    uint64_t updatedAtUtcMs;            // offset 64
    uint32_t sequence;                  // offset 72
    uint32_t reserved[13];              // offset 76..127 (total = 128 bytes)
};

static_assert(std::is_trivially_copyable_v<FlightRecorderRecord>, "FlightRecorderRecord must be trivial C POD");
static_assert(sizeof(FlightRecorderRecord) == 128, "FlightRecorderRecord must stay exactly 128 bytes");

// File-backed memory-mapped breadcrumb writer for crash-surviving runtime stage tracking.
class FlightRecorder {
public:
    FlightRecorder() = default;
    ~FlightRecorder();

    FlightRecorder(const FlightRecorder&) = delete;
    FlightRecorder& operator=(const FlightRecorder&) = delete;

    bool Open(const std::wstring& filePath, uint32_t pid, uint64_t processCreateTime100ns = 0);
    void Close();

    bool IsOpen() const { return m_view != nullptr; }
    const std::wstring& GetFilePath() const { return m_filePath; }

    // Lock-free update methods (safe from worker threads, VEH, and loader lock when flushView == false).
    void RecordStage(FlightStage stage);
    void RecordFailure(FlightStage failureStage, uint32_t hardwareExceptionCode = 0, int32_t deviceRemovedHr = 0);
    void SetActiveFeaturesMask(uint64_t mask);
    void SetStereoTier(uint32_t tier);
    void SetAdapterState(uint32_t state);
    void SetLastFramePoseId(uint64_t framePoseId);
    void MarkCleanDetach(bool flushView = true);

    static std::wstring BuildDefaultBreadcrumbPath(uint32_t pid);
    static uint64_t QueryCurrentProcessCreateTime100ns();
    static bool ReadFromFile(const std::wstring& filePath, FlightRecorderRecord& outRecord);
    static const char* StageToString(FlightStage stage);

private:
    void TouchTimestampAndSequence() noexcept;

    void* m_fileHandle = nullptr;
    void* m_mappingHandle = nullptr;
    FlightRecorderRecord* m_view = nullptr;
    std::atomic<uint32_t> m_sequence{0};
    std::wstring m_filePath;
};

} // namespace vrinject
