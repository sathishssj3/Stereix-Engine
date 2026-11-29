#include "rendering/dx12/dx12_pipeline_state_cache.h"
#include <cassert>
#include <iostream>
#include <d3dcompiler.h>

#pragma comment(lib, "d3dcompiler.lib")

namespace vrinject {

DX12PipelineStateCache::~DX12PipelineStateCache() {
    Shutdown();
}

bool DX12PipelineStateCache::Initialize(ID3D12Device* device) {
    SetSafeCreationPhase(true);
    
    // Pre-cache root signature and PSO
    GetStereoRootSignature(device);
    GetStereoPSO(device);
    
    SetSafeCreationPhase(false);
    
    // m_stereoPSO might be null until we have the real HLSL shader
    return m_stereoRootSignature != nullptr;
}

void DX12PipelineStateCache::Shutdown() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_stereoPSO.Reset();
    m_stereoRootSignature.Reset();
}

void DX12PipelineStateCache::SetSafeCreationPhase(bool isSafe) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_isSafeCreationPhase = isSafe;
}

ID3D12RootSignature* DX12PipelineStateCache::GetStereoRootSignature(ID3D12Device* device) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    
    if (m_stereoRootSignature) {
        return m_stereoRootSignature.Get();
    }
    
    // STRICT CONSTRAINT ENFORCEMENT
    // Zero per-frame Root Signature creation. Must be initialized during safe phases.
    if (!m_isSafeCreationPhase) {
        std::cerr << "CRITICAL ERROR: Attempting to create RootSignature outside of Initialize/Resize phase!" << std::endl;
        assert(false && "Zero per-frame root signature creation constraint violated!");
        return nullptr;
    }
    
    // Root Signature definition for compute (CBV, SRV, UAV)
    D3D12_DESCRIPTOR_RANGE ranges[3] = {};
    // CBV
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    ranges[0].NumDescriptors = 1;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].RegisterSpace = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    
    // SRV
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[1].NumDescriptors = 3; // Camera (t0), Depth (t1), Transparent UI Overlay (t2)
    ranges[1].BaseShaderRegister = 0;
    ranges[1].RegisterSpace = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    // UAV
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[2].NumDescriptors = 2; // Left Eye, Right Eye
    ranges[2].BaseShaderRegister = 0;
    ranges[2].RegisterSpace = 0;
    ranges[2].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER rootParameters[3] = {};
    rootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParameters[0].DescriptorTable.NumDescriptorRanges = 1;
    rootParameters[0].DescriptorTable.pDescriptorRanges = &ranges[0];
    rootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    rootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
    rootParameters[1].DescriptorTable.pDescriptorRanges = &ranges[1];
    rootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    rootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
    rootParameters[2].DescriptorTable.pDescriptorRanges = &ranges[2];
    rootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    
    // Static samplers: s0 = High Quality Anisotropic (color), s1 = Point-Clamp (exact depth texels)
    D3D12_STATIC_SAMPLER_DESC samplers[2] = {};
    samplers[0].Filter = D3D12_FILTER_ANISOTROPIC;
    samplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[0].MipLODBias = 0;
    samplers[0].MaxAnisotropy = 16;
    samplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    samplers[0].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    samplers[0].MinLOD = 0.0f;
    samplers[0].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[0].ShaderRegister = 0;
    samplers[0].RegisterSpace = 0;
    samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].MipLODBias = 0;
    samplers[1].MaxAnisotropy = 1;
    samplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    samplers[1].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    samplers[1].MinLOD = 0.0f;
    samplers[1].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[1].ShaderRegister = 1;
    samplers[1].RegisterSpace = 0;
    samplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc = {};
    rootSignatureDesc.NumParameters = 3;
    rootSignatureDesc.pParameters = rootParameters;
    rootSignatureDesc.NumStaticSamplers = 2;
    rootSignatureDesc.pStaticSamplers = samplers;
    rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3DBlob> signature;
    Microsoft::WRL::ComPtr<ID3DBlob> error;
    if (FAILED(D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error))) {
        if (error) {
            std::cerr << "Root Signature Serialization Error: " << (char*)error->GetBufferPointer() << std::endl;
        }
        return nullptr;
    }

    if (FAILED(device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&m_stereoRootSignature)))) {
        return nullptr;
    }

    return m_stereoRootSignature.Get();
}

#include "stereo_reprojection_cs_dx12.h"

ID3D12PipelineState* DX12PipelineStateCache::GetStereoPSO(ID3D12Device* device) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    
    // Return cached PSO if available
    if (m_stereoPSO) {
        return m_stereoPSO.Get();
    }
    
    if (!device) return nullptr;

    ID3D12RootSignature* rootSig = GetStereoRootSignature(device);
    if (!rootSig) {
        return nullptr;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.pRootSignature = rootSig;
    psoDesc.CS = { g_stereo_reprojection_DX12, sizeof(g_stereo_reprojection_DX12) };
    psoDesc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

    HRESULT hr = device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&m_stereoPSO));
    if (FAILED(hr)) {
        std::cerr << "DX12PipelineStateCache: Failed to create Stereo Compute PSO from precompiled bytecode! HRESULT: " << hr << std::endl;
        std::vector<uint8_t> fallbackBytecode;
        if (CompileShader(L"shaders/stereo_reprojection.hlsl", "CSMain", "cs_5_1", fallbackBytecode)) {
            psoDesc.CS = { fallbackBytecode.data(), fallbackBytecode.size() };
            if (SUCCEEDED(device->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&m_stereoPSO)))) {
                std::cerr << "DX12PipelineStateCache: Successfully recovered using dynamically compiled HLSL!" << std::endl;
                return m_stereoPSO.Get();
            }
        }
        return nullptr;
    }

    return m_stereoPSO.Get();
}

bool DX12PipelineStateCache::CompileShader(const std::wstring& filename, const std::string& entrypoint, const std::string& target, std::vector<uint8_t>& outBytecode) {
    Microsoft::WRL::ComPtr<ID3DBlob> codeBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> errorBlob;
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;

    HRESULT hr = D3DCompileFromFile(
        filename.c_str(),
        nullptr,
        D3D_COMPILE_STANDARD_FILE_INCLUDE,
        entrypoint.c_str(),
        target.c_str(),
        flags,
        0,
        &codeBlob,
        &errorBlob
    );

    if (SUCCEEDED(hr) && codeBlob) {
        outBytecode.resize(codeBlob->GetBufferSize());
        std::memcpy(outBytecode.data(), codeBlob->GetBufferPointer(), codeBlob->GetBufferSize());
        return true;
    }

    if (errorBlob) {
        std::cerr << "DX12PipelineStateCache: Dynamic compile error: " << (char*)errorBlob->GetBufferPointer() << std::endl;
    }
    return false;
}

} // namespace vrinject
