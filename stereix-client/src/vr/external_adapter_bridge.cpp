#include "vr/external_adapter_bridge.h"
#include "core/logger.h"
#include <atomic>
#include <cstring>

namespace vrinject {

ExternalAdapterBridge::~ExternalAdapterBridge() {
    Shutdown();
}

void ExternalAdapterBridge::Shutdown() {
    if (m_shared) {
        UnmapViewOfFile(m_shared);
        m_shared = nullptr;
    }
    if (m_mappingHandle) {
        CloseHandle(m_mappingHandle);
        m_mappingHandle = nullptr;
    }
    m_connected = false;
    m_staleTicks = 0;
}

bool ExternalAdapterBridge::TryProbeExternalPlugin() {
    if (m_shared && m_connected) return true;

    if (!m_mappingHandle) {
        m_mappingHandle = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, STEREIX_EXTERNAL_BRIDGE_MAP_NAME);
        if (!m_mappingHandle) {
            return false;
        }
    }
    if (!m_shared) {
        m_shared = static_cast<StereixExternalBridgeSharedState_v1*>(
            MapViewOfFile(m_mappingHandle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(StereixExternalBridgeSharedState_v1)));
        if (!m_shared) {
            CloseHandle(m_mappingHandle);
            m_mappingHandle = nullptr;
            return false;
        }
    }

    if (m_shared->magic != STEREIX_EXTERNAL_BRIDGE_MAGIC ||
        m_shared->abiVersion != STEREIX_ADAPTER_ABI_VERSION ||
        m_shared->structSize != sizeof(StereixExternalBridgeSharedState_v1)) {
        return false;
    }

    m_lastPluginHeartbeat = m_shared->pluginHeartbeat;
    m_connected = (m_shared->descriptor.supportedCapabilities != STEREIX_CAP_NONE);
    if (m_connected) {
        LOG_INFO("[FPV] External Layer 2 skeletal/camera bridge connected: %s (%s, caps=0x%08X)",
                 m_shared->descriptor.adapterName,
                 m_shared->descriptor.engineFamily,
                 m_shared->descriptor.supportedCapabilities);
    }
    return m_connected;
}

IStereixEngineAdapter ExternalAdapterBridge::MakeCAbiAdapter() {
    IStereixEngineAdapter a{};
    a.structSize = sizeof(IStereixEngineAdapter);
    a.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    a.userContext = this;
    a.ProbeCapabilities = &ExternalAdapterBridge::StaticProbeCapabilities;
    a.OnFrameUpdate = &ExternalAdapterBridge::StaticOnFrameUpdate;
    a.RestoreOriginalState = &ExternalAdapterBridge::StaticRestoreOriginalState;
    a.Shutdown = &ExternalAdapterBridge::StaticShutdown;
    return a;
}

int ExternalAdapterBridge::StaticProbeCapabilities(void* ctx, StereixAdapterDescriptor* outDesc) {
    return ctx ? static_cast<ExternalAdapterBridge*>(ctx)->ProbeCapabilitiesImpl(outDesc) : 0;
}

int ExternalAdapterBridge::StaticOnFrameUpdate(void* ctx, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output) {
    return ctx ? static_cast<ExternalAdapterBridge*>(ctx)->OnFrameUpdateImpl(input, output) : 0;
}

void ExternalAdapterBridge::StaticRestoreOriginalState(void* ctx) {
    if (ctx) static_cast<ExternalAdapterBridge*>(ctx)->RestoreOriginalStateImpl();
}

void ExternalAdapterBridge::StaticShutdown(void* ctx) {
    if (ctx) static_cast<ExternalAdapterBridge*>(ctx)->Shutdown();
}

int ExternalAdapterBridge::ProbeCapabilitiesImpl(StereixAdapterDescriptor* outDesc) {
    if (!outDesc || outDesc->structSize != sizeof(StereixAdapterDescriptor) ||
        outDesc->abiVersion != STEREIX_ADAPTER_ABI_VERSION) {
        return 0;
    }
    if (!TryProbeExternalPlugin() || !m_shared) {
        return 0;
    }
    *outDesc = m_shared->descriptor;
    outDesc->structSize = sizeof(StereixAdapterDescriptor);
    outDesc->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    return 1;
}

int ExternalAdapterBridge::OnFrameUpdateImpl(const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output) {
    if (!input || !output || !m_shared || !m_connected) return 0;

    m_shared->frameInput = *input;
    std::atomic_thread_fence(std::memory_order_release);
    m_shared->hostHeartbeat = static_cast<uint32_t>(input->frameIndex);

    const uint32_t hb = m_shared->pluginHeartbeat;
    if (hb == m_lastPluginHeartbeat) {
        ++m_staleTicks;
    } else {
        m_lastPluginHeartbeat = hb;
        m_staleTicks = 0;
    }

    if (m_staleTicks > 450u) {
        LOG_WARN("[FPV] External Layer 2 adapter timed out (no plugin heartbeat for 450 frames); falling back safely.");
        m_connected = false;
        return 0;
    }

    *output = m_shared->frameOutput;
    output->structSize = sizeof(StereixAdapterFrameOutput);
    output->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    return 1;
}

void ExternalAdapterBridge::RestoreOriginalStateImpl() {
    if (m_shared) {
        m_shared->frameInput.requestFirstPerson = 0u;
        m_shared->frameInput.requestHideOriginalHud = 0u;
    }
}

} // namespace vrinject
