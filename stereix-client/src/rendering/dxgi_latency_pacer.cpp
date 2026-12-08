#include "rendering/dxgi_latency_pacer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>

namespace vrinject {

uint32_t ClampMaxFrameLatency(uint32_t requested) {
    if (requested < 1u) return 1u;
    if (requested > 2u) return 2u;
    return requested;
}

bool UpgradeSwapChainDescForLowLatency(DXGI_SWAP_CHAIN_DESC1& desc) {
    bool modified = false;

    if (desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_DISCARD &&
        desc.SwapEffect != DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        modified = true;
    }

    if (desc.BufferCount < 2u) {
        desc.BufferCount = 2u;
        modified = true;
    } else if (desc.BufferCount > 3u) {
        desc.BufferCount = 3u;
        modified = true;
    }

    if ((desc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) == 0u) {
        desc.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        modified = true;
    }

    return modified;
}

DxgiLatencyPacer::~DxgiLatencyPacer() {
    Detach();
}

bool DxgiLatencyPacer::AttachSwapChain(IDXGISwapChain* swapChain, uint32_t maxFrameLatency) {
    Detach();
    if (!swapChain) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain2> sc2;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc2))) || !sc2) {
        return false;
    }

    const uint32_t clampedLatency = ClampMaxFrameLatency(maxFrameLatency);
    const HRESULT hrLat = sc2->SetMaximumFrameLatency(clampedLatency);
    HANDLE waitable = sc2->GetFrameLatencyWaitableObject();
    if (FAILED(hrLat) || !waitable) {
        if (waitable) {
            ::CloseHandle(waitable);
        }
        return false;
    }

    m_waitableHandle = waitable;
    m_stats.attached = true;
    m_stats.maxFrameLatency = clampedLatency;
    return true;
}

bool DxgiLatencyPacer::WaitForFrameStart(uint32_t timeoutMs) {
    if (!m_waitableHandle) {
        return true;
    }

    const auto start = std::chrono::steady_clock::now();
    const DWORD waitRes = ::WaitForSingleObjectEx(static_cast<HANDLE>(m_waitableHandle), timeoutMs, TRUE);
    const auto end = std::chrono::steady_clock::now();

    m_stats.waitCalls++;
    m_stats.lastWaitMs = std::chrono::duration<double, std::milli>(end - start).count();

    if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_IO_COMPLETION) {
        return true;
    }

    m_stats.waitTimeouts++;
    return false;
}

void DxgiLatencyPacer::Detach() {
    if (m_waitableHandle) {
        ::CloseHandle(static_cast<HANDLE>(m_waitableHandle));
        m_waitableHandle = nullptr;
    }
    m_stats.attached = false;
}

} // namespace vrinject
