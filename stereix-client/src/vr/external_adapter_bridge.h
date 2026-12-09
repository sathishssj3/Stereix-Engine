#pragma once

#include "stereix/engine_adapter_abi.h"
#include <cstdint>
#include <windows.h>

namespace vrinject {

constexpr uint32_t STEREIX_EXTERNAL_BRIDGE_MAGIC = 0x53545832u; // 'STX2'
constexpr wchar_t STEREIX_EXTERNAL_BRIDGE_MAP_NAME[] = L"Local\\StereixLayer2AdapterBridge_v1";

// Versioned POD layout inside shared memory allowing an external native companion plugin
// to attach at runtime via IStereixEngineAdapter without introducing hard dependencies
// into Layer 1 Universal Core.
struct StereixExternalBridgeSharedState_v1 {
    uint32_t magic;
    uint32_t abiVersion;
    uint32_t structSize;
    volatile uint32_t hostHeartbeat;
    volatile uint32_t pluginHeartbeat;
    StereixAdapterDescriptor descriptor;
    StereixAdapterFrameInput frameInput;
    StereixAdapterFrameOutput frameOutput;
};

class ExternalAdapterBridge {
public:
    ExternalAdapterBridge() = default;
    ~ExternalAdapterBridge();

    // Opens existing external shared-memory plugin slot without creating/forcing one.
    // Returns true ONLY if an external native plugin has published a valid live bridge.
    bool TryProbeExternalPlugin();
    bool IsPluginConnected() const { return m_connected; }
    IStereixEngineAdapter MakeCAbiAdapter();

    void Shutdown();

private:
    static int  StaticProbeCapabilities(void* ctx, StereixAdapterDescriptor* outDesc);
    static int  StaticOnFrameUpdate(void* ctx, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);
    static void StaticRestoreOriginalState(void* ctx);
    static void StaticShutdown(void* ctx);

    int  ProbeCapabilitiesImpl(StereixAdapterDescriptor* outDesc);
    int  OnFrameUpdateImpl(const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);
    void RestoreOriginalStateImpl();

    HANDLE m_mappingHandle = nullptr;
    StereixExternalBridgeSharedState_v1* m_shared = nullptr;
    uint32_t m_lastPluginHeartbeat = 0;
    uint32_t m_staleTicks = 0;
    bool m_connected = false;
};

} // namespace vrinject
