#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include "rendering/dx12/musashi_menu_hands_mesh.h"
#include "rendering/hand_rig_renderer.h"
#include "vr/vr_pose_rig.h"

namespace vrinject {

enum class ViewmodelRenderMode : uint8_t {
    FppKatana = 0,
    MenuHands = 1
};

struct MenuHandBeamDesc {
    bool  active = false;
    bool  isPrimaryPointer = false;
    float origin[3] = { 0.0f, 0.0f, -0.35f };
    float hit[3] = { 0.0f, 0.0f, -1.75f };
};

struct MenuHandBeams {
    MenuHandBeamDesc left{};
    MenuHandBeamDesc right{};
};

// Renders a lightweight hardware-accelerated stereoscopic 3D First-Person Hands + Katana
// (or 5-finger articulated OpenXR Menu/Flat-Screen Hands + dual index laser beams) viewmodel into
// both Left and Right eye targets using true OpenXR asymmetric per-eye frustums and live controller poses.
class DX12FppViewmodelRenderer {
public:
    // Exact tip of the extended Musashi index fingers in OpenXR aimPose local space (+X right, +Y up, -Z forward).
    static constexpr float kLeftIndexTipLocal[3] = {
        kMusashiLeftTipLocal[0], kMusashiLeftTipLocal[1], kMusashiLeftTipLocal[2]
    };
    static constexpr float kRightIndexTipLocal[3] = {
        kMusashiRightTipLocal[0], kMusashiRightTipLocal[1], kMusashiRightTipLocal[2]
    };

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
        bool authorized = false,
        ViewmodelRenderMode mode = ViewmodelRenderMode::FppKatana,
        const MenuHandBeams* menuBeams = nullptr,
        const HandRigVisualFrame* handRigOverride = nullptr);

private:
    bool EnsurePipelineForFormat(ID3D12Device* device, DXGI_FORMAT rtvFormat);
    bool EnsureDepthStencil(ID3D12Device* device, UINT width, UINT height);
    bool BuildGeometry(ID3D12Device* device);

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pso;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_beamPso;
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
    uint32_t m_menuLeftIndexStart = 0;
    uint32_t m_menuLeftIndexCount = 0;
    uint32_t m_menuRightIndexStart = 0;
    uint32_t m_menuRightIndexCount = 0;
    uint32_t m_beamCoreIndexStart = 0;
    uint32_t m_beamCoreIndexCount = 0;
    uint32_t m_beamHaloIndexStart = 0;
    uint32_t m_beamHaloIndexCount = 0;
    uint32_t m_beamDotIndexStart = 0;
    uint32_t m_beamDotIndexCount = 0;
    DXGI_FORMAT m_rtvFormat = DXGI_FORMAT_UNKNOWN;
    UINT m_rtvInc = 0;
    UINT m_dsvWidth = 0;
    UINT m_dsvHeight = 0;
    bool m_initialized = false;
};

} // namespace vrinject
