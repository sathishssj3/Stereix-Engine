#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "core/flight_recorder.h"
#include "core/stage_telemetry.h"
#include "rendering/dx12/dx12_depth_heuristics.h"
#include "stereix/engine_adapter_abi.h"
#include "vr/adapter_circuit_breaker.h"
#include "vr/vr_session_orchestrator.h"

namespace {

using namespace vrinject;

struct MockAdapterState {
    uint32_t capabilities = STEREIX_CAP_CAMERA_READ | STEREIX_CAP_CAMERA_WRITE_6DOF;
    int probeResult = 1;
    int updateResult = 1;
    bool raiseAccessViolationOnUpdate = false;
    int syncPassResult = 1;
    uint32_t probeCalls = 0;
    uint32_t updateCalls = 0;
    uint32_t syncPassCalls = 0;
    uint32_t restoreCalls = 0;
    uint32_t shutdownCalls = 0;
};

int MockProbeCapabilities(void* ctx, StereixAdapterDescriptor* outDesc) {
    auto* state = static_cast<MockAdapterState*>(ctx);
    if (!state || !outDesc) return 0;
    ++state->probeCalls;
    outDesc->structSize = sizeof(StereixAdapterDescriptor);
    outDesc->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    strncpy_s(outDesc->adapterName, "MockTestAdapter", _TRUNCATE);
    strncpy_s(outDesc->engineFamily, "TestEngine", _TRUNCATE);
    outDesc->supportedCapabilities = state->capabilities;
    return state->probeResult;
}

int MockOnFrameUpdate(
    void* ctx,
    const StereixAdapterFrameInput* input,
    StereixAdapterFrameOutput* output)
{
    auto* state = static_cast<MockAdapterState*>(ctx);
    if (!state || !input || !output) return 0;
    ++state->updateCalls;
    if (state->raiseAccessViolationOnUpdate) {
        ::RaiseException(EXCEPTION_ACCESS_VIOLATION, 0u, 0u, nullptr);
    }
    output->structSize = sizeof(StereixAdapterFrameOutput);
    output->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    output->activeCapabilities = state->capabilities;
    return state->updateResult;
}

int MockOnSyncSequentialEyePass(
    void* ctx,
    uint32_t /*eyeIndex*/,
    uint32_t /*freezeSimulation*/)
{
    auto* state = static_cast<MockAdapterState*>(ctx);
    if (!state) return 0;
    ++state->syncPassCalls;
    return state->syncPassResult;
}

void MockRestoreOriginalState(void* ctx) {
    auto* state = static_cast<MockAdapterState*>(ctx);
    if (state) {
        ++state->restoreCalls;
    }
}

void MockShutdown(void* ctx) {
    auto* state = static_cast<MockAdapterState*>(ctx);
    if (state) {
        ++state->shutdownCalls;
    }
}

IStereixEngineAdapterV2 BuildValidV2(MockAdapterState& state) {
    IStereixEngineAdapterV2 v2{};
    v2.header.struct_size = sizeof(IStereixEngineAdapterV2);
    v2.header.abi_major = STEREIX_ADAPTER_ABI_MAJOR;
    v2.header.abi_minor = STEREIX_ADAPTER_ABI_MINOR;
    v2.userContext = &state;
    v2.ProbeCapabilities = &MockProbeCapabilities;
    v2.OnFrameUpdate = &MockOnFrameUpdate;
    v2.RestoreOriginalState = &MockRestoreOriginalState;
    v2.Shutdown = &MockShutdown;
    v2.OnSyncSequentialEyePass = &MockOnSyncSequentialEyePass;
    return v2;
}

IStereixEngineAdapterV2 g_queryTarget{};

int MockGetInterface(
    const char* interfaceId,
    uint32_t abiMajor,
    uint32_t /*abiMinor*/,
    void** outInterface)
{
    if (!interfaceId || !outInterface) return 0;
    if (std::strcmp(interfaceId, STEREIX_IFACE_ENGINE_ADAPTER_V2) != 0 ||
        abiMajor != STEREIX_ADAPTER_ABI_MAJOR) {
        *outInterface = nullptr;
        return 0;
    }
    *outInterface = &g_queryTarget;
    return 1;
}

TEST(M4AbiV2AndDepthTest, CircuitBreakerRejectsMismatchedMajorOrUndersizedStruct) {
    MockAdapterState state;
    AdapterCircuitBreaker breaker;

    EXPECT_FALSE(breaker.AttachV2(nullptr));

    IStereixEngineAdapterV2 badSize = BuildValidV2(state);
    badSize.header.struct_size = sizeof(StereixInterfaceHeader);
    EXPECT_FALSE(breaker.AttachV2(&badSize));
    EXPECT_FALSE(breaker.IsAttached());

    IStereixEngineAdapterV2 badMajor = BuildValidV2(state);
    badMajor.header.abi_major = 99u;
    EXPECT_FALSE(breaker.AttachV2(&badMajor));

    IStereixEngineAdapterV2 missingCb = BuildValidV2(state);
    missingCb.RestoreOriginalState = nullptr;
    EXPECT_FALSE(breaker.AttachV2(&missingCb));

    // Query handshake refuses mismatched major gracefully.
    g_queryTarget = BuildValidV2(state);
    g_queryTarget.header.abi_major = 1u;
    EXPECT_FALSE(breaker.AttachFromQuery(&MockGetInterface));

    // Valid query succeeds and exposes SyncSeq capability.
    state.capabilities |= STEREIX_CAP_SYNC_SEQUENTIAL;
    g_queryTarget = BuildValidV2(state);
    ASSERT_TRUE(breaker.AttachFromQuery(&MockGetInterface));
    EXPECT_TRUE(breaker.IsAttached());
    EXPECT_FALSE(breaker.IsUsingV1Shim());
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Active);
    EXPECT_NE((breaker.GetSupportedCapabilities() & STEREIX_CAP_SYNC_SEQUENTIAL), 0u);
    EXPECT_TRUE(breaker.InvokeSyncSequentialEyePass(0u, 1u));
    EXPECT_EQ(state.syncPassCalls, 1u);

