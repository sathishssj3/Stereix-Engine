#include "vr/external_hand_interaction_bridge.h"
#include "core/logger.h"
#include <atomic>
#include <cstring>

namespace vrinject {

ExternalHandInteractionBridge::~ExternalHandInteractionBridge() {
    Shutdown();
}

void ExternalHandInteractionBridge::Shutdown() {
    if (m_shared) {
        UnmapViewOfFile(m_shared);
        m_shared = nullptr;
    }
    if (m_mappingHandle) {
        CloseHandle(m_mappingHandle);
        m_mappingHandle = nullptr;
    }
    m_lastPluginHeartbeat = 0u;
    m_staleTicks = 0u;
    m_connected = false;
}

bool ExternalHandInteractionBridge::TryProbeExternalPlugin() {
    if (m_shared && m_connected) return true;

    if (!m_mappingHandle) {
        m_mappingHandle = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, STEREIX_EXTERNAL_HAND_MAP_NAME);
        if (!m_mappingHandle) {
            return false;
        }
    }
    if (!m_shared) {
        m_shared = static_cast<StereixExternalHandInteractionShared_v1*>(
            MapViewOfFile(m_mappingHandle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(StereixExternalHandInteractionShared_v1)));
        if (!m_shared) {
            CloseHandle(m_mappingHandle);
            m_mappingHandle = nullptr;
            return false;
        }
    }

    if (m_shared->magic != STEREIX_EXTERNAL_HAND_MAGIC ||
        m_shared->abiVersion != STEREIX_HAND_INTERACTION_ABI_VERSION ||
        m_shared->structSize != sizeof(StereixExternalHandInteractionShared_v1)) {
        return false;
    }

    m_lastPluginHeartbeat = m_shared->pluginHeartbeat;
    m_connected = (m_shared->descriptor.supportedCapabilities != STEREIX_INTERACT_CAP_NONE) ||
                  (m_shared->descriptor.adapterName[0] != '\0');
    if (m_connected) {
        LOG_INFO("[HAND-INTERACT] Connected external hand interaction adapter '%s' (%s, caps=0x%08X)",
                 m_shared->descriptor.adapterName,
                 m_shared->descriptor.engineFamily,
                 m_shared->descriptor.supportedCapabilities);
    }
    return m_connected;
}

IStereixHandInteractionAdapter ExternalHandInteractionBridge::MakeCAbiAdapter() {
    IStereixHandInteractionAdapter a{};
    a.structSize = sizeof(IStereixHandInteractionAdapter);
    a.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    a.userContext = this;
    a.ProbeCapabilities = &ExternalHandInteractionBridge::StaticProbeCapabilities;
    a.ExecuteHandCommand = &ExternalHandInteractionBridge::StaticExecuteHandCommand;
    a.ResetSafeState = &ExternalHandInteractionBridge::StaticResetSafeState;
    a.Shutdown = &ExternalHandInteractionBridge::StaticShutdown;
    return a;
}

int ExternalHandInteractionBridge::StaticProbeCapabilities(void* ctx, StereixHandInteractionDescriptor* outDesc) {
    return ctx ? static_cast<ExternalHandInteractionBridge*>(ctx)->ProbeCapabilitiesImpl(outDesc) : 0;
}

int ExternalHandInteractionBridge::StaticExecuteHandCommand(
    void* ctx,
    const StereixHandInteractionCommand* cmd,
    StereixHandInteractionResponse* outResp)
{
    return ctx ? static_cast<ExternalHandInteractionBridge*>(ctx)->ExecuteHandCommandImpl(cmd, outResp) : 0;
}

void ExternalHandInteractionBridge::StaticResetSafeState(void* ctx) {
    if (ctx) static_cast<ExternalHandInteractionBridge*>(ctx)->ResetSafeStateImpl();
}

void ExternalHandInteractionBridge::StaticShutdown(void* ctx) {
    if (ctx) static_cast<ExternalHandInteractionBridge*>(ctx)->Shutdown();
}

int ExternalHandInteractionBridge::ProbeCapabilitiesImpl(StereixHandInteractionDescriptor* outDesc) {
    if (!outDesc || outDesc->structSize != sizeof(StereixHandInteractionDescriptor) ||
        outDesc->abiVersion != STEREIX_HAND_INTERACTION_ABI_VERSION) {
        return 0;
    }
    if (!TryProbeExternalPlugin() || !m_shared) {
        return 0;
    }
    *outDesc = m_shared->descriptor;
    outDesc->structSize = sizeof(StereixHandInteractionDescriptor);
    outDesc->abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    return 1;
}

int ExternalHandInteractionBridge::ExecuteHandCommandImpl(
    const StereixHandInteractionCommand* cmd,
    StereixHandInteractionResponse* outResp)
{
    if (!cmd || !outResp || !m_shared || !m_connected) return 0;
    const uint32_t idx = (cmd->handIndex == 1u) ? 1u : 0u;

    m_shared->commands[idx] = *cmd;
    std::atomic_thread_fence(std::memory_order_release);
    m_shared->hostHeartbeat = static_cast<uint32_t>(cmd->frameIndex);

    const uint32_t hb = m_shared->pluginHeartbeat;
    if (hb == m_lastPluginHeartbeat) {
        ++m_staleTicks;
    } else {
        m_lastPluginHeartbeat = hb;
        m_staleTicks = 0u;
    }

    if (m_staleTicks > 450u) {
        LOG_WARN("[HAND-INTERACT] External adapter timed out (450 frames stale); releasing safely.");
        m_connected = false;
        return 0;
    }

    *outResp = m_shared->responses[idx];
    outResp->structSize = sizeof(StereixHandInteractionResponse);
    outResp->abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    return 1;
}

void ExternalHandInteractionBridge::ResetSafeStateImpl() {
    if (!m_shared) return;
    for (uint32_t i = 0u; i < 2u; ++i) {
        StereixHandInteractionCommand rel{};
        rel.structSize = sizeof(rel);
        rel.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        rel.handIndex = i;
        rel.commandType = STEREIX_HAND_CMD_REQUEST_RELEASE;
        m_shared->commands[i] = rel;
    }
    std::atomic_thread_fence(std::memory_order_release);
}

} // namespace vrinject
