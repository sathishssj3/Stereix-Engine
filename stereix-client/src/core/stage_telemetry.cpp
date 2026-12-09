#include "core/stage_telemetry.h"

#include <nlohmann/json.hpp>

namespace vrinject {
namespace {

const char* ConsentModeToToken(TelemetryConsentMode mode) {
    switch (mode) {
        case TelemetryConsentMode::LocalDiagnosticsOnly: return "local_only";
        case TelemetryConsentMode::OptInRemoteStageUpload: return "opt_in_remote";
        case TelemetryConsentMode::Disabled:
        default:
            return "disabled";
    }
}

const char* StageToToken(TelemetryStage stage) {
    switch (stage) {
        case TelemetryStage::DllAttach: return "dll_attach";
        case TelemetryStage::Init: return "init";
        case TelemetryStage::HooksActive: return "hooks_active";
        case TelemetryStage::Running: return "running";
        case TelemetryStage::Teardown: return "teardown";
        case TelemetryStage::Error: return "error";
        case TelemetryStage::None:
        default:
            return "none";
    }
}

const char* FailureStageToToken(TelemetryFailureStage stage) {
    switch (stage) {
        case TelemetryFailureStage::PolicyDenied: return "policy_denied";
        case TelemetryFailureStage::AntiCheatBlocked: return "anticheat_blocked";
        case TelemetryFailureStage::HookInstallFailed: return "hook_install_failed";
        case TelemetryFailureStage::OpenXrInitFailed: return "openxr_init_failed";
        case TelemetryFailureStage::DeviceRemoved: return "device_removed";
        case TelemetryFailureStage::HardwareFault: return "hardware_fault";
        case TelemetryFailureStage::AdapterTripped: return "adapter_tripped";
        case TelemetryFailureStage::None:
        default:
            return "none";
    }
}

const char* ExitClassToToken(TelemetryExitClass exitClass) {
    switch (exitClass) {
        case TelemetryExitClass::CleanExit: return "clean_exit";
        case TelemetryExitClass::CrashNtstatus: return "crash_ntstatus";
        case TelemetryExitClass::CrashMinidump: return "crash_minidump";
        case TelemetryExitClass::CrashBreadcrumb: return "crash_breadcrumb";
        case TelemetryExitClass::ManualKill: return "manual_kill";
        case TelemetryExitClass::Unknown:
        default:
            return "unknown";
    }
}

const char* StereoTierToToken(TelemetryStereoTier tier) {
    switch (tier) {
        case TelemetryStereoTier::T0_Native: return "t0_native";
        case TelemetryStereoTier::T1_SyncSeq: return "t1_sync_seq";
        case TelemetryStereoTier::T2_AER: return "t2_aer";
        case TelemetryStereoTier::T3_OSR: return "t3_osr";
        case TelemetryStereoTier::T4_Mono: return "t4_mono";
        case TelemetryStereoTier::Unknown:
        default:
            return "unknown";
    }
}

const char* VrsModeToToken(TelemetryVrsMode mode) {
    switch (mode) {
        case TelemetryVrsMode::Tier1: return "tier1";
        case TelemetryVrsMode::Tier2_FFR: return "tier2_ffr";
        case TelemetryVrsMode::Off:
        default:
            return "off";
    }
}

const char* AdapterStateToToken(TelemetryAdapterState state) {
    switch (state) {
        case TelemetryAdapterState::Loaded: return "loaded";
        case TelemetryAdapterState::Active: return "active";
        case TelemetryAdapterState::Faulted: return "faulted";
        case TelemetryAdapterState::Tripped: return "tripped";
        case TelemetryAdapterState::Disabled:
        default:
            return "disabled";
    }
}

const char* GpuVendorToToken(TelemetryGpuVendor vendor) {
    switch (vendor) {
        case TelemetryGpuVendor::Nvidia: return "nvidia";
        case TelemetryGpuVendor::Amd: return "amd";
        case TelemetryGpuVendor::Intel: return "intel";
        case TelemetryGpuVendor::Unknown:
        default:
            return "unknown";
    }
}

const char* VramClassToToken(TelemetryVramClass vram) {
    switch (vram) {
        case TelemetryVramClass::Tight_Under6GiB: return "tight_under_6gib";
        case TelemetryVramClass::Mid_6To10GiB: return "mid_6_to_10gib";
        case TelemetryVramClass::High_10GiBPlus: return "high_10gib_plus";
        case TelemetryVramClass::Unknown:
        default:
            return "unknown";
    }
}

const char* RuntimeToToken(TelemetryOpenXrRuntime rt) {
    switch (rt) {
        case TelemetryOpenXrRuntime::Oculus: return "oculus";
        case TelemetryOpenXrRuntime::SteamVR: return "steamvr";
        case TelemetryOpenXrRuntime::VirtualDesktop: return "virtual_desktop";
        case TelemetryOpenXrRuntime::WMR: return "wmr";
        case TelemetryOpenXrRuntime::MetaSimulator: return "meta_simulator";
        case TelemetryOpenXrRuntime::Other: return "other";
        case TelemetryOpenXrRuntime::Unknown:
        default:
            return "unknown";
    }
}

} // namespace

bool IsValidBuildKey(const std::string& buildKey) {
    // Strictly 64 lowercase hex characters followed by ':' and 1..20 ASCII digits.
    if (buildKey.size() < 66 || buildKey.size() > 85) {
        return false;
    }
    if (buildKey[64] != ':') {
        return false;
    }
    for (size_t i = 0; i < 64; ++i) {
        const unsigned char c = static_cast<unsigned char>(buildKey[i]);
        const bool isLowerHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!isLowerHex) {
            return false;
        }
    }
    for (size_t i = 65; i < buildKey.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(buildKey[i]);
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

TelemetryConsentMode ResolveConsentMode(const VRConfig& cfg, bool remoteUploadOptIn) {
    if (!cfg.enableStageTelemetry) {
        return TelemetryConsentMode::Disabled;
    }
    return remoteUploadOptIn
        ? TelemetryConsentMode::OptInRemoteStageUpload
        : TelemetryConsentMode::LocalDiagnosticsOnly;
}

uint32_t QuantizeSessionDurationBucket(uint32_t sessionDurationSec) {
    if (sessionDurationSec == 0u) return 0u;
    if (sessionDurationSec < 60u) return 10u;
    if (sessionDurationSec < 300u) return 60u;
    if (sessionDurationSec < 1800u) return 300u;
    if (sessionDurationSec < 3600u) return 1800u;
    return 3600u;
}

bool SerializeStageTelemetryJson(
    const StageTelemetryEvent& ev,
    TelemetryConsentMode consent,
    std::string& outJson) {
    outJson.clear();
    if (consent == TelemetryConsentMode::Disabled) {
        return false;
    }
    if (!ev.buildKey.empty() && !IsValidBuildKey(ev.buildKey)) {
        return false;
    }

    nlohmann::json payload;
    payload["schemaVersion"] = 1;
    payload["consentScope"] = ConsentModeToToken(consent);
    payload["stage"] = StageToToken(ev.stage);
    payload["failureStage"] = FailureStageToToken(ev.failureStage);
    payload["exitClass"] = ExitClassToToken(ev.exitClass);
    payload["stereoTier"] = StereoTierToToken(ev.stereoTier);
    payload["vrsMode"] = VrsModeToToken(ev.vrsMode);
    payload["adapterState"] = AdapterStateToToken(ev.adapterState);
    payload["gpuVendor"] = GpuVendorToToken(ev.gpuVendor);
    payload["vramClass"] = VramClassToToken(ev.vramClass);
    payload["openxrRuntime"] = RuntimeToToken(ev.openxrRuntime);
    payload["durationBucketSec"] = QuantizeSessionDurationBucket(ev.sessionDurationSec);
    payload["buildKey"] = ev.buildKey.empty() ? "unindexed" : ev.buildKey;

    outJson = payload.dump();
    return true;
}

} // namespace vrinject
