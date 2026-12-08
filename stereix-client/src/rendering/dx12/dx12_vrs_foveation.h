#pragma once

#include "rendering/adaptive_quality_controller.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace vrinject {

// Builds a radial Tier-2 VRS tile byte map (D3D12_SHADING_RATE values) for eye-buffer FFR.
bool BuildFoveatedShadingRatePattern(
    uint32_t widthPx,
    uint32_t heightPx,
    uint32_t tileSize,
    VrsFoveationPreset preset,
    std::vector<uint8_t>& outTileBytes,
    uint32_t& outTilesX,
    uint32_t& outTilesY);

// Clean-room DX12 Tier-2 Variable Rate Shading Fixed Foveated Rendering helper (OpenXR-Toolkit MIT pattern).
class DX12VrsFoveation {
public:
    DX12VrsFoveation() = default;
    ~DX12VrsFoveation();

    DX12VrsFoveation(const DX12VrsFoveation&) = delete;
    DX12VrsFoveation& operator=(const DX12VrsFoveation&) = delete;

    bool Initialize(ID3D12Device* device);
    bool EnsureShadingRateImage(
        ID3D12Device* device,
        uint32_t widthPx,
        uint32_t heightPx,
        VrsFoveationPreset preset);

    // Uploads pattern if dirty and binds RSSetShadingRateImage + RSSetShadingRate on ID3D12GraphicsCommandList5.
    bool ApplyToCommandList(ID3D12GraphicsCommandList* cmdList);

    void Release();

    bool IsTier2Supported() const { return m_tier2Supported; }
    uint32_t GetTileSize() const { return m_tileSize; }
    VrsFoveationPreset GetActivePreset() const { return m_activePreset; }
    uint32_t GetTilesX() const { return m_tilesX; }
    uint32_t GetTilesY() const { return m_tilesY; }

private:
    bool m_tier2Supported = false;
    uint32_t m_tileSize = 16u;
    uint32_t m_widthPx = 0u;
    uint32_t m_heightPx = 0u;
    uint32_t m_tilesX = 0u;
    uint32_t m_tilesY = 0u;
    VrsFoveationPreset m_activePreset = VrsFoveationPreset::Off;
    bool m_patternDirty = false;
    bool m_inCopyDestState = true;

    std::vector<uint8_t> m_cpuPattern;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_shadingRateTexture;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_uploadBuffer;
    uint32_t m_uploadRowPitch = 0u;
};

} // namespace vrinject
