#include "rendering/dx12/dx12_stereo_resource_manager.h"
#include "rendering/dx12/dx12_lifecycle_manager.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/subsystem_context.h"
#include "core/config_manager.h"
#include "core/logger.h"
#include "vr/vr_session_orchestrator.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>

namespace vrinject {

namespace {
const char* DxgiFormatName(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:   return "R16G16B16A16_FLOAT";
        case DXGI_FORMAT_R10G10B10A2_UNORM:    return "R10G10B10A2_UNORM";
        case DXGI_FORMAT_R8G8B8A8_UNORM:       return "R8G8B8A8_UNORM";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:  return "R8G8B8A8_UNORM_SRGB";
        case DXGI_FORMAT_B8G8R8A8_UNORM:       return "B8G8R8A8_UNORM";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:  return "B8G8R8A8_UNORM_SRGB";
        case DXGI_FORMAT_R32_TYPELESS:         return "R32_TYPELESS";
        case DXGI_FORMAT_R32_FLOAT:            return "R32_FLOAT";
        case DXGI_FORMAT_D32_FLOAT:            return "D32_FLOAT";
        case DXGI_FORMAT_R32G8X24_TYPELESS:    return "R32G8X24_TYPELESS";
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return "D32_FLOAT_S8X24_UINT";
        case DXGI_FORMAT_R24G8_TYPELESS:       return "R24G8_TYPELESS";
        case DXGI_FORMAT_D24_UNORM_S8_UINT:    return "D24_UNORM_S8_UINT";
        case DXGI_FORMAT_R16_TYPELESS:         return "R16_TYPELESS";
        case DXGI_FORMAT_R16_UNORM:            return "R16_UNORM";
        default:                               return "DXGI_OTHER";
    }
}

float ComputeOutputDitherScale(DXGI_FORMAT targetFmt) {
    switch (targetFmt) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
            return 0.0f;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            return 1.0f / 1023.0f;
        default:
            return 1.0f / 255.0f;
    }
}

struct HostConfigIniSummary {
    bool parsed = false;
    bool found = false;
    std::string upscaleType = "n/a";
    std::string upscaleMode = "n/a";
    std::string drs = "n/a";
    std::string imageQualityRate = "n/a";
    std::string textureQuality = "n/a";
    std::string poolStandardMb = "n/a";
    std::string poolHighMb = "n/a";
};

const HostConfigIniSummary& GetHostConfigIniSummary() {
    static HostConfigIniSummary s_summary;
    if (s_summary.parsed) return s_summary;
    s_summary.parsed = true;

    char exeBuf[MAX_PATH]{};
    if (GetModuleFileNameA(nullptr, exeBuf, MAX_PATH) == 0) return s_summary;
    std::string exePath(exeBuf);
    const size_t slash = exePath.find_last_of("\\/");
    if (slash == std::string::npos) return s_summary;

    const std::string iniPath = exePath.substr(0, slash) + "\\config.ini";
    std::ifstream in(iniPath);
    if (!in.is_open()) return s_summary;
    s_summary.found = true;

    std::string line;
    auto trim = [](std::string s) {
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        size_t i = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        return s.substr(i);
    };
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "UpscaleTypeOption") s_summary.upscaleType = v;
        else if (k == "UpscaleModeOption") s_summary.upscaleMode = v;
        else if (k == "DynamicResolutionScaling") s_summary.drs = v;
        else if (k == "ImageQualityRate" && s_summary.imageQualityRate == "n/a") s_summary.imageQualityRate = v;
        else if (k == "TextureQuality" || (k == "TextureQualityOption" && s_summary.textureQuality == "n/a")) s_summary.textureQuality = v;
        else if (k == "StreamingVRAMSizeStandard") {
            try { s_summary.poolStandardMb = std::to_string(std::stoull(v) / (1024ULL * 1024ULL)) + "MB"; } catch (...) { s_summary.poolStandardMb = v; }
        } else if (k == "StreamingVRAMSizeHigh") {
            try { s_summary.poolHighMb = std::to_string(std::stoull(v) / (1024ULL * 1024ULL)) + "MB"; } catch (...) { s_summary.poolHighMb = v; }
        }
    }
    return s_summary;
}
} // namespace

DX12StereoResourceManager::~DX12StereoResourceManager() {
    Shutdown();
}

bool DX12StereoResourceManager::Initialize(ID3D12Device* device, DX12FenceManager* fenceManager, DX12PipelineStateCache* psoCache) {
    if (!device || !fenceManager || !psoCache) return false;

    m_device = device;
    m_fenceManager = fenceManager;
    m_psoCache = psoCache;

    m_descriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    if (!CreateDescriptorHeaps()) return false;
    if (!CreateConstantBuffer()) return false;
    if (!CreateDummyFallbackTextures()) return false;

    return true;
}

void DX12StereoResourceManager::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    // We get the last signaled fence value and defer our releases
    uint64_t fenceValue = m_fenceManager ? m_fenceManager->GetLastSignaledValue() : 0;
    
    if (m_fenceManager) {
        if (m_leftEyeTexture) m_fenceManager->DeferRelease(m_leftEyeTexture, fenceValue);
        if (m_rightEyeTexture) m_fenceManager->DeferRelease(m_rightEyeTexture, fenceValue);
        if (m_dummyColorTexture) m_fenceManager->DeferRelease(m_dummyColorTexture, fenceValue);
        if (m_dummyDepthTexture) m_fenceManager->DeferRelease(m_dummyDepthTexture, fenceValue);
        if (m_constantBuffer) {
            if (m_mappedConstantBuffer) {
                m_constantBuffer->Unmap(0, nullptr);
                m_mappedConstantBuffer = nullptr;
            }
            m_fenceManager->DeferRelease(m_constantBuffer, fenceValue);
        }
        if (m_cbvSrvUavHeap) m_fenceManager->DeferRelease(m_cbvSrvUavHeap, fenceValue);
    }

    for (uint32_t s = 0; s < MAX_FRAMES_IN_FLIGHT; ++s) {
        for (uint32_t k = 0; k < 3; ++k) {
            m_slotRetainedResources[s][k].Reset();
        }
    }
    
    m_leftEyeTexture.Reset();
    m_rightEyeTexture.Reset();
    m_dummyColorTexture.Reset();
    m_dummyDepthTexture.Reset();
    m_constantBuffer.Reset();
    m_cbvSrvUavHeap.Reset();
}

