#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include "vr/vr_pose_rig.h"

namespace vrinject {

// Renders a lightweight hardware-accelerated stereoscopic 3D First-Person Hands + Katana
// viewmodel into both Left and Right eye targets using true OpenXR asymmetric per-eye frustums
// and live OpenXR controller poses (with an ergonomic resting samurai stance fallback when KBM/gamepad is used).
class DX12FppViewmodelRenderer {
public:
    DX12FppViewmodelRenderer() = default;
    ~DX12FppViewmodelRenderer();

    bool Initialize(ID3D12Device* device, DXGI_FORMAT rtvFormat);
    void Shutdown();

    bool Render(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* cmdList,
        ID3D12Resource* leftEye,
        ID3D12Resource* rightEye,
        const VrFramePosePacket& posePacket,
        float timeSeconds,
        bool authorized = false);

private:
    bool EnsurePipelineForFormat(ID3D12Device* device, DXGI_FORMAT rtvFormat);
    bool EnsureDepthStencil(ID3D12Device* device, UINT width, UINT height);
    bool BuildGeometry(ID3D12Device* device);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_depthStencil;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vbView{};
    D3D12_INDEX_BUFFER_VIEW m_ibView{};
    uint32_t m_leftIndexStart = 0;
    uint32_t m_leftIndexCount = 0;
    uint32_t m_rightIndexStart = 0;
    uint32_t m_rightIndexCount = 0;
    DXGI_FORMAT m_rtvFormat = DXGI_FORMAT_UNKNOWN;
    UINT m_rtvInc = 0;
    UINT m_dsvWidth = 0;
    UINT m_dsvHeight = 0;
    bool m_initialized = false;
};

} // namespace vrinject
