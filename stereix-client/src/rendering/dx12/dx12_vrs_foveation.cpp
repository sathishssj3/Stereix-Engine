#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "rendering/dx12/dx12_vrs_foveation.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vrinject {

bool BuildFoveatedShadingRatePattern(
    uint32_t widthPx,
    uint32_t heightPx,
    uint32_t tileSize,
    VrsFoveationPreset preset,
    std::vector<uint8_t>& outTileBytes,
    uint32_t& outTilesX,
    uint32_t& outTilesY)
{
    outTileBytes.clear();
    outTilesX = 0u;
    outTilesY = 0u;
    if (widthPx == 0u || heightPx == 0u || tileSize == 0u) {
        return false;
    }

    outTilesX = (widthPx + tileSize - 1u) / tileSize;
    outTilesY = (heightPx + tileSize - 1u) / tileSize;
    outTileBytes.resize(static_cast<size_t>(outTilesX) * static_cast<size_t>(outTilesY),
                        static_cast<uint8_t>(D3D12_SHADING_RATE_1X1));

    if (preset == VrsFoveationPreset::Off) {
        return true;
    }

    float innerRadius = 0.55f;
    float midRadius = 0.80f;
    switch (preset) {
        case VrsFoveationPreset::Mild:
            innerRadius = 0.58f;
            midRadius = 0.84f;
            break;
        case VrsFoveationPreset::Balanced:
            innerRadius = 0.45f;
            midRadius = 0.72f;
            break;
        case VrsFoveationPreset::Aggressive:
            innerRadius = 0.34f;
            midRadius = 0.58f;
            break;
        case VrsFoveationPreset::Off:
        default:
            return true;
    }

    const float halfX = 0.5f * static_cast<float>(outTilesX);
    const float halfY = 0.5f * static_cast<float>(outTilesY);

    for (uint32_t y = 0u; y < outTilesY; ++y) {
        const float dy = ((static_cast<float>(y) + 0.5f) - halfY) / (std::max)(1.0f, halfY);
        for (uint32_t x = 0u; x < outTilesX; ++x) {
            const float dx = ((static_cast<float>(x) + 0.5f) - halfX) / (std::max)(1.0f, halfX);
            const float r = std::sqrt(dx * dx + dy * dy);
            uint8_t rate = static_cast<uint8_t>(D3D12_SHADING_RATE_1X1);
            if (r > midRadius) {
                rate = static_cast<uint8_t>(D3D12_SHADING_RATE_4X4);
            } else if (r > innerRadius) {
                rate = static_cast<uint8_t>(D3D12_SHADING_RATE_2X2);
            }
            outTileBytes[static_cast<size_t>(y) * outTilesX + x] = rate;
        }
    }
    return true;
}

DX12VrsFoveation::~DX12VrsFoveation() {
    Release();
}

bool DX12VrsFoveation::Initialize(ID3D12Device* device) {
    Release();
    if (!device) {
        return false;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS6 opts6{};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &opts6, sizeof(opts6)))) {
        m_tier2Supported = false;
        return false;
    }

    m_tier2Supported = (opts6.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_2) &&
                       (opts6.ShadingRateImageTileSize > 0u);
    m_tileSize = m_tier2Supported ? opts6.ShadingRateImageTileSize : 16u;
    return m_tier2Supported;
}