void DX12StereoResourceManager::SetTargetFormat(DXGI_FORMAT format) {
    if (format == DXGI_FORMAT_UNKNOWN || m_targetFormat == format) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_targetFormat = format;
    if (m_leftEyeTexture || m_rightEyeTexture) {
        // Drain ALL in-flight GPU work before overwriting UAV descriptors across all 3 ring-buffer slots!
        if (m_fenceManager) {
            uint64_t fenceValue = m_fenceManager->GetLastSignaledValue();
            if (fenceValue > 0) {
                m_fenceManager->WaitForFenceValue(fenceValue);
            }
            if (m_leftEyeTexture) m_fenceManager->DeferRelease(m_leftEyeTexture, fenceValue);
            if (m_rightEyeTexture) m_fenceManager->DeferRelease(m_rightEyeTexture, fenceValue);
            m_fenceManager->ProcessDeferredReleases();
        }
        m_leftEyeTexture.Reset();
        m_rightEyeTexture.Reset();
        if (m_currentWidth > 0 && m_currentHeight > 0) {
            CreateEyeTextures(m_currentWidth, m_currentHeight);
        }
    }
}

void DX12StereoResourceManager::SetTargetDimensions(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;
    if (m_targetWidth == width && m_targetHeight == height) return;
    m_targetWidth = width;
    m_targetHeight = height;
    HandleResize(width, height);
}

bool DX12StereoResourceManager::HandleResize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return false;
    if (width == m_currentWidth && height == m_currentHeight) return true;

    std::lock_guard<std::mutex> lock(m_mutex);
    
    m_currentWidth = width;
    m_currentHeight = height;

    // Drain ALL in-flight GPU work before releasing eye textures and overwriting all 3 UAV slots!
    if (m_fenceManager) {
        uint64_t fenceValue = m_fenceManager->GetLastSignaledValue();
        if (fenceValue > 0) {
            m_fenceManager->WaitForFenceValue(fenceValue);
        }
        if (m_leftEyeTexture) m_fenceManager->DeferRelease(m_leftEyeTexture, fenceValue);
        if (m_rightEyeTexture) m_fenceManager->DeferRelease(m_rightEyeTexture, fenceValue);
        m_fenceManager->ProcessDeferredReleases();
    }
    m_leftEyeTexture.Reset();
    m_rightEyeTexture.Reset();

    return CreateEyeTextures(width, height);
}

bool DX12StereoResourceManager::CreateEyeTextures(uint32_t width, uint32_t height) {
    if (!m_device || !m_cbvSrvUavHeap) return false;

    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
    
    DXGI_FORMAT eyeFmt = (m_targetFormat != DXGI_FORMAT_UNKNOWN) ? m_targetFormat : Dx12LifecycleManager::Get().GetFormat();
    if (eyeFmt == DXGI_FORMAT_UNKNOWN) {
        eyeFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    // D3D12 forbids ALLOW_UNORDERED_ACCESS on _SRGB textures; store linear-storage UNORM of the same
    // typeless family and bitwise-copy to OpenXR's _SRGB swapchain image.
    DXGI_FORMAT resFmt = eyeFmt;
    if (resFmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
        resFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    } else if (resFmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        resFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    }

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = resFmt;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    if (FAILED(m_device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc, 
            D3D12_RESOURCE_STATE_COMMON, nullptr, 
            IID_PPV_ARGS(&m_leftEyeTexture)))) {
        return false;
    }
    m_leftEyeTexture->SetName(L"NexVR_LeftEyeTexture");

    if (FAILED(m_device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc, 
            D3D12_RESOURCE_STATE_COMMON, nullptr, 
            IID_PPV_ARGS(&m_rightEyeTexture)))) {
        return false;
    }
    m_rightEyeTexture->SetName(L"NexVR_RightEyeTexture");

    // Recreate UAVs across all ring-buffered frame slots (HIGH-08)
    D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
    if (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
        uavDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    } else if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        uavDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    } else {
        uavDesc.Format = desc.Format;
    }
    uavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

    D3D12_CPU_DESCRIPTOR_HANDLE heapStart = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot) {
        D3D12_CPU_DESCRIPTOR_HANDLE uavHandle = heapStart;
        uavHandle.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME + 4) * m_descriptorSize;
        m_device->CreateUnorderedAccessView(m_leftEyeTexture.Get(), nullptr, &uavDesc, uavHandle);
        uavHandle.ptr += m_descriptorSize;
        m_device->CreateUnorderedAccessView(m_rightEyeTexture.Get(), nullptr, &uavDesc, uavHandle);
    }

    return true;
}

bool DX12StereoResourceManager::CreateDescriptorHeaps() {
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
    // 3-frame ring buffer * (1 CBV + 2 SRV + 2 UAV) = 15 descriptors (eliminates in-flight GPU/CPU race, HIGH-08)
    heapDesc.NumDescriptors = MAX_FRAMES_IN_FLIGHT * DESCRIPTORS_PER_FRAME;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    if (FAILED(m_device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&m_cbvSrvUavHeap)))) {
        return false;
    }
    m_cbvSrvUavHeap->SetName(L"NexVR_StereoDescriptorHeap");
    
    return true;
}

bool DX12StereoResourceManager::CreateConstantBuffer() {
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = sizeof(DX12StereoShaderConstants) * MAX_FRAMES_IN_FLIGHT; // 3 x 512-byte ring-buffered CBV slots (HIGH-08)
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    if (FAILED(m_device->CreateCommittedResource(
            &heapProps, D3D12_HEAP_FLAG_NONE, &desc, 
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, 
            IID_PPV_ARGS(&m_constantBuffer)))) {
        return false;
    }

    if (FAILED(m_constantBuffer->Map(0, nullptr, &m_mappedConstantBuffer))) {
        return false;
    }

    // Create ring-buffered CBVs (one 512-byte slot per frame in flight)
    const D3D12_GPU_VIRTUAL_ADDRESS gpuBase = m_constantBuffer->GetGPUVirtualAddress();
    const D3D12_CPU_DESCRIPTOR_HANDLE heapStart = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t slot = 0; slot < MAX_FRAMES_IN_FLIGHT; ++slot) {
        D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
        cbvDesc.BufferLocation = gpuBase + static_cast<UINT64>(slot) * sizeof(DX12StereoShaderConstants);
        cbvDesc.SizeInBytes = sizeof(DX12StereoShaderConstants);

        D3D12_CPU_DESCRIPTOR_HANDLE cbvHandle = heapStart;
        cbvHandle.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME) * m_descriptorSize;
        m_device->CreateConstantBufferView(&cbvDesc, cbvHandle);
    }

    return true;
}