    breaker.RestoreAndDetach();
    EXPECT_EQ(state.restoreCalls, 1u);
    EXPECT_EQ(state.shutdownCalls, 1u);
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Disabled);
}

TEST(M4AbiV2AndDepthTest, V1AdapterMigratesCleanlyThroughV2ShimAndOrchestrator) {
    MockAdapterState state;
    IStereixEngineAdapter v1{};
    v1.structSize = sizeof(IStereixEngineAdapter);
    v1.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    v1.userContext = &state;
    v1.ProbeCapabilities = &MockProbeCapabilities;
    v1.OnFrameUpdate = &MockOnFrameUpdate;
    v1.RestoreOriginalState = &MockRestoreOriginalState;
    v1.Shutdown = &MockShutdown;

    AdapterCircuitBreaker breaker;
    ASSERT_TRUE(breaker.AttachV1WithShim(&v1));
    EXPECT_TRUE(breaker.IsAttached());
    EXPECT_TRUE(breaker.IsUsingV1Shim());

    StereixAdapterFrameInput input{};
    StereixAdapterFrameOutput output{};
    EXPECT_TRUE(breaker.InvokeFrameUpdate(&input, &output));
    EXPECT_EQ(state.updateCalls, 1u);

    // Optional v2 SyncSeq callback is null under v1 shim; must safely return false without faulting.
    EXPECT_FALSE(breaker.InvokeSyncSequentialEyePass(0u, 1u));
    EXPECT_EQ(breaker.GetFaultCount(), 0u);
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Active);
    breaker.RestoreAndDetach();

    // Orchestrator v1 and v2 registration paths both attach cleanly.
    VrSessionOrchestrator orch;
    EXPECT_TRUE(orch.RegisterAdapter(&v1));
    IStereixEngineAdapterV2 v2 = BuildValidV2(state);
    EXPECT_TRUE(orch.RegisterAdapterV2(&v2));
    g_queryTarget = v2;
    EXPECT_TRUE(orch.RegisterAdapterFromQuery(&MockGetInterface));
}

TEST(M4AbiV2AndDepthTest, ThreeFaultCircuitBreakerIsolatesSehCrashAndRestoresOriginalState) {
    MockAdapterState state;
    IStereixEngineAdapterV2 v2 = BuildValidV2(state);

    AdapterCircuitBreaker breaker;
    ASSERT_TRUE(breaker.AttachV2(&v2));

    StereixAdapterFrameInput input{};
    StereixAdapterFrameOutput output{};

    // Fault #1: soft return 0 -> Faulted
    state.updateResult = 0;
    EXPECT_FALSE(breaker.InvokeFrameUpdate(&input, &output));
    EXPECT_EQ(breaker.GetFaultCount(), 1u);
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Faulted);
    EXPECT_EQ(state.restoreCalls, 0u);

    // Fault #2: soft return 0 -> Faulted
    EXPECT_FALSE(breaker.InvokeFrameUpdate(&input, &output));
    EXPECT_EQ(breaker.GetFaultCount(), 2u);
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Faulted);
    EXPECT_EQ(state.restoreCalls, 0u);

    // Fault #3: hardware SEH access violation caught inside GuardedOnFrameUpdate -> Tripped!
    state.raiseAccessViolationOnUpdate = true;
    EXPECT_FALSE(breaker.InvokeFrameUpdate(&input, &output));
    EXPECT_EQ(breaker.GetFaultCount(), 3u);
    EXPECT_TRUE(breaker.IsTripped());
    EXPECT_EQ(breaker.GetState(), AdapterBreakerState::Tripped);
    EXPECT_EQ(state.restoreCalls, 1u);

    // Subsequent calls short-circuit without invoking adapter or re-running RestoreOriginalState.
    const uint32_t callsAtTrip = state.updateCalls;
    state.raiseAccessViolationOnUpdate = false;
    state.updateResult = 1;
    EXPECT_FALSE(breaker.InvokeFrameUpdate(&input, &output));
    EXPECT_EQ(state.updateCalls, callsAtTrip);
}

