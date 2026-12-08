#pragma once

#include "stereix/hand_interaction_abi.h"
#include <cstdint>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace vrinject {

// Opens optional out-of-process / Layer 2 shared-memory hand interaction plugin bridge
// (e.g., stereix_re_bridge.dll) without creating hard dependencies in Layer 1 Core.
class ExternalHandInteractionBridge {
public:
    ExternalHandInteractionBridge() = default;
    ~ExternalHandInteractionBridge();

    bool TryProbeExternalPlugin();
    bool IsPluginConnected() const { return m_connected; }
    IStereixHandInteractionAdapter MakeCAbiAdapter();
    void Shutdown();

private:
    static int  StaticProbeCapabilities(void* ctx, StereixHandInteractionDescriptor* outDesc);
    static int  StaticExecuteHandCommand(
        void* ctx,
        const StereixHandInteractionCommand* cmd,
        StereixHandInteractionResponse* outResp);
    static void StaticResetSafeState(void* ctx);
    static void StaticShutdown(void* ctx);

    int  ProbeCapabilitiesImpl(StereixHandInteractionDescriptor* outDesc);
    int  ExecuteHandCommandImpl(
        const StereixHandInteractionCommand* cmd,
        StereixHandInteractionResponse* outResp);
    void ResetSafeStateImpl();

    HANDLE m_mappingHandle = nullptr;
    StereixExternalHandInteractionShared_v1* m_shared = nullptr;
    uint32_t m_lastPluginHeartbeat = 0u;
    uint32_t m_staleTicks = 0u;
    bool m_connected = false;
};

} // namespace vrinject
