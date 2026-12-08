#include <cstdint>
#include <cstring>

#include "stereix/engine_adapter_abi.h"
#include "vr/adapter_circuit_breaker.h"

namespace {

struct FuzzAdapterCtx {
    uint8_t controlFlags = 0u;
    int probeOk = 1;
    int updateOk = 1;
};

int FuzzProbe(void* ctx, StereixAdapterDescriptor* outDesc) {
    const auto* f = static_cast<const FuzzAdapterCtx*>(ctx);
    if (!f || !outDesc) return 0;
    outDesc->structSize = sizeof(StereixAdapterDescriptor);
    outDesc->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    outDesc->supportedCapabilities = STEREIX_CAP_CAMERA_READ;
    return f->probeOk;
}

int FuzzUpdate(
    void* ctx,
    const StereixAdapterFrameInput* /*in*/,
    StereixAdapterFrameOutput* out)
{
    const auto* f = static_cast<const FuzzAdapterCtx*>(ctx);
    if (!f || !out) return 0;
    out->structSize = sizeof(StereixAdapterFrameOutput);
    out->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    return f->updateOk;
}

void FuzzRestore(void* /*ctx*/) {}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size < 12u) {
        return 0;
    }

    uint32_t structSize = 0u;
    uint32_t abiMajor = 0u;
    uint32_t abiMinor = 0u;
    std::memcpy(&structSize, data, 4u);
    std::memcpy(&abiMajor, data + 4u, 4u);
    std::memcpy(&abiMinor, data + 8u, 4u);

    FuzzAdapterCtx ctx{};
    ctx.controlFlags = (size > 12u) ? data[12] : 0u;
    ctx.probeOk = (ctx.controlFlags & 0x01u) ? 1 : 0;
    ctx.updateOk = (ctx.controlFlags & 0x02u) ? 1 : 0;

    IStereixEngineAdapterV2 candidate{};
    candidate.header.struct_size = structSize % 1024u;
    candidate.header.abi_major = abiMajor;
    candidate.header.abi_minor = abiMinor;
    candidate.userContext = &ctx;
    candidate.ProbeCapabilities = (ctx.controlFlags & 0x04u) ? nullptr : &FuzzProbe;
    candidate.OnFrameUpdate = (ctx.controlFlags & 0x08u) ? nullptr : &FuzzUpdate;
    candidate.RestoreOriginalState = (ctx.controlFlags & 0x10u) ? nullptr : &FuzzRestore;

    vrinject::AdapterCircuitBreaker breaker;
    if (breaker.AttachV2(&candidate)) {
        StereixAdapterFrameInput in{};
        StereixAdapterFrameOutput out{};
        for (int i = 0; i < 5; ++i) {
            (void)breaker.InvokeFrameUpdate(&in, &out);
        }
        breaker.RestoreAndDetach();
    }
    return 0;
}