bool DX12StereoResourceManager::CreateDummyFallbackTextures() {
    if (!m_device) return false;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    constexpr D3D12_RESOURCE_STATES kSrvState =
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    D3D12_RESOURCE_DESC colorDesc{};
    colorDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    colorDesc.Width = 1;
    colorDesc.Height = 1;
    colorDesc.DepthOrArraySize = 1;
    colorDesc.MipLevels = 1;
    colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    colorDesc.SampleDesc.Count = 1;
    colorDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    colorDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (FAILED(m_device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &colorDesc, kSrvState, nullptr,
            IID_PPV_ARGS(&m_dummyColorTexture)))) {
        return false;
    }
    m_dummyColorTexture->SetName(L"NexVR_DummyColorTexture");

    D3D12_RESOURCE_DESC depthDesc = colorDesc;
    depthDesc.Format = DXGI_FORMAT_R32_FLOAT;
    if (FAILED(m_device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &depthDesc, kSrvState, nullptr,
            IID_PPV_ARGS(&m_dummyDepthTexture)))) {
        return false;
    }
    m_dummyDepthTexture->SetName(L"NexVR_DummyDepthTexture");
    return true;
}

void DX12StereoResourceManager::BindDummyDepthSrvLocked(uint32_t slot) {
    if (!m_device || !m_cbvSrvUavHeap || !m_dummyDepthTexture) return;
    D3D12_CPU_DESCRIPTOR_HANDLE srvHandle = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    srvHandle.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME + 2) * m_descriptorSize;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    dx12_seh::SafeCreateShaderResourceView(m_device.Get(), m_dummyDepthTexture.Get(), &srvDesc, srvHandle);
}

void DX12StereoResourceManager::BindDummyUiSrvLocked(uint32_t slot) {
    if (!m_device || !m_cbvSrvUavHeap || !m_dummyColorTexture) return;
    D3D12_CPU_DESCRIPTOR_HANDLE srvHandle = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    srvHandle.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME + 3) * m_descriptorSize;
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    dx12_seh::SafeCreateShaderResourceView(m_device.Get(), m_dummyColorTexture.Get(), &srvDesc, srvHandle);
}

void DX12StereoResourceManager::ClearSlotRetainedResources(uint32_t frameSlot) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    for (uint32_t k = 0; k < 3; ++k) {
        m_slotRetainedResources[slot][k].Reset();
    }
}

void DX12StereoResourceManager::ClearAllRetainedResources() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (uint32_t s = 0; s < MAX_FRAMES_IN_FLIGHT; ++s) {
        for (uint32_t k = 0; k < 3; ++k) {
            m_slotRetainedResources[s][k].Reset();
        }
    }
}

void DX12StereoResourceManager::DisableStereoDepthForSlot(uint32_t frameSlot) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    if (m_mappedConstantBuffer) {
        auto* slotPtr = static_cast<uint8_t*>(m_mappedConstantBuffer) +
                        static_cast<size_t>(slot) * sizeof(DX12StereoShaderConstants);
        const uint32_t zero = 0u;
        memcpy(slotPtr + offsetof(DX12StereoShaderConstants, shouldAttemptStereo), &zero, sizeof(zero));
    }
    BindDummyDepthSrvLocked(slot);
    m_slotRetainedResources[slot][1].Reset();
}

void DX12StereoResourceManager::DisableUiOverlayForSlot(uint32_t frameSlot) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    if (m_mappedConstantBuffer) {
        auto* slotPtr = static_cast<uint8_t*>(m_mappedConstantBuffer) +
                        static_cast<size_t>(slot) * sizeof(DX12StereoShaderConstants);
        const uint32_t zero = 0u;
        memcpy(slotPtr + offsetof(DX12StereoShaderConstants, uiOverlayMode), &zero, sizeof(zero));
    }
    m_hasActiveUiOverlay = false;
    BindDummyUiSrvLocked(slot);
    m_slotRetainedResources[slot][2].Reset();
}

void DX12StereoResourceManager::BindDescriptorHeaps(ID3D12GraphicsCommandList* commandList) {
    if (m_cbvSrvUavHeap) {
        ID3D12DescriptorHeap* heaps[] = { m_cbvSrvUavHeap.Get() };
        commandList->SetDescriptorHeaps(1, heaps);
    }
}

#include <DirectXMath.h>

static Matrix4x4 InverseMatrix(const Matrix4x4& m) {
    DirectX::XMMATRIX dxm = DirectX::XMLoadFloat4x4(reinterpret_cast<const DirectX::XMFLOAT4X4*>(&m));
    DirectX::XMVECTOR det;
    DirectX::XMMATRIX invDxm = DirectX::XMMatrixInverse(&det, dxm);
    
    Matrix4x4 result;
    DirectX::XMStoreFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4*>(&result), invDxm);
    return result;
}

