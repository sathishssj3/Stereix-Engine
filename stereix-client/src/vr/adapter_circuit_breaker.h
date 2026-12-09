#pragma once

#include "stereix/engine_adapter_abi.h"
#include <cstdint>

namespace vrinject {

enum class AdapterBreakerState : uint32_t {
    Disabled = 0,
    Active = 1,
    Faulted = 2,
    Tripped = 3,
};

// Versioned C ABI v2 adapter wrapper with v1 migration shim, fault isolation (SEH/C++),
// and a 3-fault session circuit breaker that cleanly restores original game state when tripped.
class AdapterCircuitBreaker {
public:
    static constexpr uint32_t kMaxFaultsBeforeTrip = 3u;

    AdapterCircuitBreaker() = default;
    ~AdapterCircuitBreaker();

    AdapterCircuitBreaker(const AdapterCircuitBreaker&) = delete;
    AdapterCircuitBreaker& operator=(const AdapterCircuitBreaker&) = delete;

    // Attaches a v2 adapter after validating struct_size, abi_major == 2, and required callbacks.
    bool AttachV2(const IStereixEngineAdapterV2* adapter);

    // Queries STEREIX_IFACE_ENGINE_ADAPTER_V2 (2.0) via get_interface and attaches cleanly.
    bool AttachFromQuery(StereixGetInterfaceFn getInterfaceFn);

    // In-process v1 -> v2 shim so existing v1 Layer 2 adapters run safely behind the breaker.
    bool AttachV1WithShim(const IStereixEngineAdapter* v1Adapter);

    // Fault-guarded frame update. After 3 faults in one session, trips to Tripped,
    // runs RestoreOriginalState, and returns false on all subsequent calls until detached.
    bool InvokeFrameUpdate(const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);

    // Optional synchronized sequential eye callback (T1 Sync Seq).
    bool InvokeSyncSequentialEyePass(uint32_t eyeIndex, uint32_t freezeSimulation);

    void RestoreAndDetach();

    bool IsAttached() const { return m_attached; }
    bool IsTripped() const { return m_state == AdapterBreakerState::Tripped; }
    bool IsUsingV1Shim() const { return m_usingV1Shim; }
    AdapterBreakerState GetState() const { return m_state; }
    uint32_t GetFaultCount() const { return m_faultCount; }
    uint32_t GetSupportedCapabilities() const { return m_descriptor.supportedCapabilities; }
    const StereixAdapterDescriptor& GetDescriptor() const { return m_descriptor; }
    const void* GetActiveUserContext() const { return m_attached ? m_adapterV2.userContext : nullptr; }

    static const char* StateName(AdapterBreakerState state);

private:
    void RecordFaultAndMaybeTrip(const char* stageName);

    IStereixEngineAdapterV2 m_adapterV2{};
    StereixAdapterDescriptor m_descriptor{};
    AdapterBreakerState m_state = AdapterBreakerState::Disabled;
    uint32_t m_faultCount = 0u;
    bool m_attached = false;
    bool m_usingV1Shim = false;
};

} // namespace vrinject