bool DX12VrsFoveation::EnsureShadingRateImage(
    ID3D12Device* device,
    uint32_t widthPx,
    uint32_t heightPx,
    VrsFoveationPreset preset)
{
    if (!m_tier2Supported || !device || widthPx == 0u || heightPx == 0u) {
        return false;
    }

    if (m_shadingRateTexture &&
        m_widthPx == widthPx &&
        m_heightPx == heightPx &&
        m_activePreset == preset) {
        return true;
    }

    std::vector<uint8_t> pattern;
    uint32_t tilesX = 0u;
    uint32_t tilesY = 0u;
    if (!BuildFoveatedShadingRatePattern(widthPx, heightPx, m_tileSize, preset, pattern, tilesX, tilesY)) {
        return false;
    }

    const bool needNewResource =
        (!m_shadingRateTexture || m_tilesX != tilesX || m_tilesY != tilesY);

    if (needNewResource) {
        m_shadingRateTexture.Reset();
        m_uploadBuffer.Reset();

        D3D12_RESOURCE_DESC texDesc{};
        texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texDesc.Width = tilesX;
        texDesc.Height = tilesY;
        texDesc.DepthOrArraySize = 1;
        texDesc.MipLevels = 1;
        texDesc.Format = DXGI_FORMAT_R8_UINT;
        texDesc.SampleDesc.Count = 1;
        texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        D3D12_HEAP_PROPERTIES defaultHeap{};
        defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (FAILED(device->CreateCommittedResource(
                &defaultHeap,
                D3D12_HEAP_FLAG_NONE,
                &texDesc,
                D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr,
                IID_PPV_ARGS(&m_shadingRateTexture)))) {
            return false;
        }

        const uint32_t pitch = ((tilesX + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) / D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) *
                               D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
        m_uploadRowPitch = pitch;

        D3D12_RESOURCE_DESC uploadDesc{};
        uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        uploadDesc.Width = static_cast<UINT64>(pitch) * static_cast<UINT64>(tilesY);
        uploadDesc.Height = 1;
        uploadDesc.DepthOrArraySize = 1;
        uploadDesc.MipLevels = 1;
        uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
        uploadDesc.SampleDesc.Count = 1;
        uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        D3D12_HEAP_PROPERTIES uploadHeap{};
        uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
        if (FAILED(device->CreateCommittedResource(
                &uploadHeap,
                D3D12_HEAP_FLAG_NONE,
                &uploadDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr,
                IID_PPV_ARGS(&m_uploadBuffer)))) {
            m_shadingRateTexture.Reset();
            return false;
        }
        m_inCopyDestState = true;
    }

    m_widthPx = widthPx;
    m_heightPx = heightPx;
    m_tilesX = tilesX;
    m_tilesY = tilesY;
    m_activePreset = preset;
    m_cpuPattern = std::move(pattern);
    m_patternDirty = true;
    return true;
}

bool DX12VrsFoveation::ApplyToCommandList(ID3D12GraphicsCommandList* cmdList) {
    if (!m_tier2Supported || m_activePreset == VrsFoveationPreset::Off || !cmdList || !m_shadingRateTexture) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList5> cmdList5;
    if (FAILED(cmdList->QueryInterface(IID_PPV_ARGS(&cmdList5))) || !cmdList5) {
        return false;
    }

    if (m_patternDirty && m_uploadBuffer) {
        void* mapped = nullptr;
        D3D12_RANGE readRange{0, 0};
        if (SUCCEEDED(m_uploadBuffer->Map(0, &readRange, &mapped)) && mapped) {
            auto* dstRows = static_cast<uint8_t*>(mapped);
            for (uint32_t y = 0u; y < m_tilesY; ++y) {
                std::memcpy(
                    dstRows + static_cast<size_t>(y) * m_uploadRowPitch,
                    m_cpuPattern.data() + static_cast<size_t>(y) * m_tilesX,
                    m_tilesX);
            }
            m_uploadBuffer->Unmap(0, nullptr);

            if (!m_inCopyDestState) {
                D3D12_RESOURCE_BARRIER toCopy{};
                toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                toCopy.Transition.pResource = m_shadingRateTexture.Get();
                toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE;
                toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
                cmdList5->ResourceBarrier(1, &toCopy);
                m_inCopyDestState = true;
            }

            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = m_shadingRateTexture.Get();
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dstLoc.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = m_uploadBuffer.Get();
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint.Offset = 0;
            srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UINT;
            srcLoc.PlacedFootprint.Footprint.Width = m_tilesX;
            srcLoc.PlacedFootprint.Footprint.Height = m_tilesY;
            srcLoc.PlacedFootprint.Footprint.Depth = 1;
            srcLoc.PlacedFootprint.Footprint.RowPitch = m_uploadRowPitch;
            cmdList5->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

            D3D12_RESOURCE_BARRIER toShading{};
            toShading.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            toShading.Transition.pResource = m_shadingRateTexture.Get();
            toShading.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            toShading.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            toShading.Transition.StateAfter = D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE;
            cmdList5->ResourceBarrier(1, &toShading);
            m_inCopyDestState = false;
            m_patternDirty = false;
        }
    }

    const D3D12_SHADING_RATE_COMBINER combiners[2] = {
        D3D12_SHADING_RATE_COMBINER_PASSTHROUGH,
        D3D12_SHADING_RATE_COMBINER_OVERRIDE,
    };
    cmdList5->RSSetShadingRateImage(m_shadingRateTexture.Get());
    cmdList5->RSSetShadingRate(D3D12_SHADING_RATE_1X1, combiners);
    return true;
}

void DX12VrsFoveation::Release() {
    m_shadingRateTexture.Reset();
    m_uploadBuffer.Reset();
    m_cpuPattern.clear();
    m_tier2Supported = false;
    m_widthPx = 0u;
    m_heightPx = 0u;
    m_tilesX = 0u;
    m_tilesY = 0u;
    m_activePreset = VrsFoveationPreset::Off;
    m_patternDirty = false;
    m_inCopyDestState = true;
}

} // namespace vrinject