static bool SafeCheckDepthReadable(ID3D12Resource* res) {
    if (!res) return false;
    D3D12_RESOURCE_DESC dDesc = {};
    if (!dx12_seh::SafeGetResourceDesc(res, dDesc)) return false;
    bool denyShader = (dDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
    bool isTypelessOrFloat = (
        dDesc.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R32_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R24G8_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R16_TYPELESS ||
        dDesc.Format == DXGI_FORMAT_R32_FLOAT ||
        dDesc.Format == DXGI_FORMAT_R16_UNORM
    );
    return (!denyShader && isTypelessOrFloat);
}

void DX12StereoResourceManager::UpdateFrameResources(
    ID3D12Device* device,
    const EyeView& leftEye,
    const EyeView& rightEye,
    const CameraSnapshot& cam,
    const DepthSnapshot& depth,
    bool shouldAttemptStereo,
    uint32_t frameSlot,
    bool isDepthStateVerified,
    float menuModeWeightOverride,
    float horizontalPanBias,
    bool floatingHudEnabled,
    float menuYawDelta,
    float menuPitchDelta,
    ID3D12Resource* uiOverlay,
    uint32_t uiOverlayMode,
    float uiOverlayAspect,
    bool uiPanelCurvedMenu,
    bool laserActive,
    const float* laserOrigin,
    const float* laserHit,
    const VrHudShaderParams* hudParams) 
{
    if (!m_device || !m_cbvSrvUavHeap) return;

    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;

    // HandleResize has its own internal locking — call it before acquiring m_mutex
    // to avoid recursive lock deadlock
    uint32_t desiredWidth = m_targetWidth;
    uint32_t desiredHeight = m_targetHeight;

    if (desiredWidth == 0 || desiredHeight == 0) {
        if (cam.IsValid() && cam.resourceIdentity.width > 0 && cam.resourceIdentity.height > 0) {
            desiredWidth = cam.resourceIdentity.width;
            desiredHeight = cam.resourceIdentity.height;
        } else {
            desiredWidth = Dx12LifecycleManager::Get().GetWidth();
            desiredHeight = Dx12LifecycleManager::Get().GetHeight();
        }
    }

    if (desiredWidth > 0 && desiredHeight > 0) {
        if (desiredWidth != m_currentWidth || desiredHeight != m_currentHeight) {
            HandleResize(desiredWidth, desiredHeight);
        }
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeFrameSlot = slot;

    // Update constant buffer data with exact reprojection parameters
    if (m_mappedConstantBuffer) {
        DX12StereoShaderConstants consts{};
        consts.inverseViewProj = InverseMatrix(cam.vp);
        consts.leftViewProj = leftEye.viewProjection;
        consts.rightViewProj = rightEye.viewProjection;
        consts.originalEyePos = cam.position;
        consts.leftEyePos = leftEye.eyePosition;
        consts.rightEyePos = rightEye.eyePosition;
        consts.width = m_currentWidth;
        consts.height = m_currentHeight;
        
        bool isDepthReadable = false;
        if (isDepthStateVerified && depth.IsValid() && depth.identity.nativeHandle) {
            isDepthReadable = SafeCheckDepthReadable(reinterpret_cast<ID3D12Resource*>(depth.identity.nativeHandle));
        }
        consts.shouldAttemptStereo = (shouldAttemptStereo && isDepthReadable && isDepthStateVerified) ? 1 : 0;
        const auto* cfg = SubsystemContext::Get().GetConfig();
        const auto& c = cfg ? cfg->GetConfig() : VRConfig{};
        consts.contrast = (c.contrast > 0.0f) ? c.contrast : 1.0f;
        consts.saturation = (c.saturation > 0.0f) ? c.saturation : 1.0f;
        consts.brightness = (c.brightness > 0.0f) ? c.brightness : 1.0f;
        const bool targetIsSrgb = (m_targetFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                   m_targetFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        consts.srgbCorrection = (c.srgbCorrection && !targetIsSrgb) ? 1 : 0;
        consts.outputDitherScale = ComputeOutputDitherScale(m_targetFormat);
        consts.debugFlags =
            (c.debugBypassCAS ? 1u : 0u) |
            (c.debugBypassCASGate ? 2u : 0u) |
            (c.debugBypassBilateral ? 4u : 0u) |
            (c.debugBypassPass3Blur ? 8u : 0u) |
            (c.debugBypassCatmullRom ? 16u : 0u);
        {
            static uint32_t s_lastDebugFlags = 0xFFFFFFFFu;
            if (consts.debugFlags != s_lastDebugFlags) {
                s_lastDebugFlags = consts.debugFlags;
                LOG_INFO("[DEBUG-TOGGLES] active flags=0x%X (bypassCAS=%d bypassCASGate=%d bypassBilateral=%d bypassPass3Blur=%d bypassCatmullRom=%d)",
                         consts.debugFlags,
                         c.debugBypassCAS ? 1 : 0,
                         c.debugBypassCASGate ? 1 : 0,
                         c.debugBypassBilateral ? 1 : 0,
                         c.debugBypassPass3Blur ? 1 : 0,
                         c.debugBypassCatmullRom ? 1 : 0);
            }
        }

        // Camera forward vector from view matrix
        Vector3 forward = { cam.view.m[0][2], cam.view.m[1][2], cam.view.m[2][2] };

        // P0.2: Curved HUD & Custom Floating VR HUD
        consts.curvedHudEnabled = c.curvedHud ? 1 : 0;
        consts.hudDistance = c.hudDistance;
        consts.hudCurvature = c.hudCurvature;
        consts.horizontalPanBias = (std::min)(0.18f, (std::max)(-0.18f, horizontalPanBias));

        // P1.2: Comfort vignette (dynamically computed from head yaw velocity)
        if (c.comfortVignette) {
            float yawDeg = atan2f(forward.x, forward.z) * (180.0f / 3.14159265f);
            consts.comfortVignetteRadius = m_vignetteCalculator.Update(yawDeg, c.vignetteOnset, c.vignetteStrength);
            consts.comfortVignetteFeather = c.vignetteStrength;
        } else {
            consts.comfortVignetteRadius = 1.0f; // 1.0 = fully open (no vignette)
            consts.comfortVignetteFeather = 0.0f;
        }

        // P1.1: Theater / Auto Curved Pause & Main Menu Screen weight
        if (c.cutsceneTheater) {
            consts.theaterModeWeight = m_cutsceneDetector.Update(forward, c.theaterCutThreshold);
        } else {
            consts.theaterModeWeight = 0.0f;
        }
        if (menuModeWeightOverride >= 0.0f) {
            consts.theaterModeWeight = (std::max)(consts.theaterModeWeight, (std::min)(1.0f, menuModeWeightOverride));
        }
        consts.theaterDistance = c.theaterDistance;

        // P2: Horizon lock (computed by roll correction smoothing)
        if (c.horizonLock) {
            consts.horizonRollCorrection = m_horizonLock.ComputeRollCorrection(cam.view, c.horizonLockStrength);
            consts.horizonLockStrength = c.horizonLockStrength;
        } else {
            consts.horizonRollCorrection = 0.0f;
            consts.horizonLockStrength = 0.0f;
        }
        consts.floatingHudOpacity = floatingHudEnabled ? (std::min)(1.0f, (std::max)(0.1f, c.hudOpacity)) : 0.0f;
        consts.floatingHudScale = (std::min)(1.35f, (std::max)(0.65f, c.hudScale));

        for (int i = 0; i < 4; ++i) {
            consts.leftEyeFovTan[i] = leftEye.fovTan[i];
            consts.rightEyeFovTan[i] = rightEye.fovTan[i];
        }

        // Derive game color aspect from the actual game color/backbuffer texture dimensions,
        // NEVER from m_currentWidth / m_currentHeight (which are OpenXR eye RT dimensions!).
        uint32_t colorW = (cam.IsValid() && cam.resourceIdentity.width > 0)
            ? cam.resourceIdentity.width
            : Dx12LifecycleManager::Get().GetWidth();
        uint32_t colorH = (cam.IsValid() && cam.resourceIdentity.height > 0)
            ? cam.resourceIdentity.height
            : Dx12LifecycleManager::Get().GetHeight();
        if (colorW == 0 || colorH == 0) {
            colorW = 1920u;
            colorH = 1080u;
        }
        uint32_t depthW = (depth.IsValid() && depth.identity.width > 0) ? depth.identity.width : colorW;
        uint32_t depthH = (depth.IsValid() && depth.identity.height > 0) ? depth.identity.height : colorH;

        float gameAspect = static_cast<float>(colorW) / static_cast<float>(colorH);
        if (gameAspect < 0.5f || gameAspect > 4.0f) gameAspect = 16.0f / 9.0f;

        float gameTanX = 1.0f;
        float gameTanY = 1.0f / gameAspect;
        float p00 = std::abs(cam.projection.m[0][0]);
        float p11 = std::abs(cam.projection.m[1][1]);
        if (p00 > 0.25f && p00 < 5.0f && p11 > 0.25f && p11 < 5.0f) {
            gameTanX = (std::min)(2.50f, (std::max)(0.45f, 1.0f / p00));
            gameTanY = (std::min)(1.80f, (std::max)(0.25f, 1.0f / p11));
        } else {
            auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();
            if (vrOrch && vrOrch->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP) {
                const float oxrSpanY = 0.5f * ((leftEye.fovTan[3] - leftEye.fovTan[2]) +
                                               (rightEye.fovTan[3] - rightEye.fovTan[2])) * 0.5f;
                if (oxrSpanY > 0.35f && oxrSpanY < 2.0f) {
                    gameTanY = (std::min)(1.80f, (std::max)(0.85f, oxrSpanY));
                    gameTanX = (std::min)(2.50f, (std::max)(0.90f, gameTanY * gameAspect));
                }
            }
        }

        const bool effectiveRevZ = cam.reversedZ ||
                                   (depth.convention == DepthConvention::ReverseZ) ||
                                   c.reverseZ;
        // Extract near/far planes from valid game projection when available; fallback to 0.1 / 1000.0
        float nearP = 0.1f;
        float farP = 1000.0f;
        const float p22 = cam.projection.m[2][2];
        const float p32 = cam.projection.m[3][2];
        if (std::isfinite(p22) && std::isfinite(p32) && std::abs(p32) > 1e-4f) {
            if (effectiveRevZ) {
                const float absP22 = std::abs(p22);
                const float absP32 = std::abs(p32);
                if (absP22 < 1e-5f) {
                    // Infinite reverse-Z: p32 = near
                    if (absP32 >= 0.01f && absP32 <= 5.0f) {
                        nearP = absP32;
                        farP = 1000.0f;
                    }
                } else {
                    const float estNear = absP32 / (1.0f + absP22);
                    const float estFar = absP32 / absP22;
                    if (estNear >= 0.01f && estNear <= 5.0f && estFar > estNear + 5.0f && estFar <= 50000.0f) {
                        nearP = estNear;
                        farP = estFar;
                    }
                }
            } else if (std::abs(p22) > 0.5f && std::abs(p22 - 1.0f) > 1e-5f) {
                const float estNear = std::abs(p32 / p22);
                const float estFar = std::abs(p32 / (p22 - (p22 > 0.0f ? 1.0f : -1.0f)));
                if (estNear >= 0.01f && estNear <= 5.0f && estFar > estNear + 5.0f && estFar <= 50000.0f) {
                    nearP = estNear;
                    farP = estFar;
                }
            }
        }
        const auto* vrOrchFov = SubsystemContext::Get().GetVrOrchestrator();
        if (vrOrchFov && vrOrchFov->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP &&
            std::abs(p22) < 1e-5f && std::abs(std::abs(p32) - 0.1f) < 1e-4f) {
            nearP = 0.08f;
        }

        consts.gameTanHalfFovX = gameTanX;
        consts.gameTanHalfFovY = gameTanY;
        float resolvedIpd = (c.ipd > 0.01f && c.ipd < 0.15f) ? c.ipd : 0.064f;
        if (std::abs(resolvedIpd - 0.064f) < 0.0005f && vrOrchFov) {
            const VrFramePosePacket oxrPose = vrOrchFov->GetPoseRig().ReadLatest();
            if (oxrPose.trackingValid && std::isfinite(oxrPose.measuredIpdMeters) &&
                oxrPose.measuredIpdMeters >= 0.052f && oxrPose.measuredIpdMeters <= 0.078f) {
                resolvedIpd = oxrPose.measuredIpdMeters;
            }
        }
        consts.stereoIpd = resolvedIpd;
        const bool isFppStereo = (vrOrchFov && vrOrchFov->GetTelemetrySnapshot().activeCameraMode == STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP);
        const float effectiveConv = (c.convergence > 0.1f) ? c.convergence : 3.5f;
        consts.stereoConvergence = isFppStereo ? (std::max)(effectiveConv, 5.0f) : effectiveConv;
        consts.isReversedZ = effectiveRevZ ? 1u : 0u;
        consts.isLeftHanded = cam.isLeftHanded ? 1u : 0u;
        consts.nearPlane = nearP;
        consts.farPlane = farP;
        consts.colorWidth = colorW;
        consts.colorHeight = colorH;
        uint32_t resolvedUiMode = 0u;
        if (uiOverlay && uiOverlayMode != 0u) {
            D3D12_RESOURCE_DESC uiDesc{};
            if (dx12_seh::SafeGetResourceDesc(uiOverlay, uiDesc) &&
                uiDesc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                uiDesc.Width >= 16u && uiDesc.Height >= 16u && uiDesc.SampleDesc.Count == 1u &&
                (uiDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) == 0) {
                switch (uiDesc.Format) {
                    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                        resolvedUiMode = 2u;
                        break;
                    case DXGI_FORMAT_R8G8B8A8_UNORM:
                    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    case DXGI_FORMAT_B8G8R8A8_UNORM:
                    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                        resolvedUiMode = 1u;
                        break;
                    default:
                        break;
                }
            }
        }
        m_hasActiveUiOverlay = (resolvedUiMode != 0u);

        consts.depthWidth = depthW;
        consts.depthHeight = depthH;
        consts.menuYawDelta = menuYawDelta;
        consts.menuPitchDelta = menuPitchDelta;
        consts.uiOverlayMode = resolvedUiMode;
        consts.uiOverlayAspect = (uiOverlayAspect >= 0.4f && uiOverlayAspect <= 4.0f) ? uiOverlayAspect : (16.0f / 9.0f);
        consts.uiPanelCurvedMenu = uiPanelCurvedMenu ? 1u : 0u;
        consts.laserActive = laserActive ? 1u : 0u;
        if (laserOrigin) {
            consts.laserOriginX = laserOrigin[0];
            consts.laserOriginY = laserOrigin[1];
            consts.laserOriginZ = laserOrigin[2];
        } else {
            consts.laserOriginX = 0.24f;
            consts.laserOriginY = -0.34f;
            consts.laserOriginZ = -0.22f;
        }
        if (laserHit) {
            consts.laserHitX = laserHit[0];
            consts.laserHitY = laserHit[1];
            consts.laserHitZ = laserHit[2];
        } else {
            consts.laserHitX = 0.0f;
            consts.laserHitY = 0.0f;
            consts.laserHitZ = -1.75f;
        }

        if (hudParams) {
            consts.hudPresentationMode = hudParams->hudPresentationMode;
            consts.hudYawDelta = hudParams->hudYawDelta;
            consts.hudPitchDelta = hudParams->hudPitchDelta;
            consts.hudVerticalOffset = hudParams->hudVerticalOffset;
            consts.hudHorizontalOffset = hudParams->hudHorizontalOffset;
            consts.hudBrightnessCap = hudParams->hudBrightnessCap;
            consts.subtitleOpacity = hudParams->subtitleOpacity;
            consts.subtitleDistance = hudParams->subtitleDistance;
            consts.subtitleScale = hudParams->subtitleScale;
            consts.subtitleVerticalOffset = hudParams->subtitleVerticalOffset;
            consts.objectiveOpacity = hudParams->objectiveOpacity;
            consts.objectiveDistance = hudParams->objectiveDistance;
            consts.objectiveScale = hudParams->objectiveScale;
            consts.objectiveHorizontalOffset = hudParams->objectiveHorizontalOffset;
            consts.objectiveVerticalOffset = hudParams->objectiveVerticalOffset;
            consts.modalOpacity = hudParams->modalOpacity;
            if (hudParams->hudPresentationMode != 0u) {
                consts.hudDistance = hudParams->effectiveDistance;
                consts.hudCurvature = hudParams->effectiveCurvature;
                consts.floatingHudScale = hudParams->effectiveScale;
                consts.floatingHudOpacity = floatingHudEnabled ? hudParams->effectiveOpacity : 0.0f;
            }
        } else {
            consts.hudPresentationMode = 0u;
            consts.hudBrightnessCap = 0.90f;
            consts.subtitleDistance = 1.65f;
            consts.subtitleScale = 0.88f;
            consts.subtitleVerticalOffset = -0.22f;
            consts.objectiveDistance = 1.75f;
            consts.objectiveScale = 0.84f;
            consts.objectiveHorizontalOffset = 0.10f;
            consts.objectiveVerticalOffset = -0.04f;
        }

        auto* dstSlotPtr = static_cast<uint8_t*>(m_mappedConstantBuffer) + static_cast<size_t>(slot) * sizeof(DX12StereoShaderConstants);
        memcpy(dstSlotPtr, &consts, sizeof(DX12StereoShaderConstants));

        {
            static uint64_t s_lastColorSig = 0xFFFFFFFFFFFFFFFFULL;
            D3D12_RESOURCE_DESC camD{}, eyeD{}, uiD{};
            const int gameFmt = (cam.IsValid() && cam.resourceIdentity.nativeHandle &&
                                 dx12_seh::SafeGetResourceDesc(reinterpret_cast<ID3D12Resource*>(cam.resourceIdentity.nativeHandle), camD))
                ? static_cast<int>(camD.Format) : static_cast<int>(Dx12LifecycleManager::Get().GetFormat());
            const int eyeFmt = (m_leftEyeTexture && dx12_seh::SafeGetResourceDesc(m_leftEyeTexture.Get(), eyeD))
                ? static_cast<int>(eyeD.Format) : static_cast<int>(m_targetFormat);
            const int uiFmt = (m_hasActiveUiOverlay && uiOverlay && dx12_seh::SafeGetResourceDesc(uiOverlay, uiD))
                ? static_cast<int>(uiD.Format) : 0;
            const uint64_t sig = (static_cast<uint64_t>(gameFmt & 0xFFFF) << 48) |
                                 (static_cast<uint64_t>(eyeFmt & 0xFFFF) << 32) |
                                 (static_cast<uint64_t>(uiFmt & 0xFFFF) << 16) |
                                 (static_cast<uint64_t>(resolvedUiMode & 0xFFu) << 8) |
                                 (consts.srgbCorrection & 0xFFu);
            if (sig != s_lastColorSig) {
                s_lastColorSig = sig;
                LOG_INFO("[COLOR-DIAG] gameFmt=%d eyeFmt=%d uiFmt=%d uiMode=%u srgbCorr=%u",
                         gameFmt, eyeFmt, uiFmt, resolvedUiMode, consts.srgbCorrection);
            }
            {
                static uint64_t s_lastPipeSig = 0xFFFFFFFFFFFFFFFFULL;
                D3D12_RESOURCE_DESC depthD{};
                const bool hasDepthDesc = (depth.IsValid() && depth.identity.nativeHandle &&
                                           dx12_seh::SafeGetResourceDesc(reinterpret_cast<ID3D12Resource*>(depth.identity.nativeHandle), depthD));
                const DXGI_FORMAT depthDxgi = hasDepthDesc ? depthD.Format : DXGI_FORMAT_UNKNOWN;
                const uint32_t depthW = hasDepthDesc ? static_cast<uint32_t>(depthD.Width) : depth.identity.width;
                const uint32_t depthH = hasDepthDesc ? depthD.Height : depth.identity.height;
                const uint64_t pipeSig = sig ^
                                         (static_cast<uint64_t>(depthDxgi) << 11) ^
                                         (static_cast<uint64_t>(depthW) << 21) ^
                                         (static_cast<uint64_t>(m_currentWidth) << 35) ^
                                         (static_cast<uint64_t>(m_targetFormat) << 51);
                if (pipeSig != s_lastPipeSig) {
                    s_lastPipeSig = pipeSig;
                    const DXGI_FORMAT gameDxgi = static_cast<DXGI_FORMAT>(gameFmt);
                    const DXGI_FORMAT eyeDxgi = static_cast<DXGI_FORMAT>(eyeFmt);
                    const DXGI_FORMAT uiDxgi = static_cast<DXGI_FORMAT>(uiFmt);
                    LOG_INFO("[PIPELINE-INIT] gameColor=%ux%u/%s(%d) depth=%ux%u/%s(%d) eyeRT=%ux%u/%s(%d) oxrTarget=%s(%d) ui=%s(%d) srgbCorr=%u dither=%.6f",
                             colorW, colorH, DxgiFormatName(gameDxgi), gameFmt,
                             depthW, depthH, DxgiFormatName(depthDxgi), static_cast<int>(depthDxgi),
                             m_currentWidth, m_currentHeight, DxgiFormatName(eyeDxgi), eyeFmt,
                             DxgiFormatName(m_targetFormat), static_cast<int>(m_targetFormat),
                             DxgiFormatName(uiDxgi), uiFmt,
                             consts.srgbCorrection, consts.outputDitherScale);
                    if (depthW > 0 && depthH > 0 && colorW > 0 && colorH > 0) {
                        static uint32_t s_prevDepthW = 0;
                        static uint32_t s_prevDepthH = 0;
                        static uint32_t s_prevColorW = 0;
                        static uint32_t s_prevColorH = 0;
                        static uint32_t s_depthResChanges = 0;
                        if (s_prevDepthW > 0 && s_prevColorW == colorW && s_prevColorH == colorH &&
                            (s_prevDepthW != depthW || s_prevDepthH != depthH)) {
                            ++s_depthResChanges;
                        }
                        s_prevDepthW = depthW;
                        s_prevDepthH = depthH;
                        s_prevColorW = colorW;
                        s_prevColorH = colorH;
                        const float ratioPct = (100.0f * static_cast<float>(depthW)) / static_cast<float>(colorW);
                        const auto& ini = GetHostConfigIniSummary();
                        LOG_INFO("[RENDER-RES-DIAG] internalDepth=%ux%u (%.1f%% of color=%ux%u) | drsObserved=%d (depthResChanges=%u) | configIni(found=%d upscale=%s/%s drs=%s imgQual=%s texQual=%s poolStd=%s poolHigh=%s)",
                                 depthW, depthH, ratioPct, colorW, colorH,
                                 (s_depthResChanges > 0) ? 1 : 0, s_depthResChanges,
                                 ini.found ? 1 : 0,
                                 ini.upscaleType.c_str(), ini.upscaleMode.c_str(),
                                 ini.drs.c_str(), ini.imageQualityRate.c_str(),
                                 ini.textureQuality.c_str(),
                                 ini.poolStandardMb.c_str(), ini.poolHighMb.c_str());
                    }
                }
            }
        }
    } else {
        m_hasActiveUiOverlay = false;
    }

    bool depthBoundGameTex = false;
    bool uiBoundGameTex = false;
    bool colorOk = false;
    UpdateViews(cam, depth, slot, m_hasActiveUiOverlay ? uiOverlay : nullptr, depthBoundGameTex, uiBoundGameTex, colorOk);

    if (m_mappedConstantBuffer) {
        auto* dstSlotPtr = static_cast<uint8_t*>(m_mappedConstantBuffer) + static_cast<size_t>(slot) * sizeof(DX12StereoShaderConstants);
        if (!depthBoundGameTex || !colorOk) {
            const uint32_t zero = 0u;
            memcpy(dstSlotPtr + offsetof(DX12StereoShaderConstants, shouldAttemptStereo), &zero, sizeof(zero));
        }
        if (m_hasActiveUiOverlay && !uiBoundGameTex) {
            const uint32_t zero = 0u;
            memcpy(dstSlotPtr + offsetof(DX12StereoShaderConstants, uiOverlayMode), &zero, sizeof(zero));
            m_hasActiveUiOverlay = false;
        }
    }
}

void DX12StereoResourceManager::UpdateViews(
    const CameraSnapshot& cam,
    const DepthSnapshot& depth,
    uint32_t frameSlot,
    ID3D12Resource* uiOverlay,
    bool& outDepthBoundGameTex,
    bool& outUiBoundGameTex,
    bool& outColorOk)
{
    outDepthBoundGameTex = false;
    outUiBoundGameTex = false;
    outColorOk = false;
    if (!m_device || !m_cbvSrvUavHeap) return;

    // Offset to SRV section for the active ring-buffered frame slot (HIGH-08)
    const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
    for (uint32_t k = 0; k < 3; ++k) {
        m_slotRetainedResources[slot][k].Reset();
    }

    D3D12_CPU_DESCRIPTOR_HANDLE srvHandle = m_cbvSrvUavHeap->GetCPUDescriptorHandleForHeapStart();
    srvHandle.ptr += static_cast<SIZE_T>(slot * DESCRIPTORS_PER_FRAME + 1) * m_descriptorSize; // Skip CBV

    ID3D12Resource* camRes = (cam.IsValid() && cam.resourceIdentity.nativeHandle) ? 
        reinterpret_cast<ID3D12Resource*>(cam.resourceIdentity.nativeHandle) : 
        Dx12LifecycleManager::Get().GetBackBuffer();

    DXGI_FORMAT colorFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    Microsoft::WRL::ComPtr<ID3D12Resource> retainedCam;
    if (camRes) {
        D3D12_RESOURCE_DESC resDesc = {};
        bool camDescOk = DX12BarrierBridge::SafeRetainTrackedResource(camRes, retainedCam) &&
                         dx12_seh::SafeGetResourceDesc(camRes, resDesc);

        if (!camDescOk) {
            retainedCam.Reset();
            camRes = Dx12LifecycleManager::Get().GetBackBuffer();
            if (camRes) {
                camDescOk = DX12BarrierBridge::SafeRetainTrackedResource(camRes, retainedCam) &&
                            dx12_seh::SafeGetResourceDesc(camRes, resDesc);
            }
        }

        if (camDescOk) {
            colorFmt = (cam.IsValid() && cam.resourceIdentity.format != DXGI_FORMAT_UNKNOWN) ? 
                static_cast<DXGI_FORMAT>(cam.resourceIdentity.format) : resDesc.Format;
            if (colorFmt == DXGI_FORMAT_UNKNOWN) {
                colorFmt = Dx12LifecycleManager::Get().GetFormat();
            }
            
            switch (colorFmt) {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    colorFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
                    break;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    colorFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
                    break;
                case DXGI_FORMAT_R10G10B10A2_TYPELESS:
                    colorFmt = DXGI_FORMAT_R10G10B10A2_UNORM;
                    break;
                case DXGI_FORMAT_R16G16B16A16_TYPELESS:
                    colorFmt = DXGI_FORMAT_R16G16B16A16_FLOAT;
                    break;
                case DXGI_FORMAT_R11G11B10_FLOAT:
                    colorFmt = DXGI_FORMAT_R11G11B10_FLOAT;
                    break;
                default:
                    break;
            }
            if (colorFmt == DXGI_FORMAT_UNKNOWN) {
                colorFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
            }
            
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = colorFmt;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = resDesc.MipLevels > 0 ? resDesc.MipLevels : 1;
            if (dx12_seh::SafeCreateShaderResourceView(m_device.Get(), camRes, &srvDesc, srvHandle)) {
                m_slotRetainedResources[slot][0] = retainedCam;
                outColorOk = true;
            }
        }
    }
    if (!outColorOk && m_dummyColorTexture) {
        D3D12_SHADER_RESOURCE_VIEW_DESC fallbackColorDesc{};
        fallbackColorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        fallbackColorDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        fallbackColorDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        fallbackColorDesc.Texture2D.MipLevels = 1;
        dx12_seh::SafeCreateShaderResourceView(m_device.Get(), m_dummyColorTexture.Get(), &fallbackColorDesc, srvHandle);
    }
    
    srvHandle.ptr += m_descriptorSize;

    ID3D12Resource* depthRes = (depth.IsValid() && depth.identity.nativeHandle) ? 
        reinterpret_cast<ID3D12Resource*>(depth.identity.nativeHandle) : nullptr;
    if (depthRes && depthRes != camRes) {
        Microsoft::WRL::ComPtr<ID3D12Resource> retainedDepth;
        D3D12_RESOURCE_DESC resDesc = {};
        if (DX12BarrierBridge::SafeRetainTrackedResource(depthRes, retainedDepth) &&
            dx12_seh::SafeGetResourceDesc(depthRes, resDesc)) {
            const bool denyShader = (resDesc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
            const bool isTypelessOrFloat = (
                resDesc.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
                resDesc.Format == DXGI_FORMAT_R32_TYPELESS ||
                resDesc.Format == DXGI_FORMAT_R24G8_TYPELESS ||
                resDesc.Format == DXGI_FORMAT_R16_TYPELESS ||
                resDesc.Format == DXGI_FORMAT_R32_FLOAT ||
                resDesc.Format == DXGI_FORMAT_R16_UNORM
            );
            if (!denyShader && isTypelessOrFloat) {
                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Texture2D.MipLevels = resDesc.MipLevels > 0 ? resDesc.MipLevels : 1;

                DXGI_FORMAT actualFmt = (depth.identity.format != DXGI_FORMAT_UNKNOWN) ? 
                    static_cast<DXGI_FORMAT>(depth.identity.format) : resDesc.Format;
                switch (actualFmt) {
                    case DXGI_FORMAT_R32_TYPELESS:
                    case DXGI_FORMAT_D32_FLOAT:
                    case DXGI_FORMAT_R32_FLOAT:
                        srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
                        break;
                    case DXGI_FORMAT_R24G8_TYPELESS:
                    case DXGI_FORMAT_D24_UNORM_S8_UINT:
                    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
                    case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
                        srvDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                        break;
                    case DXGI_FORMAT_R32G8X24_TYPELESS:
                    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
                    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
                    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
                        srvDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                        break;
                    case DXGI_FORMAT_R16_TYPELESS:
                    case DXGI_FORMAT_D16_UNORM:
                    case DXGI_FORMAT_R16_UNORM:
                        srvDesc.Format = DXGI_FORMAT_R16_UNORM;
                        break;
                    default:
                        if (resDesc.Format == DXGI_FORMAT_R24G8_TYPELESS || resDesc.Format == DXGI_FORMAT_D24_UNORM_S8_UINT) {
                            srvDesc.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                        } else if (resDesc.Format == DXGI_FORMAT_R16_TYPELESS || resDesc.Format == DXGI_FORMAT_D16_UNORM) {
                            srvDesc.Format = DXGI_FORMAT_R16_UNORM;
                        } else if (resDesc.Format == DXGI_FORMAT_R32G8X24_TYPELESS || resDesc.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT) {
                            srvDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                        } else {
                            srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
                        }
                        break;
                }
                if (dx12_seh::SafeCreateShaderResourceView(m_device.Get(), depthRes, &srvDesc, srvHandle)) {
                    m_slotRetainedResources[slot][1] = retainedDepth;
                    outDepthBoundGameTex = true;
                }
            }
        }
    }
    if (!outDepthBoundGameTex) {
        BindDummyDepthSrvLocked(slot);
    }

    // t2: Transparent UI Overlay SRV (slot + 3) — always populated with a valid descriptor
    srvHandle.ptr += m_descriptorSize;
    if (uiOverlay) {
        Microsoft::WRL::ComPtr<ID3D12Resource> retainedUi;
        const bool isOwnedSnapshot = DX12UiSurfaceBridge::IsOwnedUiSnapshotResource(uiOverlay);
        bool uiLiveOk = false;
        if (isOwnedSnapshot) {
            if (dx12_seh::SafeAddRefResource(uiOverlay)) {
                retainedUi.Attach(uiOverlay);
                uiLiveOk = true;
            }
        } else {
            uiLiveOk = DX12BarrierBridge::SafeRetainTrackedResource(uiOverlay, retainedUi);
        }

        D3D12_RESOURCE_DESC uiDesc{};
        if (uiLiveOk && dx12_seh::SafeGetResourceDesc(uiOverlay, uiDesc)) {
            DXGI_FORMAT uiFmt = uiDesc.Format;
            switch (uiFmt) {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:    uiFmt = DXGI_FORMAT_R8G8B8A8_UNORM; break;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:    uiFmt = DXGI_FORMAT_B8G8R8A8_UNORM; break;
                case DXGI_FORMAT_R10G10B10A2_TYPELESS: uiFmt = DXGI_FORMAT_R10G10B10A2_UNORM; break;
                case DXGI_FORMAT_R16G16B16A16_TYPELESS:uiFmt = DXGI_FORMAT_R16G16B16A16_FLOAT; break;
                default: break;
            }
            if (uiFmt == DXGI_FORMAT_UNKNOWN) uiFmt = colorFmt;
            D3D12_SHADER_RESOURCE_VIEW_DESC uiSrv{};
            uiSrv.Format = uiFmt;
            uiSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            uiSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            uiSrv.Texture2D.MipLevels = uiDesc.MipLevels > 0 ? uiDesc.MipLevels : 1;
            if (dx12_seh::SafeCreateShaderResourceView(m_device.Get(), uiOverlay, &uiSrv, srvHandle)) {
                m_slotRetainedResources[slot][2] = retainedUi;
                outUiBoundGameTex = true;
            }
        }
    }
    if (!outUiBoundGameTex) {
        BindDummyUiSrvLocked(slot);
    }
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12StereoResourceManager::GetCbvGpuHandle() const {
    if (!m_cbvSrvUavHeap) return {0};
    auto handle = m_cbvSrvUavHeap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<UINT64>(m_activeFrameSlot * DESCRIPTORS_PER_FRAME) * m_descriptorSize;
    return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12StereoResourceManager::GetSrvGpuHandle() const {
    if (!m_cbvSrvUavHeap) return {0};
    auto handle = m_cbvSrvUavHeap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<UINT64>(m_activeFrameSlot * DESCRIPTORS_PER_FRAME + 1) * m_descriptorSize;
    return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12StereoResourceManager::GetUavGpuHandle() const {
    if (!m_cbvSrvUavHeap) return {0};
    auto handle = m_cbvSrvUavHeap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<UINT64>(m_activeFrameSlot * DESCRIPTORS_PER_FRAME + 4) * m_descriptorSize;
    return handle;
}

} // namespace vrinject
