#pragma once

#include <cstdint>
#include <string>
#include "core/config_manager.h"

namespace vrinject {

enum class TelemetryConsentMode : uint32_t {
    Disabled = 0,
    LocalDiagnosticsOnly = 1,
    OptInRemoteStageUpload = 2,
};

enum class TelemetryStage : uint32_t {
    None = 0,
    DllAttach = 1,
    Init = 2,
    HooksActive = 3,
    Running = 4,
    Teardown = 5,
    Error = 6,
};

enum class TelemetryFailureStage : uint32_t {
    None = 0,
    PolicyDenied = 1,
    AntiCheatBlocked = 2,
    HookInstallFailed = 3,
    OpenXrInitFailed = 4,
    DeviceRemoved = 5,
    HardwareFault = 6,
    AdapterTripped = 7,
};

enum class TelemetryExitClass : uint32_t {
    Unknown = 0,
    CleanExit = 1,
    CrashNtstatus = 2,
    CrashMinidump = 3,
    CrashBreadcrumb = 4,
    ManualKill = 5,
};

enum class TelemetryStereoTier : uint32_t {
    Unknown = 0,
    T0_Native = 1,
    T1_SyncSeq = 2,
    T2_AER = 3,
    T3_OSR = 4,
    T4_Mono = 5,
};

enum class TelemetryVrsMode : uint32_t {
    Off = 0,
    Tier1 = 1,
    Tier2_FFR = 2,
};

enum class TelemetryAdapterState : uint32_t {
    Disabled = 0,
    Loaded = 1,
    Active = 2,
    Faulted = 3,
    Tripped = 4,
};

enum class TelemetryGpuVendor : uint32_t {
    Unknown = 0,
    Nvidia = 1,
    Amd = 2,
    Intel = 3,
};

enum class TelemetryVramClass : uint32_t {
    Unknown = 0,
    Tight_Under6GiB = 1,
    Mid_6To10GiB = 2,
    High_10GiBPlus = 3,
};

enum class TelemetryOpenXrRuntime : uint32_t {
    Unknown = 0,
    Oculus = 1,
    SteamVR = 2,
    VirtualDesktop = 3,
    WMR = 4,
    MetaSimulator = 5,
    Other = 6,
};

struct StageTelemetryEvent {
    TelemetryStage stage = TelemetryStage::None;
    TelemetryFailureStage failureStage = TelemetryFailureStage::None;
    TelemetryExitClass exitClass = TelemetryExitClass::Unknown;
    TelemetryStereoTier stereoTier = TelemetryStereoTier::Unknown;
    TelemetryVrsMode vrsMode = TelemetryVrsMode::Off;
    TelemetryAdapterState adapterState = TelemetryAdapterState::Disabled;
    TelemetryGpuVendor gpuVendor = TelemetryGpuVendor::Unknown;
    TelemetryVramClass vramClass = TelemetryVramClass::Unknown;
    TelemetryOpenXrRuntime openxrRuntime = TelemetryOpenXrRuntime::Unknown;
    uint32_t sessionDurationSec = 0u;
    std::string buildKey; // Must be empty or strictly validated ^[0-9a-f]{64}:[0-9]+$
};

bool IsValidBuildKey(const std::string& buildKey);
TelemetryConsentMode ResolveConsentMode(const VRConfig& cfg, bool remoteUploadOptIn = false);
uint32_t QuantizeSessionDurationBucket(uint32_t sessionDurationSec);

// Serializes an enum-only JSON payload with zero free-text fields.
// Fails closed (returns false and clears outJson) if consent is Disabled or buildKey is invalid.
bool SerializeStageTelemetryJson(
    const StageTelemetryEvent& ev,
    TelemetryConsentMode consent,
    std::string& outJson);

} // namespace vrinject
