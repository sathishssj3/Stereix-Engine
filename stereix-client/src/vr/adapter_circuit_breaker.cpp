#include "vr/adapter_circuit_breaker.h"

#include "core/logger.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstring>

namespace vrinject {
namespace {

bool GuardedProbeCapabilities(
    const IStereixEngineAdapterV2* adapter,
    StereixAdapterDescriptor* outDesc) noexcept
{
    if (!adapter || !adapter->ProbeCapabilities || !outDesc) {
        return false;
    }
    __try {
        return adapter->ProbeCapabilities(adapter->userContext, outDesc) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GuardedOnFrameUpdate(
    const IStereixEngineAdapterV2* adapter,
    const StereixAdapterFrameInput* input,
    StereixAdapterFrameOutput* output) noexcept
{
    if (!adapter || !adapter->OnFrameUpdate || !input || !output) {
        return false;
    }
    __try {
        return adapter->OnFrameUpdate(adapter->userContext, input, output) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GuardedOnSyncSequentialEyePass(
    const IStereixEngineAdapterV2* adapter,
    uint32_t eyeIndex,
    uint32_t freezeSimulation) noexcept
{
    if (!adapter || !adapter->OnSyncSequentialEyePass) {
        return false;
    }
    __try {
        return adapter->OnSyncSequentialEyePass(adapter->userContext, eyeIndex, freezeSimulation) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GuardedRestoreOriginalState(const IStereixEngineAdapterV2* adapter) noexcept {
    if (!adapter || !adapter->RestoreOriginalState) {
        return true;
    }
    __try {
        adapter->RestoreOriginalState(adapter->userContext);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GuardedShutdown(const IStereixEngineAdapterV2* adapter) noexcept {
    if (!adapter || !adapter->Shutdown) {
        return true;
    }
    __try {
        adapter->Shutdown(adapter->userContext);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GuardedGetInterface(
    StereixGetInterfaceFn fn,
    const char* id,
    uint32_t major,
    uint32_t minor,
    void** outIface) noexcept
{
    if (!fn || !id || !outIface) {
        return false;
    }
    __try {
        return fn(id, major, minor, outIface) == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

AdapterCircuitBreaker::~AdapterCircuitBreaker() {
    RestoreAndDetach();
}

bool AdapterCircuitBreaker::AttachV2(const IStereixEngineAdapterV2* adapter) {
    RestoreAndDetach();
    if (!adapter) {
        return false;
    }
    if (adapter->header.struct_size < sizeof(IStereixEngineAdapterV2) ||
        adapter->header.abi_major != STEREIX_ADAPTER_ABI_MAJOR) {
        LOG_WARN("AdapterCircuitBreaker: Rejected adapter (struct_size=%u, abi_major=%u, expected=%u).",
                 adapter->header.struct_size, adapter->header.abi_major, STEREIX_ADAPTER_ABI_MAJOR);
        return false;
    }
    if (!adapter->ProbeCapabilities || !adapter->OnFrameUpdate || !adapter->RestoreOriginalState) {
        LOG_WARN("AdapterCircuitBreaker: Rejected v2 adapter with missing required callbacks.");
        return false;
    }

    StereixAdapterDescriptor desc{};
    desc.structSize = sizeof(StereixAdapterDescriptor);
    desc.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    if (!GuardedProbeCapabilities(adapter, &desc)) {
        LOG_INFO("AdapterCircuitBreaker: Adapter ProbeCapabilities returned unavailable.");
        return false;
    }

    m_adapterV2 = *adapter;
    m_descriptor = desc;
    m_faultCount = 0u;
    m_attached = true;
    m_usingV1Shim = false;
    m_state = AdapterBreakerState::Active;
    return true;
}

bool AdapterCircuitBreaker::AttachFromQuery(StereixGetInterfaceFn getInterfaceFn) {
    if (!getInterfaceFn) {
        return false;
    }
    void* rawIface = nullptr;
    if (!GuardedGetInterface(getInterfaceFn, STEREIX_IFACE_ENGINE_ADAPTER_V2,
                             STEREIX_ADAPTER_ABI_MAJOR, STEREIX_ADAPTER_ABI_MINOR, &rawIface) ||
        !rawIface) {
        LOG_WARN("AdapterCircuitBreaker: get_interface('%s', %u.%u) refused or unavailable.",
                 STEREIX_IFACE_ENGINE_ADAPTER_V2, STEREIX_ADAPTER_ABI_MAJOR, STEREIX_ADAPTER_ABI_MINOR);
        return false;
    }
    return AttachV2(static_cast<const IStereixEngineAdapterV2*>(rawIface));
}

bool AdapterCircuitBreaker::AttachV1WithShim(const IStereixEngineAdapter* v1Adapter) {
    RestoreAndDetach();
    if (!v1Adapter ||
        v1Adapter->structSize != sizeof(IStereixEngineAdapter) ||
        v1Adapter->abiVersion != STEREIX_ADAPTER_ABI_VERSION ||
        !v1Adapter->ProbeCapabilities ||
        !v1Adapter->OnFrameUpdate ||
        !v1Adapter->RestoreOriginalState) {
        LOG_WARN("AdapterCircuitBreaker: Rejected invalid or ABI-mismatched v1 engine adapter.");
        return false;
    }

    IStereixEngineAdapterV2 shimmed{};
    shimmed.header.struct_size = sizeof(IStereixEngineAdapterV2);
    shimmed.header.abi_major = STEREIX_ADAPTER_ABI_MAJOR;
    shimmed.header.abi_minor = STEREIX_ADAPTER_ABI_MINOR;
    shimmed.userContext = v1Adapter->userContext;
    shimmed.ProbeCapabilities = v1Adapter->ProbeCapabilities;
    shimmed.OnFrameUpdate = v1Adapter->OnFrameUpdate;
    shimmed.RestoreOriginalState = v1Adapter->RestoreOriginalState;
    shimmed.Shutdown = v1Adapter->Shutdown;
    shimmed.OnSyncSequentialEyePass = nullptr;

    if (!AttachV2(&shimmed)) {
        return false;
    }
    m_usingV1Shim = true;
    return true;
}

void AdapterCircuitBreaker::RecordFaultAndMaybeTrip(const char* stageName) {
    ++m_faultCount;
    if (m_faultCount >= kMaxFaultsBeforeTrip) {
        m_state = AdapterBreakerState::Tripped;
        LOG_ERROR("AdapterCircuitBreaker: Adapter '%s' faulted %u/%u times in %s — TRIPPED circuit breaker, restoring original game state and falling back to Layer 1.",
                  m_descriptor.adapterName[0] ? m_descriptor.adapterName : "unknown",
                  m_faultCount,
                  kMaxFaultsBeforeTrip,
                  stageName ? stageName : "update");
        GuardedRestoreOriginalState(&m_adapterV2);
    } else {
        m_state = AdapterBreakerState::Faulted;
        LOG_WARN("AdapterCircuitBreaker: Adapter fault #%u/%u during %s.",
                 m_faultCount,
                 kMaxFaultsBeforeTrip,
                 stageName ? stageName : "update");
    }
}

bool AdapterCircuitBreaker::InvokeFrameUpdate(
    const StereixAdapterFrameInput* input,
    StereixAdapterFrameOutput* output)
{
    if (!m_attached || m_state == AdapterBreakerState::Tripped || !input || !output) {
        return false;
    }

    if (GuardedOnFrameUpdate(&m_adapterV2, input, output)) {
        m_state = AdapterBreakerState::Active;
        return true;
    }

    RecordFaultAndMaybeTrip("OnFrameUpdate");
    return false;
}

bool AdapterCircuitBreaker::InvokeSyncSequentialEyePass(uint32_t eyeIndex, uint32_t freezeSimulation) {
    if (!m_attached || m_state == AdapterBreakerState::Tripped || !m_adapterV2.OnSyncSequentialEyePass) {
        return false;
    }
    if (GuardedOnSyncSequentialEyePass(&m_adapterV2, eyeIndex, freezeSimulation)) {
        return true;
    }
    RecordFaultAndMaybeTrip("OnSyncSequentialEyePass");
    return false;
}

void AdapterCircuitBreaker::RestoreAndDetach() {
    if (!m_attached) {
        m_state = AdapterBreakerState::Disabled;
        return;
    }
    if (m_state != AdapterBreakerState::Tripped) {
        GuardedRestoreOriginalState(&m_adapterV2);
    }
    GuardedShutdown(&m_adapterV2);

    std::memset(&m_adapterV2, 0, sizeof(m_adapterV2));
    std::memset(&m_descriptor, 0, sizeof(m_descriptor));
    m_attached = false;
    m_usingV1Shim = false;
    m_faultCount = 0u;
    m_state = AdapterBreakerState::Disabled;
}

const char* AdapterCircuitBreaker::StateName(AdapterBreakerState state) {
    switch (state) {
        case AdapterBreakerState::Active: return "Active";
        case AdapterBreakerState::Faulted: return "Faulted";
        case AdapterBreakerState::Tripped: return "Tripped";
        case AdapterBreakerState::Disabled:
        default:
            return "Disabled";
    }
}

} // namespace vrinject
