#include "rendering/dx11/dx11_graphics_backend.h"
#include "heuristics/camera_lock_manager.h"
#include "heuristics/depth_lock_manager.h"
#include "core/subsystem_context.h"
#include "core/performance_profiler.h"
#include "core/gpu_profiler.h"
#include "core/runtime_state_monitor.h"
#include "rendering/stereo/stereo_pipeline.h"
#include "openxr/openxr_runtime_manager.h"
#include "openxr/openxr_swapchain_manager.h"
#include "openxr/openxr_frame_submitter.h"
#include "rendering/dx11/imgui_dx11_integration.h"
#include "core/overlay_manager.h"
#include <wrl/client.h>
#include <dxgi.h>

namespace vrinject {

DX11GraphicsBackend::DX11GraphicsBackend() {
}

DX11GraphicsBackend::~DX11GraphicsBackend() {
    Shutdown();
}

bool DX11GraphicsBackend::Initialize(void* nativeDevice, void* nativeContext) {
    m_device = static_cast<ID3D11Device*>(nativeDevice);
    m_context = static_cast<ID3D11DeviceContext*>(nativeContext);
    m_resourceManager = std::make_unique<StereoResourceManager>(m_device);
    m_stereoRenderer = std::make_unique<StereoRenderer>();
    if (m_stereoRenderer) {
        m_stereoRenderer->SetState(StereoRendererState::READY);
    }
    if (m_device && m_context) {
        ImGuiDX11Integration::GetInstance().Initialize(m_device, m_context);
    }
    return m_stereoRenderer != nullptr;
}

void DX11GraphicsBackend::Shutdown() {
    ImGuiDX11Integration::GetInstance().Shutdown();
    m_stereoRenderer.reset();
    m_resourceManager.reset();
    m_device = nullptr;
    m_context = nullptr;
}

void DX11GraphicsBackend::ReleaseResources() {
    if (m_resourceManager) {
        m_resourceManager->ReleaseResources();
    }
}

void DX11GraphicsBackend::SetState(StereoRendererState state) {
    if (m_stereoRenderer) m_stereoRenderer->SetState(state);
}

StereoRendererState DX11GraphicsBackend::GetState() const {
    return m_stereoRenderer ? m_stereoRenderer->GetState() : StereoRendererState::UNINITIALIZED;
}

bool DX11GraphicsBackend::Healthy() const {
    return m_device != nullptr && m_context != nullptr;
}

CameraSnapshot DX11GraphicsBackend::GetCamera() {
    return SubsystemContext::Get().GetCameraLockManager()->GetSnapshot();
}

DepthSnapshot DX11GraphicsBackend::GetDepth() {
    return SubsystemContext::Get().GetDepthLockManager()->GetSnapshot();
}

void* DX11GraphicsBackend::GetLeftEyeTexture() {
    return m_resourceManager ? m_resourceManager->GetLeftEyeTexture() : nullptr;
}

void* DX11GraphicsBackend::GetRightEyeTexture() {
    return m_resourceManager ? m_resourceManager->GetRightEyeTexture() : nullptr;
}

void DX11GraphicsBackend::RenderStereo(
    const RenderFrameSnapshot& frameSnapshot,
    const CameraSnapshot& camSnapshot, 
    const DepthSnapshot& depthSnapshot, 
    const StereoParams& params,
    bool shouldAttemptStereo,
    void* uiMaskHandle) 
{
    if (!m_stereoRenderer || !m_context) {
        return;
    }

    uint32_t width = (m_targetWidth > 0) ? m_targetWidth : frameSnapshot.width;
    uint32_t height = (m_targetHeight > 0) ? m_targetHeight : frameSnapshot.height;
    if (width == 0) width = depthSnapshot.identity.width;
    if (height == 0) height = depthSnapshot.identity.height;
    if (width == 0) width = 1920;
    if (height == 0) height = 1080;

    StereoConstants constants;
    constants.ipd = params.ipd;
    constants.nearPlane = params.nearPlane;
    constants.farPlane = params.farPlane;
    constants.convergence = params.convergence;
    constants.enableASW = params.enableASW;
    constants.aswTargetFps = params.aswTargetFps;

    EyeView leftEye, rightEye;
    StereoCameraGenerator::Generate(frameSnapshot, camSnapshot, constants, leftEye, rightEye);
    
    StereoFrameContext frameCtx = StereoFrameBuilder::Build(
        camSnapshot.frame,
        camSnapshot, 
        depthSnapshot,
        leftEye,
        rightEye,
        constants,
        width,
        height
    );
    
    // Determine target format: OpenXR swapchain format takes precedence over game format.
    // If the game format is HDR / 10-bit (R10G10B10A2) or float (R16G16B16A16), normalize to R8G8B8A8
    // so OpenXR can ingest it and D3D11 CopyResource succeeds without black screen.
    DXGI_FORMAT targetFmt = (m_targetFormat != DXGI_FORMAT_UNKNOWN) 
        ? m_targetFormat 
        : static_cast<DXGI_FORMAT>(frameSnapshot.format);

    if (targetFmt == DXGI_FORMAT_R10G10B10A2_UNORM || 
        targetFmt == DXGI_FORMAT_R10G10B10A2_TYPELESS ||
        targetFmt == DXGI_FORMAT_R10G10B10A2_UINT ||
        targetFmt == DXGI_FORMAT_R16G16B16A16_FLOAT ||
        targetFmt == DXGI_FORMAT_R16G16B16A16_UNORM ||
        targetFmt == DXGI_FORMAT_UNKNOWN) {
        targetFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    }

    if (!m_resourceManager->Initialize(width, height, targetFmt)) {
        return;
    }

    // The compute shader samples the game's colour and depth. Those live behind
    // the resource identities the lock managers captured this frame: colour is
    // the swapchain backbuffer stamped in by FrameCoordinator, depth is the
    // locked depth target. Both arrive as raw ID3D11Texture2D*.
    auto* gameColorTex = static_cast<ID3D11Texture2D*>(camSnapshot.resourceIdentity.nativeHandle);
    if (!gameColorTex) {
        gameColorTex = static_cast<ID3D11Texture2D*>(frameSnapshot.backBuffer);
    }
    auto* gameDepthTex = static_cast<ID3D11Texture2D*>(depthSnapshot.identity.nativeHandle);

    // Bail rather than dispatch with nulls.
    if (!m_resourceManager->EnsureSourceViews(m_context, gameColorTex, gameDepthTex)) {
        m_lastRenderOk = false;
        return;
    }

    if (m_stereoRenderer->GetState() == StereoRendererState::UNINITIALIZED) {
        m_stereoRenderer->SetState(StereoRendererState::READY);
    }

    m_lastRenderOk = m_stereoRenderer->RenderStereoFrame(
        m_context,
        m_resourceManager.get(),
        frameCtx,
        m_resourceManager->GetGameColorSRV(),
        m_resourceManager->GetGameDepthSRV(),
        shouldAttemptStereo
    );
}

bool DX11GraphicsBackend::CreateOpenXRSession(openxr::OpenXRRuntimeManager* xrRuntime, const RenderFrameSnapshot& snapshot) {
    if (!xrRuntime) return false;
    return xrRuntime->CreateSession(static_cast<ID3D11Device*>(snapshot.nativeDevice));
}

void DX11GraphicsBackend::SubmitStereoFrame(
    openxr::OpenXRRuntimeManager* xrRuntime,
    openxr::OpenXRSwapchainManager* oxrSwapchain,
    openxr::OpenXRFrameSubmitter* oxrSubmitter,
    RenderFrameSnapshot& currentSnapshot,
    const CameraSnapshot& camSnapshot,
    const DepthSnapshot& depthSnapshot,
    const StereoParams& params,
    RuntimeStateMonitor& stateMonitor,
    PerformanceProfiler& cpuProfiler,
    GpuProfiler& gpuProfiler,
    bool shouldAttemptStereo,
    void* uiMaskHandle
) {
    XrPosef leftPose, rightPose;
    XrFovf leftFov, rightFov;

    if (oxrSwapchain) {
        m_targetFormat = static_cast<DXGI_FORMAT>(oxrSwapchain->GetFormat());
        m_targetWidth = oxrSwapchain->GetWidth();
        m_targetHeight = oxrSwapchain->GetHeight();
    }

    {
        ScopedCpuTimer oxrTimer(&cpuProfiler, CpuSegment::OpenXrSubmission);
        gpuProfiler.BeginSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                 GpuSegment::OpenXrSubmission);

        if (oxrSubmitter->BeginAndAcquireDX11(xrRuntime->GetSession(),
                                              xrRuntime->GetReferenceSpace(),
                                              oxrSwapchain,
                                              leftPose, leftFov, rightPose, rightFov)) {
            openxr::OpenXRFrameSubmitter::ScopedSubmissionGuard oxrGuard(
                oxrSubmitter, xrRuntime->GetSession(), oxrSwapchain);
            currentSnapshot.leftPose = leftPose;
            currentSnapshot.leftFov = leftFov;
            currentSnapshot.rightPose = rightPose;
            currentSnapshot.rightFov = rightFov;
            OverlayManager::GetInstance().SetEyeStereoCalibrationRadians(
                leftFov.angleLeft, leftFov.angleRight, leftFov.angleDown, leftFov.angleUp,
                rightFov.angleLeft, rightFov.angleRight, rightFov.angleDown, rightFov.angleUp,
                params.ipd);

            gpuProfiler.EndSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                   GpuSegment::OpenXrSubmission);

            // Determine which textures to submit to OpenXR
            ID3D11Texture2D* leftSubmit = nullptr;
            ID3D11Texture2D* rightSubmit = nullptr;

            // Render stereo / monoscopic frame through compute pipeline to apply color linearization & alpha
            RenderStereo(currentSnapshot, camSnapshot, depthSnapshot, params, shouldAttemptStereo, uiMaskHandle);
            if (m_lastRenderOk) {
                leftSubmit = static_cast<ID3D11Texture2D*>(GetLeftEyeTexture());
                rightSubmit = static_cast<ID3D11Texture2D*>(GetRightEyeTexture());
            }

            // Monoscopic raw fallback: if compute shader produced nulls or failed
            // (heuristic failed, compute shader error, uninitialized state, etc.), copy the game's
            // raw backbuffer directly to both eyes. The player sees a flat 2D
            // view in the headset, but at least it's not black.
            if (!leftSubmit || !rightSubmit || !m_lastRenderOk) {
                auto* gameBackBuffer = static_cast<ID3D11Texture2D*>(currentSnapshot.backBuffer);
                
                // Last-resort: if backBuffer is null (lifecycle not ready), try
                // grabbing it directly from the swapchain. This handles edge cases
                // where the game just started or the lifecycle manager hasn't rebuilt.
                Microsoft::WRL::ComPtr<ID3D11Texture2D> directBackBuffer;
                if (!gameBackBuffer && currentSnapshot.nativeSwapchain) {
                    auto* swapChain = static_cast<IDXGISwapChain*>(currentSnapshot.nativeSwapchain);
                    if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&directBackBuffer)))) {
                        gameBackBuffer = directBackBuffer.Get();
                    }
                }
                
                if (gameBackBuffer) {
                    leftSubmit = gameBackBuffer;
                    rightSubmit = gameBackBuffer;
                }
            }

            gpuProfiler.EndSegment(
                static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                GpuSegment::StereoCompute);
            gpuProfiler.BeginSegment(
                static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                GpuSegment::TextureCopies);

            stateMonitor.UpdateStereoHealth(leftSubmit != nullptr);

            gpuProfiler.BeginSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                     GpuSegment::OpenXrSubmission);

            // Render In-Headset ImGui Overlay onto dedicated OpenXR XrCompositionLayerQuad
            // so the OpenXR compositor reprojects it cleanly for every headset's asymmetric FOV
            // and IPD with zero double vision. Falls back to direct eye-buffer draw if quad fails.
            static bool s_wasOverlayVisible = false;
            bool overlayVisible = OverlayManager::GetInstance().IsOverlayVisible();
            bool overlayJustOpened = overlayVisible && !s_wasOverlayVisible;
            s_wasOverlayVisible = overlayVisible;

            bool overlaySubmittedViaQuad = false;
            if (overlayVisible && oxrSwapchain && xrRuntime) {
                auto* d3d11Context = static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext);
                ImGuiDX11Integration::GetInstance().Initialize(m_device, d3d11Context);

                const uint32_t hudW = 1280;
                const uint32_t hudH = 720;
                if (oxrSwapchain->GetHudSwapchain() == XR_NULL_HANDLE) {
                    oxrSwapchain->CreateHudSwapchain(
                        xrRuntime->GetSession(),
                        oxrSwapchain->GetFormat(),
                        hudW, hudH,
                        GraphicsBackend::DX11);
                }

                if (oxrSwapchain->GetHudSwapchain() != XR_NULL_HANDLE) {
                    uint32_t hudImageIndex = 0;
                    if (oxrSwapchain->AcquireHudImage(hudImageIndex)) {
                        if (oxrSwapchain->WaitHudImage()) {
                            ID3D11Texture2D* hudDest = oxrSwapchain->GetHudSwapchainImageD3D11(hudImageIndex);
                            if (hudDest && ImGuiDX11Integration::GetInstance().RenderToOverlayQuad(m_device, d3d11Context, hudDest)) {
                                XrPosef midHeadPose = leftPose;
                                midHeadPose.position.x = 0.5f * (leftPose.position.x + rightPose.position.x);
                                midHeadPose.position.y = 0.5f * (leftPose.position.y + rightPose.position.y);
                                midHeadPose.position.z = 0.5f * (leftPose.position.z + rightPose.position.z);
                                oxrSubmitter->SetHudQuadAnchored(
                                    oxrSwapchain->GetHudSwapchain(),
                                    oxrSwapchain->GetHudWidth(),
                                    oxrSwapchain->GetHudHeight(),
                                    midHeadPose,
                                    overlayJustOpened);
                                overlaySubmittedViaQuad = true;
                            }
                        }
                        oxrSwapchain->ReleaseHudImage();
                    }
                }

                if (!overlaySubmittedViaQuad && leftSubmit) {
                    ImGuiDX11Integration::GetInstance().Render(m_device, d3d11Context, leftSubmit, rightSubmit);
                }
            }

            // Handle floating HUD quad submission if UI layer is detected (when ImGui overlay is closed)
            if (!overlaySubmittedViaQuad) {
                if (uiMaskHandle && oxrSwapchain && oxrSwapchain->GetHudSwapchain() != XR_NULL_HANDLE) {
                    uint32_t hudImageIndex = 0;
                    if (oxrSwapchain->AcquireHudImage(hudImageIndex)) {
                        bool copied = false;
                        if (oxrSwapchain->WaitHudImage()) {
                            ID3D11Texture2D* hudDest = oxrSwapchain->GetHudSwapchainImageD3D11(hudImageIndex);
                            auto* d3d11Context = static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext);
                            if (hudDest && d3d11Context) {
                                d3d11Context->CopyResource(hudDest, static_cast<ID3D11Resource*>(uiMaskHandle));
                                copied = true;
                            }
                        }
                        // Always release acquired HUD image even if WaitHudImage failed (HIGH-09)
                        oxrSwapchain->ReleaseHudImage();
                        if (copied) {
                            const uint32_t hudW = oxrSwapchain->GetHudWidth() > 0 ? oxrSwapchain->GetHudWidth() : currentSnapshot.width;
                            const uint32_t hudH = oxrSwapchain->GetHudHeight() > 0 ? oxrSwapchain->GetHudHeight() : currentSnapshot.height;
                            oxrSubmitter->SetHudQuad(oxrSwapchain->GetHudSwapchain(), hudW, hudH);
                        } else {
                            oxrSubmitter->ClearHudQuad();
                        }
                    }
                } else {
                    oxrSubmitter->ClearHudQuad();
                }
            }

            bool isCinema = false;
            float cinemaDist = 2.5f;
            const auto* cfgMgr = SubsystemContext::Get().GetConfig();
            if (cfgMgr) {
                const auto& cfg = cfgMgr->GetConfig();
                if (cfg.forceCinemaMode) isCinema = true;
                if (cfg.theaterDistance >= 1.0f) cinemaDist = cfg.theaterDistance;
            }
            float submitW = (oxrSwapchain && oxrSwapchain->GetWidth() > 0) ? static_cast<float>(oxrSwapchain->GetWidth()) : static_cast<float>(currentSnapshot.width);
            float submitH = (oxrSwapchain && oxrSwapchain->GetHeight() > 0) ? static_cast<float>(oxrSwapchain->GetHeight()) : static_cast<float>(currentSnapshot.height);
            oxrSubmitter->SetCinemaQuad(isCinema, cinemaDist, submitW, submitH);

            oxrSubmitter->ReleaseAndEndDX11(
                xrRuntime->GetSession(), xrRuntime->GetReferenceSpace(),
                oxrSwapchain,
                static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                leftSubmit,
                rightSubmit);
            oxrGuard.Commit();

            gpuProfiler.EndSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                   GpuSegment::OpenXrSubmission);
            gpuProfiler.EndSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                   GpuSegment::TextureCopies);
            
            stateMonitor.UpdateOpenXrHealth(true);
        } else {
            gpuProfiler.EndSegment(static_cast<ID3D11DeviceContext*>(currentSnapshot.nativeContext),
                                   GpuSegment::OpenXrSubmission);
            stateMonitor.UpdateOpenXrHealth(false);
        }
    }
}

} // namespace vrinject
