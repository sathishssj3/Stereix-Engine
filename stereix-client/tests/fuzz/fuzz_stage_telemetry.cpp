#include <cstdint>
#include <string>

#include "core/stage_telemetry.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size < 10u) {
        return 0;
    }

    vrinject::StageTelemetryEvent ev{};
    ev.stage = static_cast<vrinject::TelemetryStage>(data[0] % 8u);
    ev.failureStage = static_cast<vrinject::TelemetryFailureStage>(data[1] % 9u);
    ev.exitClass = static_cast<vrinject::TelemetryExitClass>(data[2] % 7u);
    ev.stereoTier = static_cast<vrinject::TelemetryStereoTier>(data[3] % 7u);
    ev.vrsMode = static_cast<vrinject::TelemetryVrsMode>(data[4] % 4u);
    ev.adapterState = static_cast<vrinject::TelemetryAdapterState>(data[5] % 6u);
    ev.gpuVendor = static_cast<vrinject::TelemetryGpuVendor>(data[6] % 5u);
    ev.vramClass = static_cast<vrinject::TelemetryVramClass>(data[7] % 5u);
    ev.openxrRuntime = static_cast<vrinject::TelemetryOpenXrRuntime>(data[8] % 8u);
    ev.sessionDurationSec = static_cast<uint32_t>(data[9]) * 60u;

    if (size > 10u) {
        const size_t keyLen = (size - 10u > 128u) ? 128u : (size - 10u);
        ev.buildKey.assign(reinterpret_cast<const char*>(data + 10u), keyLen);
    }

    const auto consent = static_cast<vrinject::TelemetryConsentMode>(data[0] % 3u);
    std::string outJson;
    (void)vrinject::SerializeStageTelemetryJson(ev, consent, outJson);
    (void)vrinject::IsValidBuildKey(ev.buildKey);
    return 0;
}