TEST(M4AbiV2AndDepthTest, Dx12DepthHeuristicsPrefersScenePreClearCopiedDepthOverShadowMaps) {
    constexpr uint32_t kBbW = 1920u;
    constexpr uint32_t kBbH = 1080u;

    DX12DepthCandidateStats shadowMap{};
    shadowMap.resourceKey = 1u;
    shadowMap.width = 2048u;
    shadowMap.height = 2048u;
    shadowMap.drawCallsBeforeClear = 120u;
    shadowMap.verticesBeforeClear = 250000u;
    shadowMap.copiedBeforeClear = true;
    EXPECT_FALSE(ShouldCopyDepthBeforeClear(shadowMap, kBbW, kBbH));

    DX12DepthCandidateStats lowDrawScene{};
    lowDrawScene.resourceKey = 2u;
    lowDrawScene.width = 1920u;
    lowDrawScene.height = 1080u;
    lowDrawScene.drawCallsBeforeClear = 3u;
    lowDrawScene.verticesBeforeClear = 12u;
    lowDrawScene.copiedBeforeClear = false;
    EXPECT_FALSE(ShouldCopyDepthBeforeClear(lowDrawScene, kBbW, kBbH));

    DX12DepthCandidateStats mainDepth{};
    mainDepth.resourceKey = 3u;
    mainDepth.width = 1920u;
    mainDepth.height = 1080u;
    mainDepth.drawCallsBeforeClear = 64u;
    mainDepth.verticesBeforeClear = 180000u;
    mainDepth.copiedBeforeClear = false;
    EXPECT_TRUE(ShouldCopyDepthBeforeClear(mainDepth, kBbW, kBbH));
    mainDepth.copiedBeforeClear = true;
    EXPECT_FALSE(ShouldCopyDepthBeforeClear(mainDepth, kBbW, kBbH));

    std::vector<DX12DepthCandidateStats> candidates{shadowMap, lowDrawScene, mainDepth};
    const DX12DepthCandidateStats* best = SelectBestDepthCandidate(candidates, kBbW, kBbH);
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->resourceKey, 3u);
    EXPECT_GT(ScoreDepthCandidate(mainDepth, kBbW, kBbH), ScoreDepthCandidate(shadowMap, kBbW, kBbH));
}

TEST(M4AbiV2AndDepthTest, DeterministicMutationAuditRejectsInvalidTelemetryAndFlightBuffers) {
    StageTelemetryEvent ev{};
    ev.stage = TelemetryStage::Running;
    ev.stereoTier = TelemetryStereoTier::T2_AER;
    std::string json;

    // Valid empty buildKey succeeds when opt-in.
    EXPECT_TRUE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::LocalDiagnosticsOnly, json));
    EXPECT_NE(json.find("\"stereoTier\":\"t2_aer\""), std::string::npos);

    // Valid 64-hex buildKey + numeric suffix succeeds.
    ev.buildKey = std::string(64, 'a') + ":12345";
    EXPECT_TRUE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::OptInRemoteStageUpload, json));

    // Malformed / injection buildKeys fail closed.
    const std::vector<std::string> badKeys = {
        "../../etc/passwd",
        std::string(64, 'A') + ":1",
        std::string(64, 'a') + ":abc",
        std::string(63, 'a') + ":1",
        std::string(64, 'a') + ":",
        std::string(64, 'a') + ":1\n\"injected\":true",
    };
    for (const auto& bad : badKeys) {
        ev.buildKey = bad;
        EXPECT_FALSE(SerializeStageTelemetryJson(ev, TelemetryConsentMode::LocalDiagnosticsOnly, json));
        EXPECT_TRUE(json.empty());
    }

    // Mutated FlightRecorder files fail validation safely.
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "stereix_m4_fuzz_check";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);
    const std::wstring badPath = (tmpDir / "corrupt_flight.mmf").wstring();

    std::mt19937 rng(0x53545846u);
    for (int iter = 0; iter < 16; ++iter) {
        std::vector<uint8_t> bytes(static_cast<size_t>(iter) * 16u + 8u);
        for (auto& b : bytes) {
            b = static_cast<uint8_t>(rng() & 0xFFu);
        }
        // Guarantee magic bytes never match valid magic accidentally.
        if (bytes.size() >= 4u) {
            bytes[0] = 0xDEu;
            bytes[1] = 0xADu;
        }
        {
            std::ofstream ofs(tmpDir / "corrupt_flight.mmf", std::ios::binary | std::ios::trunc);
            ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        FlightRecorderRecord rec{};
        EXPECT_FALSE(FlightRecorder::ReadFromFile(badPath, rec));
    }

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace
