#include "core/frame_coordinator.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>
#include "rendering/dx11/dx11_graphics_backend.h"
#include "rendering/dx12/dx12_graphics_backend.h"
#include "rendering/vulkan/vulkan_graphics_backend.h"
#include "rendering/dx11/dx11_resource_validator.h"
#include "core/logger.h"

#include "memory_scanner/camera_delta_tracker.h"
#include "memory_scanner/page_scanner.h"
#include "heuristics/camera_lock_manager.h"
#include "heuristics/camera_classifier.h"
#include "heuristics/camera_ranking_engine.h"
#include "heuristics/camera_validator.h"
#include "heuristics/candidate_collector.h"
#include "heuristics/depth_candidate_collector.h"
#include "heuristics/depth_lock_manager.h"
#include "core/diagnostic_context.h"
#include "core/subsystem_context.h"
#include "core/engine_detector.h"
#include "hooks/input_hook.h"
#include "core/overlay_manager.h"
#include <windows.h>

#include "ai/backend/dx11_ai_backend.h"
#include "ai/backend/dx12_ai_backend.h"
#include "ai/backend/vulkan_ai_backend.h"

namespace vrinject {

struct FrameCoordinatorOxrInitState {
  std::mutex runtimeMutex;
  std::unique_ptr<openxr::OpenXRRuntimeManager> pendingRuntime;
  std::thread initThread;
  std::atomic<bool> initInProgress{false};
  std::atomic<bool> shuttingDown{false};
  std::chrono::steady_clock::time_point lastInitAttempt{};
  std::chrono::steady_clock::time_point lastFrameTime{};
  bool overlayInitialized = false;
  bool refreshRateRequested = false;
  bool forceRecenterNextFrame = false;
  bool posePublishedThisFrame = false;
};

FrameCoordinator::FrameCoordinator()
    : m_oxrInitState(std::make_unique<FrameCoordinatorOxrInitState>()) {}

FrameCoordinator::~FrameCoordinator() {
  if (m_oxrInitState) {
    m_oxrInitState->shuttingDown.store(true, std::memory_order_release);
    if (m_oxrInitState->initThread.joinable()) {
      m_oxrInitState->initThread.join();
    }
  }
  if (m_oxrSubmitter) {
    m_oxrSubmitter->SetPostLocateCallback(nullptr);
    m_oxrSubmitter->BeginShutdown();
  }
  m_oxrSwapchain.reset();
  m_oxrRuntime.reset();
  if (m_oxrInitState) {
    std::lock_guard<std::mutex> lock(m_oxrInitState->runtimeMutex);
    m_oxrInitState->pendingRuntime.reset();
  }
  m_oxrSubmitter.reset();
}

void FrameCoordinator::OnPresentBegin(const RenderFrameSnapshot &snapshot) {
  if (m_frameActive) {
    LOG_WARN("FrameCoordinator: Re-entrant OnPresentBegin detected! Forcing "
             "EndFrame.");
    OnPresentEnd();
  }

  ScopedCpuTimer frameTimer(&m_cpuProfiler, CpuSegment::EntireFrame);

  m_currentSnapshot = snapshot;
  m_frameActive = true;
  // ScopedFrame runs OnPresentBegin inside its constructor, so an exception thrown here
  // would skip ~ScopedFrame(); roll back active frame state automatically on any throw.
  struct FrameBeginRollbackGuard {
    FrameCoordinator& coordinator;
    bool committed = false;
    ~FrameBeginRollbackGuard() {
      if (!committed) {
        coordinator.OnPresentEnd();
      }
    }
  } rollbackGuard{*this};

  m_globalFrameCounter++;

  m_stateMonitor.BeginFrame(m_globalFrameCounter);

  if (m_currentSnapshot.backend == GraphicsBackend::DX11) {
    m_gpuProfiler.BeginFrame(
        static_cast<ID3D11DeviceContext *>(m_currentSnapshot.nativeContext),
        m_globalFrameCounter);

    auto validation = Dx11ResourceValidator::Validate(m_currentSnapshot,
                                                      m_currentSnapshot.epoch);
    m_stateMonitor.UpdateDx11Health(validation.status ==
                                    Dx11ValidationStatus::VALID);
    if (validation.status != Dx11ValidationStatus::VALID) {
      SubsystemContext::Get().GetCameraLockManager()->Reset();
      SubsystemContext::Get().GetDepthLockManager()->OnDeviceLost();
      rollbackGuard.committed = true;
      return;
    }
  } else if (m_currentSnapshot.backend == GraphicsBackend::DX12) {
    m_stateMonitor.UpdateDx11Health(true);
  } else if (m_currentSnapshot.backend == GraphicsBackend::Vulkan) {
    m_stateMonitor.UpdateDx11Health(true);
  }

  if (!m_engineDetected) {
    SubsystemContext::Get().GetEngineDetector()->Detect();
    m_engineDetected = true;
    
    // Phase 6: Initialize dynamic memory scanner
    if (SubsystemContext::Get().GetPageScanner()->Initialize()) {
        SubsystemContext::Get().GetPageScanner()->StartDynamicScan(90.0f); // Default 90 FOV
    }
  }

  if (m_globalFrameCounter == 1) {
    LOG_INFO("[OK] Graphics Pipeline Hooked: %ux%u (API: %s)",
             m_currentSnapshot.width, m_currentSnapshot.height,
             m_currentSnapshot.backend == GraphicsBackend::DX11 ? "DirectX 11" :
             m_currentSnapshot.backend == GraphicsBackend::DX12 ? "DirectX 12" : "Vulkan");
  } else if (m_globalFrameCounter % 600 == 0) {
    const auto* statusOrch = SubsystemContext::Get().GetVrOrchestrator();
    const float measuredFps = statusOrch ? statusOrch->GetMeasuredFps() : 0.0f;
    LOG_INFO("[STATUS] VR Session Active — Frame %llu (%ux%u @ %.1f FPS)",
             m_globalFrameCounter, m_currentSnapshot.width, m_currentSnapshot.height, measuredFps);
  }

  // Initialize OverlayManager on first frame using backend-populated nativeHwnd (CRIT-04: never cast VkSwapchainKHR to IDXGISwapChain*)
  if (m_oxrInitState && !m_oxrInitState->overlayInitialized) {
      HWND hwnd = reinterpret_cast<HWND>(m_currentSnapshot.nativeHwnd);
      OverlayManager::GetInstance().Initialize(hwnd);
      if (hwnd) {
          InputHook::GetInstance().SetTargetHwnd(hwnd);
      }
      m_oxrInitState->overlayInitialized = true;
  }

  // Keyboard shortcut toggle for In-Headset Dashboard (HOME, INSERT, bare F11)
  // Ctrl+F11 toggles DX12 H.264 MP4 VR Eye Video Recording without opening the Dashboard.
  static bool s_lastKeyboardToggle = false;
  static bool s_lastVideoCaptureHotkey = false;
  static ULONGLONG s_lastVideoCaptureTickMs = 0;
  const bool ctrlDown = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
  const bool shiftDown = ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
  const bool f11Down = ((GetAsyncKeyState(VK_F11) & 0x8000) != 0);
  const ULONGLONG nowTickMs = GetTickCount64();

  const bool videoCapturePressed = ctrlDown && f11Down;
  if (videoCapturePressed && !s_lastVideoCaptureHotkey) {
      s_lastVideoCaptureTickMs = nowTickMs;
      if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
          const bool nowRecording = cfgMgr->ToggleVideoCapture();
          LOG_INFO("[VIDEO-CAP] Hotkey Ctrl+F11 pressed — VR eye video recording %s.",
                   nowRecording ? "START requested" : "STOP requested");
      }
  }
  s_lastVideoCaptureHotkey = videoCapturePressed;

  const bool videoCapCooldownActive = (s_lastVideoCaptureTickMs != 0) && ((nowTickMs - s_lastVideoCaptureTickMs) < 400ULL);
  bool keyboardPressed = ((GetAsyncKeyState(VK_HOME) & 0x8000) != 0) ||
                         ((GetAsyncKeyState(VK_INSERT) & 0x8000) != 0) ||
                         (!ctrlDown && f11Down && !videoCapCooldownActive);
  if (keyboardPressed && !s_lastKeyboardToggle) {
      OverlayManager::GetInstance().ToggleOverlay();
      LOG_INFO("OverlayManager: In-headset menu toggled via keyboard shortcut (Visible: %s)",
               OverlayManager::GetInstance().IsOverlayVisible() ? "YES" : "NO");
  }
  s_lastKeyboardToggle = keyboardPressed;

  // Poll DualSense / DirectInput / XInput physical controllers globally so L3+R3 always works even when XInput is idle
  OverlayManager::GetInstance().PollHardwareToggleAndNavigation();

  // Keyboard shortcut for Virtual Cinema & Pose Rig Recentering (F12 or Ctrl+Alt+R)
  static bool s_lastRecenterToggle = false;
  bool recenterPressed = (!ctrlDown && ((GetAsyncKeyState(VK_F12) & 0x8000) != 0)) ||
                         (ctrlDown &&
                          ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) &&
                          ((GetAsyncKeyState('R') & 0x8000) != 0));
  if (recenterPressed && !s_lastRecenterToggle) {
      RequestCinemaRecenter();
      if (m_oxrInitState) m_oxrInitState->forceRecenterNextFrame = true;
      if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
          orch->GetPoseRig().RequestRecenter();
      }
      LOG_INFO("FrameCoordinator: VR Pose Rig, HUD, and Virtual Cinema recentered.");
  }
  s_lastRecenterToggle = recenterPressed;

  // Keyboard shortcut for VR Custom HUD Show/Hide toggle (bare F9 or Ctrl+H)
  // Guard bare F9 with !ctrlDown && !shiftDown so Ctrl+F10 blind-VR misses and Shift+F9 (Snap Turn) never toggle HUD.
  static bool s_lastHudToggle = false;
  bool hudTogglePressed = (!ctrlDown && !shiftDown && ((GetAsyncKeyState(VK_F9) & 0x8000) != 0)) ||
                          (ctrlDown && ((GetAsyncKeyState('H') & 0x8000) != 0));
  if (hudTogglePressed && !s_lastHudToggle) {
      if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
          orch->ToggleVrHud();
      }
  }
  s_lastHudToggle = hudTogglePressed;

  // Keyboard shortcut for Theater Mode Override cycle (F10: Auto -> Force Theater -> Force VR)
  // Ctrl+F10 triggers one-shot Phase 0.5 eye/color/depth PNG dump without cycling Theater Mode.
  // A 400 ms post-Ctrl+F10 cooldown prevents releasing Ctrl slightly before F10 from flipping into Theater Mode.
  static bool s_lastTheaterToggle = false;
  static bool s_lastDebugDumpHotkey = false;
  static ULONGLONG s_lastDebugDumpTickMs = 0;
  const bool f10Down = ((GetAsyncKeyState(VK_F10) & 0x8000) != 0);
  const bool debugDumpPressed = ctrlDown && f10Down;
  if (debugDumpPressed && !s_lastDebugDumpHotkey) {
      s_lastDebugDumpTickMs = nowTickMs;
      if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
          cfgMgr->RequestDebugDump();
          LOG_INFO("[DEBUG-DUMP] Hotkey Ctrl+F10 pressed — scheduling one-shot eye/color/depth PNG dump.");
      }
  }
  s_lastDebugDumpHotkey = debugDumpPressed;
  const bool dumpCooldownActive = (s_lastDebugDumpTickMs != 0) && ((nowTickMs - s_lastDebugDumpTickMs) < 400ULL);
  const bool theaterTogglePressed = !ctrlDown && f10Down && !dumpCooldownActive;
  if (theaterTogglePressed && !s_lastTheaterToggle) {
      if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
          orch->CycleTheaterOverride();
      }
  }
  s_lastTheaterToggle = theaterTogglePressed;

  if (auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
      cfgMgr->PollHotReload();
  }

  // Camera and depth discovery - wrapped in try-catch because these subsystems
  // may crash on DX12 backends (they were designed for DX11). A crash here must
  // NOT prevent OpenXR initialization.
  CameraSnapshot camSnapshot;
  DepthSnapshot depthSnapshot;
  try {
    std::vector<CameraCandidate> candidates;
    {
      ScopedCpuTimer camTimer(&m_cpuProfiler, CpuSegment::CameraDiscovery);
      candidates = SubsystemContext::Get().GetCandidateCollector()->GetAndClearCandidates();

      for (auto &c : candidates) {
        c.temporalScore = 0.5f;
        if (!CameraValidator::ValidateCandidate(c)) {
          c.valid = false;
        }
      }

      CameraCandidate bestCandidate = {};
      bool hasBest = false;

      VrSessionOrchestrator::AuthoritativeLayer2Camera authCam{};
      auto* vrOrchCam = SubsystemContext::Get().GetVrOrchestrator();
      const bool useAuthoritativeLayer2Cam =
          vrOrchCam && vrOrchCam->IsExternalPluginConnected() && vrOrchCam->GetAuthoritativeCamera(authCam);

      if (useAuthoritativeLayer2Cam) {
          bestCandidate.id = 0xC0CA3E02; // Authoritative Layer 2 adapter camera (bypasses L1 delta scanner)
          for (int r = 0; r < 4; ++r) {
              for (int col = 0; col < 4; ++col) {
                  bestCandidate.view.m[r][col] = authCam.viewMatrix[r * 4 + col];
              }
          }

          const float width = static_cast<float>(m_currentSnapshot.width > 0 ? m_currentSnapshot.width : 1920);
          const float height = static_cast<float>(m_currentSnapshot.height > 0 ? m_currentSnapshot.height : 1080);
          const float fallbackAspect = width / height;
          const float aspect = (authCam.aspectHint > 0.2f && authCam.aspectHint < 5.0f) ? authCam.aspectHint : fallbackAspect;
          const float fovRad = authCam.fovDeg * (3.1415926535f / 180.0f);
          const float halfTan = std::tan(fovRad * 0.5f);
          const float tanHalfY = authCam.fovIsVertical ? halfTan : (halfTan / aspect);
          const float tanHalfX = authCam.fovIsVertical ? (halfTan * aspect) : halfTan;
          const float nearZ = (authCam.nearPlane > 0.001f) ? authCam.nearPlane : 0.08f;

          Matrix4x4 authProj{};
          authProj.m[0][0] = 1.0f / tanHalfX;
          authProj.m[1][1] = 1.0f / tanHalfY;
          if (authCam.reversedZ) {
              authProj.m[2][2] = 0.0f;
              authProj.m[2][3] = authCam.leftHanded ? 1.0f : -1.0f;
              authProj.m[3][2] = nearZ;
              authProj.m[3][3] = 0.0f;
          } else {
              const float farZ = (authCam.farPlane > nearZ + 0.1f) ? authCam.farPlane : 1000.0f;
              authProj.m[2][2] = authCam.leftHanded ? (farZ / (farZ - nearZ)) : (-farZ / (farZ - nearZ));
              authProj.m[2][3] = authCam.leftHanded ? 1.0f : -1.0f;
              authProj.m[3][2] = -(nearZ * farZ) / (farZ - nearZ);
              authProj.m[3][3] = 0.0f;
          }

          bestCandidate.projection = authProj;
          bestCandidate.valid = true;
          bestCandidate.temporalScore = 1.0f;
          bestCandidate.confidence = 100.0f;
          bestCandidate.rowMajor = true;
          bestCandidate.reversedZ = authCam.reversedZ;
          bestCandidate.isLeftHanded = authCam.leftHanded;

          Matrix4x4 vp = {};
          for (int r = 0; r < 4; ++r) {
              for (int col = 0; col < 4; ++col) {
                  vp.m[r][col] = bestCandidate.view.m[r][0] * authProj.m[0][col] +
                                 bestCandidate.view.m[r][1] * authProj.m[1][col] +
                                 bestCandidate.view.m[r][2] * authProj.m[2][col] +
                                 bestCandidate.view.m[r][3] * authProj.m[3][col];
              }
          }
          bestCandidate.viewProjection = vp;
          hasBest = true;
      } else {
          // Phase 9: Feed headset tracking pose into the camera tracker
          m_deltaTracker.UpdateHeadsetPose(m_cachedHeadsetPose);

          // Phase 6: Poll dynamic candidates and track them
          m_deltaTracker.PollAndTrackCandidates();

          Matrix4x4 dynamicViewMatrix = {};
          Matrix4x4 dynamicProjMatrix = {};
          if (m_deltaTracker.GetLockedCamera(dynamicViewMatrix, dynamicProjMatrix)) {
              // Dynamic scanner found a locked camera matrix!
              bestCandidate.id = 0xC0CA3E01; // Non-zero unique ID so CameraLockManager accepts it
              bestCandidate.view = dynamicViewMatrix;

              // If projection matrix is missing, square (shadow/cube), or invalid, synthesize a mathematically
              // clean perspective projection matching the actual viewport aspect ratio (e.g. 1920x1080 -> 16:9)
              if (!PageScanner::IsValidProjectionMatrixFloat(&dynamicProjMatrix.m[0][0])) {
                  float width = static_cast<float>(m_currentSnapshot.width > 0 ? m_currentSnapshot.width : 1920);
                  float height = static_cast<float>(m_currentSnapshot.height > 0 ? m_currentSnapshot.height : 1080);
                  float aspect = width / height;
                  float fovHRad = 90.0f * (3.1415926535f / 180.0f);
                  float tanHalfFovH = std::tan(fovHRad * 0.5f);
                  float tanHalfFovV = tanHalfFovH / aspect;

                  dynamicProjMatrix = {};
                  dynamicProjMatrix.m[0][0] = 1.0f / tanHalfFovH;
                  dynamicProjMatrix.m[1][1] = 1.0f / tanHalfFovV;
                  // Left-handed, reverse-Z projection (standard for UE4/UE5 and modern DX11 games)
                  dynamicProjMatrix.m[2][2] = 0.0f; // Far plane at infinity in reverse-Z
                  dynamicProjMatrix.m[2][3] = 1.0f; // Left-handed w' = z
                  dynamicProjMatrix.m[3][2] = 0.1f; // Near plane = 0.1m
                  dynamicProjMatrix.m[3][3] = 0.0f;
              }

              // Normalize any column-major projection matrix into canonical internal row-major form
              if (std::abs(std::abs(dynamicProjMatrix.m[3][2]) - 1.0f) <= 0.05f &&
                  std::abs(dynamicProjMatrix.m[2][3]) < 0.05f &&
                  std::abs(dynamicProjMatrix.m[3][3]) <= 0.01f) {
                  Matrix4x4 transposed{};
                  for (int r = 0; r < 4; ++r) {
                      for (int c = 0; c < 4; ++c) {
                          transposed.m[r][c] = dynamicProjMatrix.m[c][r];
                      }
                  }
                  dynamicProjMatrix = transposed;
              }

              bestCandidate.projection = dynamicProjMatrix;
              bestCandidate.valid = true;
              bestCandidate.temporalScore = 1.0f;
              bestCandidate.confidence = 100.0f;

              // Detect projection properties (reverseZ, handedness)
              bool rowMajor = true;
              bool reverseZ = true; // Default to true (UE4/UE5 reverse-Z standard)
              const auto* configMgr = SubsystemContext::Get().GetConfig();
              if (configMgr) {
                  const auto& cfg = configMgr->GetConfig();
                  reverseZ = cfg.reverseZ;
                  rowMajor = cfg.rowMajorMatrices;
              } else if (CameraClassifier::ClassifyMatrix(dynamicProjMatrix, rowMajor, reverseZ)) {
                  // Successfully classified from matrix
              }

              bestCandidate.rowMajor = true; // Normalized to canonical internal row-major above
              bestCandidate.reversedZ = reverseZ;
              bestCandidate.isLeftHanded = (dynamicProjMatrix.m[2][3] > 0.0f);

              Matrix4x4 vp = {};
              for (int r = 0; r < 4; ++r) {
                  for (int c = 0; c < 4; ++c) {
                      vp.m[r][c] = dynamicViewMatrix.m[r][0] * dynamicProjMatrix.m[0][c] +
                                   dynamicViewMatrix.m[r][1] * dynamicProjMatrix.m[1][c] +
                                   dynamicViewMatrix.m[r][2] * dynamicProjMatrix.m[2][c] +
                                   dynamicViewMatrix.m[r][3] * dynamicProjMatrix.m[3][c];
                  }
              }
              bestCandidate.viewProjection = vp;
              hasBest = true;
          } else {
              // Fall back to static hardcoded hooks/heuristics
              static uint64_t frameCounter = 0;
              frameCounter++;
              hasBest = CameraRankingEngine::RankCandidates(candidates, frameCounter, bestCandidate);
          }
      }

      // Hand the lock manager this frame's colour resource before Update(), the same way
      // DepthLockManager::OnFrameEnd() is handed its resource context below. A
      // CameraCandidate carries only matrices, so without this the snapshot's
      // resourceIdentity stays null and CameraSnapshot::IsValid() can never be true.
      SubsystemContext::Get().GetCameraLockManager()->SetResourceContext(m_currentSnapshot.BackBufferIdentity());

      if (hasBest) {
        SubsystemContext::Get().GetCameraLockManager()->Update(bestCandidate, m_globalFrameCounter);
      } else {
        CameraCandidate empty = {};
        SubsystemContext::Get().GetCameraLockManager()->Update(empty, m_globalFrameCounter);
      }

      camSnapshot = SubsystemContext::Get().GetCameraLockManager()->GetSnapshot();
      m_stateMonitor.UpdateCameraHealth(camSnapshot.IsValid());

      if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
        const auto* cfgMgr = SubsystemContext::Get().GetConfig();
        const bool rowMajorMem = cfgMgr ? cfgMgr->GetConfig().rowMajorMatrices : true;
        orch->UpdateLockedCameraMemory(
            useAuthoritativeLayer2Cam ? nullptr : m_deltaTracker.GetLockedViewAddress(),
            useAuthoritativeLayer2Cam ? nullptr : m_deltaTracker.GetLockedProjAddress(),
            m_deltaTracker.IsLockedDoublePrecision(),
            camSnapshot.isLeftHanded,
            rowMajorMem,
            m_deltaTracker.GetSiblingViewAddresses(),
            m_deltaTracker.IsLockedCompact3x4());
      }

      // Notify PageScanner ONLY when CameraDeltaTracker actually has a verified data-space camera lock
      // or Layer 2 adapter provides an authoritative camera (so PageScanner sleeps and wakes cleanly).
      {
        bool isDataSpaceLockedNow = useAuthoritativeLayer2Cam || m_deltaTracker.IsLocked();
        if (isDataSpaceLockedNow && !m_prevCameraLocked) {
          SubsystemContext::Get().GetPageScanner()->NotifyCameraLocked();
        } else if (!isDataSpaceLockedNow && m_prevCameraLocked) {
          SubsystemContext::Get().GetPageScanner()->NotifyCameraLost();
        }
        m_prevCameraLocked = isDataSpaceLockedNow;
      }
    }

    // ==============================================
    // DEPTH DISCOVERY SUBSYSTEM
    // ==============================================
    {
      ScopedCpuTimer depthTimer(&m_cpuProfiler, CpuSegment::DepthDiscovery);

      SubsystemContext::Get().GetDepthCandidateCollector()->OnFrameEnd(m_globalFrameCounter);
      SubsystemContext::Get().GetDepthLockManager()->OnFrameEnd(
          m_globalFrameCounter,
          static_cast<uint32_t>(m_currentSnapshot.epoch.deviceGeneration),
          static_cast<uint32_t>(m_currentSnapshot.epoch.swapchainGeneration),
          m_currentSnapshot.width, m_currentSnapshot.height);

      depthSnapshot = SubsystemContext::Get().GetDepthLockManager()->GetSnapshot();
      m_stateMonitor.UpdateDepthHealth(depthSnapshot.IsValid());
    }
  } catch (const std::system_error& e) {
    LOG_WARN("FrameCoordinator: Camera/Depth discovery system exception: %s (code: %d) (continuing to OpenXR)", e.what(), e.code().value());
  } catch (const std::exception& e) {
    LOG_WARN("FrameCoordinator: Camera/Depth discovery exception: %s (continuing to OpenXR)", e.what());
  } catch (...) {
    LOG_WARN("FrameCoordinator: Camera/Depth discovery unknown exception. Check VEH observer logs for SEH code. (continuing to OpenXR)");
  }

  // ==============================================
  // STEREO RENDERING PIPELINE
  // ==============================================
  LOG_DEBUG("FrameCoordinator: Entering stereo pipeline (frame %llu).", m_globalFrameCounter);

  if (!m_graphicsBackend) {
    if (m_currentSnapshot.backend == GraphicsBackend::DX11) {
      m_graphicsBackend = std::make_unique<DX11GraphicsBackend>();
      LOG_INFO("FrameCoordinator: Created DX11 graphics backend.");
    } else if (m_currentSnapshot.backend == GraphicsBackend::DX12) {
      m_graphicsBackend = std::make_unique<DX12GraphicsBackend>();
      LOG_INFO("FrameCoordinator: Created DX12 graphics backend.");
    } else if (m_currentSnapshot.backend == GraphicsBackend::Vulkan) {
      m_graphicsBackend = std::make_unique<vulkan::VulkanGraphicsBackend>();
      LOG_INFO("FrameCoordinator: Created Vulkan graphics backend.");
    } else {
      LOG_ERROR("FrameCoordinator: Unsupported graphics backend.");
      rollbackGuard.committed = true;
      return;
    }
  }

  if (m_graphicsBackend && !m_graphicsBackend->Healthy() && m_currentSnapshot.nativeDevice) {
    if (m_graphicsBackend->Initialize(m_currentSnapshot.nativeDevice,
                                      m_currentSnapshot.nativeContext)) {
      LOG_INFO("FrameCoordinator: Graphics backend initialized successfully (device=%p, context=%p).",
               m_currentSnapshot.nativeDevice, m_currentSnapshot.nativeContext);
      if (m_currentSnapshot.backend == GraphicsBackend::DX11) {
        m_gpuProfiler.Initialize(
            static_cast<ID3D11Device *>(m_currentSnapshot.nativeDevice));
      }
    }
  }

  if (!m_aiScheduler) {
    std::unique_ptr<ai::IAIBackend> aiBackend;
    if (m_currentSnapshot.backend == GraphicsBackend::DX11) {
      aiBackend = std::make_unique<ai::DX11AIBackend>();
    } else if (m_currentSnapshot.backend == GraphicsBackend::DX12) {
      aiBackend = std::make_unique<ai::DX12AIBackend>();
    } else if (m_currentSnapshot.backend == GraphicsBackend::Vulkan) {
      aiBackend = std::make_unique<ai::VulkanAIBackend>();
    }
    
    if (aiBackend) {
        m_aiScheduler = std::make_unique<ai::AIScheduler>(std::move(aiBackend));
        LOG_INFO("FrameCoordinator: AI Scheduler initialized.");
    } else {
        LOG_WARN("FrameCoordinator: Could not initialize AI Scheduler (Unsupported backend)");
    }
  }

  if (!m_oxrHealthMonitor) {
    m_oxrHealthMonitor = std::make_unique<openxr::OpenXRHealthMonitor>();
    LOG_INFO("FrameCoordinator: OpenXR health monitor created.");
  }

  // Consume any newly initialized OpenXR runtime safely on the render thread
  if (m_oxrInitState) {
    std::lock_guard<std::mutex> lock(m_oxrInitState->runtimeMutex);
    if (m_oxrInitState->pendingRuntime) {
      m_oxrRuntime = std::move(m_oxrInitState->pendingRuntime);
    }
  }

  if (m_oxrInitState && (!m_oxrRuntime || m_oxrRuntime->GetState() == openxr::RuntimeState::FAILED)) {
    if (!m_oxrInitState->initInProgress.load(std::memory_order_acquire) &&
        !m_oxrInitState->shuttingDown.load(std::memory_order_acquire)) {
      auto now = std::chrono::steady_clock::now();
      if (m_oxrInitState->lastInitAttempt.time_since_epoch().count() == 0 ||
          std::chrono::duration_cast<std::chrono::seconds>(now - m_oxrInitState->lastInitAttempt).count() >= 2) {
        if (m_oxrInitState->initThread.joinable()) {
          m_oxrInitState->initThread.join();
        }
        m_oxrInitState->lastInitAttempt = now;
        m_oxrInitState->initInProgress.store(true, std::memory_order_release);
        GraphicsBackend backend = m_currentSnapshot.backend;
        auto* initState = m_oxrInitState.get();
        auto* healthMonitor = m_oxrHealthMonitor.get();
        initState->initThread = std::thread([initState, healthMonitor, backend]() {
          LOG_INFO("FrameCoordinator: Async OpenXR initialization background thread started...");
          auto runtime = std::make_unique<openxr::OpenXRRuntimeManager>(healthMonitor);
          if (!initState->shuttingDown.load(std::memory_order_acquire) && runtime->Initialize("Stereix Engine", backend)) {
            LOG_INFO("FrameCoordinator: Async OpenXR initialization SUCCEEDED (state=%d)!", (int)runtime->GetState());
            std::lock_guard<std::mutex> lock(initState->runtimeMutex);
            if (!initState->shuttingDown.load(std::memory_order_acquire)) {
              initState->pendingRuntime = std::move(runtime);
            }
          } else {
            LOG_ERROR("FrameCoordinator: Async OpenXR initialization FAILED. Will retry in background in 2s.");
          }
          initState->initInProgress.store(false, std::memory_order_release);
        });
      }
    }
  }

  if (m_oxrRuntime) {
    m_oxrRuntime->PollEvents();

    if (m_oxrRuntime->GetState() == openxr::RuntimeState::SYSTEM_SELECTED) {
      LOG_INFO("FrameCoordinator: OpenXR state is SYSTEM_SELECTED, creating session (backend=%d)...", (int)m_currentSnapshot.backend);
      if (!m_graphicsBackend->CreateOpenXRSession(m_oxrRuntime.get(), m_currentSnapshot)) {
          LOG_ERROR("FrameCoordinator: OpenXR session creation FAILED!");
      } else {
          LOG_INFO("FrameCoordinator: OpenXR session created successfully. Initializing Input Manager...");
          m_inputManager.Initialize(m_oxrRuntime->GetInstance(), m_oxrRuntime->GetSession());
          if (const auto* cfgMgr = SubsystemContext::Get().GetConfig()) {
              const auto& c = cfgMgr->GetConfig();
              if (c.targetRefreshHz > 0 && m_oxrInitState && !m_oxrInitState->refreshRateRequested) {
                  m_oxrRuntime->RequestDisplayRefreshRate(static_cast<float>(c.targetRefreshHz));
                  m_oxrInitState->refreshRateRequested = true;
              }
          }
          if (auto* orch = SubsystemContext::Get().GetVrOrchestrator()) {
              orch->UpdateRuntimeInfo(
                  m_oxrRuntime->GetRuntimeName(),
                  m_oxrRuntime->GetSystemName(),
                  m_oxrRuntime->GetRecommendedEyeWidth(),
                  m_oxrRuntime->GetRecommendedEyeHeight(),
                  m_oxrRuntime->GetActiveRefreshRateHz());
          }
      }
    }
  }

  // Only attempt stereo rendering if both camera and depth are valid, and
  // OpenXR is ready (strictly checking m_oxrRuntime != nullptr)
  bool xrReady =
      m_oxrRuntime &&
      m_oxrRuntime->GetState() >= openxr::RuntimeState::SESSION_READY &&
      m_oxrRuntime->GetState() != openxr::RuntimeState::STOPPING &&
      m_oxrRuntime->GetState() != openxr::RuntimeState::STOPPED &&
      m_oxrRuntime->GetState() != openxr::RuntimeState::FAILED;

  m_lastCompatibility = CompatibilityScorer::Evaluate(
      camSnapshot, depthSnapshot, m_currentSnapshot.backend,
      SubsystemContext::Get().GetEngineDetector()->GetDetection());

  if (!m_lastCompatibility.shouldAttemptStereo) {
    CompatibilityScorer::PostDiagnostic(m_lastCompatibility);
  }

  if (xrReady) {
    // Phase 9: Update virtual gamepad input + VR laser Trigger click / Snap Turn
    auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator();
    const bool menuPtrActive = vrOrch &&
                               vrOrch->GetPoseRig().IsMenuPointerActive() &&
                               vrOrch->GetPoseRig().IsMenuPointerInBounds();
    m_inputManager.Update(m_oxrRuntime->GetSession(), menuPtrActive);
    if (vrOrch) {
        if (m_inputManager.ConsumeVrHudToggleRequest()) {
            vrOrch->ToggleVrHud();
        }
        const std::string& profile = m_inputManager.RefreshActiveInteractionProfile(
            m_oxrRuntime->GetInstance(), m_oxrRuntime->GetSession());
        vrOrch->UpdateInteractionProfile(profile);
    }

    if (m_graphicsBackend && (m_graphicsBackend->Healthy() || m_graphicsBackend->GetState() == StereoRendererState::DEGRADED)) {

      // ==============================================
      // OPENXR FRAME SUBMISSION & RENDER
      // ==============================================
      const auto* cfgMgrPre = SubsystemContext::Get().GetConfig();
      const VRConfig activeCfg = cfgMgrPre ? cfgMgrPre->GetConfig() : VRConfig{};

      // Compute target OpenXR swapchain dimensions and format using live GPU VRAM budget tier
      // without recreating swapchains mid-session when transient OS VRAM budget wobbles occur.
      const BackendTelemetry btPre = m_graphicsBackend->GetBackendTelemetry();
      const bool gameIsHdr = (m_currentSnapshot.format == 10 || m_currentSnapshot.format == 24);
      const bool hasRecEyeDims = activeCfg.useRecommendedResolution &&
                                 m_oxrRuntime->GetRecommendedEyeWidth() >= 640u &&
                                 m_oxrRuntime->GetRecommendedEyeHeight() >= 640u;
      const uint32_t baseEyeW = hasRecEyeDims ? m_oxrRuntime->GetRecommendedEyeWidth() : m_currentSnapshot.width;
      const uint32_t baseEyeH = hasRecEyeDims ? m_oxrRuntime->GetRecommendedEyeHeight() : m_currentSnapshot.height;

      static uint64_t s_latchedSwapchainBudgetBytes = 0ULL;
      if (!m_oxrSwapchain && btPre.dedicatedVramBudgetBytes > 0ULL) {
          s_latchedSwapchainBudgetBytes = btPre.dedicatedVramBudgetBytes;
      }
      const uint64_t planBudgetBytes = (m_oxrSwapchain && s_latchedSwapchainBudgetBytes > 0ULL)
          ? s_latchedSwapchainBudgetBytes
          : btPre.dedicatedVramBudgetBytes;
      const auto swapPlan = openxr::OpenXRSwapchainManager::ComputeAdaptiveEyeSwapchainPlan(
          baseEyeW, baseEyeH, activeCfg.resolutionScale,
          planBudgetBytes,
          (m_currentSnapshot.backend == GraphicsBackend::DX12),
          gameIsHdr);
      const uint32_t targetSwapW = swapPlan.width;
      const uint32_t targetSwapH = swapPlan.height;

      if (m_oxrSwapchain && targetSwapW > 0 && targetSwapH > 0 &&
          (m_oxrSwapchain->GetWidth() != targetSwapW || m_oxrSwapchain->GetHeight() != targetSwapH)) {
          LOG_INFO("FrameCoordinator: Target eye resolution changed from %ux%u to %ux%u. Recreating OpenXR swapchain.",
                   m_oxrSwapchain->GetWidth(), m_oxrSwapchain->GetHeight(), targetSwapW, targetSwapH);
          m_oxrSwapchain.reset();
      }

      if (!m_oxrSwapchain && targetSwapW > 0 && targetSwapH > 0) {
        const bool preferFp16Eyes = swapPlan.preferFp16;
        int64_t targetFormat = openxr::OpenXRSwapchainManager::SelectOptimalFormat(
            m_oxrRuntime->GetSession(), m_currentSnapshot.backend, m_currentSnapshot.format, preferFp16Eyes);
        LOG_INFO("[OK] Stereo Pipeline: Dual-Eye Swapchain Created (%ux%u, Recommended=%ux%u, Format: %lld)",
                 targetSwapW, targetSwapH,
                 m_oxrRuntime->GetRecommendedEyeWidth(), m_oxrRuntime->GetRecommendedEyeHeight(),
                 targetFormat);
        LOG_INFO("[PIPELINE-INIT] oxrEyeSwapchain=%ux%u fmt=%lld recommended=%ux%u gameFmt=%lld preferFp16=%d gpuTier=%s vramBudgetMB=%llu scale=%.3f",
                 targetSwapW, targetSwapH, targetFormat,
                 m_oxrRuntime->GetRecommendedEyeWidth(), m_oxrRuntime->GetRecommendedEyeHeight(),
                 m_currentSnapshot.format, preferFp16Eyes ? 1 : 0,
                 openxr::OpenXRSwapchainManager::GpuVramTierName(swapPlan.tier),
                 static_cast<unsigned long long>(planBudgetBytes / (1024ULL * 1024ULL)),
                 swapPlan.appliedScale);
        m_oxrSwapchain = std::make_unique<openxr::OpenXRSwapchainManager>(
            m_oxrHealthMonitor.get());
        if (!m_oxrSwapchain->Initialize(
            m_oxrRuntime->GetSession(), targetFormat, targetSwapW,
            targetSwapH, m_currentSnapshot.backend)) {
            LOG_ERROR("FrameCoordinator: OpenXR swapchain creation FAILED with format %lld!", targetFormat);
            m_oxrSwapchain.reset();
        } else {
            // Initialize dedicated floating VR HUD quad swapchain in 8-bit RGBA sRGB (full 8-bit alpha,
            // never 10-bit R10G10B10A2's 2-bit alpha!) matching game swapchain dimensions.
            const uint32_t hudSwapW = (m_currentSnapshot.width >= 640u && m_currentSnapshot.width <= 4096u)
                ? m_currentSnapshot.width : 1280u;
            const uint32_t hudSwapH = (m_currentSnapshot.height >= 360u && m_currentSnapshot.height <= 4096u)
                ? m_currentSnapshot.height : 720u;
            const int64_t hudFormat = openxr::OpenXRSwapchainManager::SelectOptimalFormat(
                m_oxrRuntime->GetSession(), m_currentSnapshot.backend, 29 /* DXGI_FORMAT_R8G8B8A8_UNORM_SRGB */);
            if (m_oxrSwapchain->CreateHudSwapchain(
                m_oxrRuntime->GetSession(), hudFormat, hudSwapW, hudSwapH, m_currentSnapshot.backend)) {
                LOG_INFO("[OK] HUD Pipeline: Dedicated 8-bit RGBA OpenXR HUD Swapchain Created (%ux%u, Format: %lld)",
                         hudSwapW, hudSwapH, hudFormat);
            } else {
                LOG_WARN("FrameCoordinator: Failed to create 8-bit RGBA HUD swapchain (Format: %lld), retrying with eye format %lld.",
                         hudFormat, targetFormat);
                m_oxrSwapchain->CreateHudSwapchain(
                    m_oxrRuntime->GetSession(), targetFormat, hudSwapW, hudSwapH, m_currentSnapshot.backend);
            }
        }
      }
      if (!m_oxrSwapchain) {
        m_stateMonitor.UpdateStereoHealth(false);
        m_stateMonitor.UpdateOpenXrHealth(false);
        rollbackGuard.committed = true;
        return;
      }

      auto toPose6 = [](const XrPosef& xp, bool valid) -> StereixPose6DOF {
          StereixPose6DOF p{};
          p.qx = xp.orientation.x; p.qy = xp.orientation.y; p.qz = xp.orientation.z; p.qw = xp.orientation.w;
          p.px = xp.position.x; p.py = xp.position.y; p.pz = xp.position.z;
          p.validFlags = valid ? 3u : 0u;
          return p;
      };
      auto toFovTan = [](const XrFovf& f) -> StereixFovTangents {
          StereixFovTangents t{};
          t.tanLeft  = std::tan(f.angleLeft);
          t.tanRight = std::tan(f.angleRight);
          t.tanDown  = std::tan(f.angleDown);
          t.tanUp    = std::tan(f.angleUp);
          return t;
      };

      if (!m_oxrSubmitter) {
        m_oxrSubmitter = std::make_unique<openxr::OpenXRFrameSubmitter>(
            m_oxrHealthMonitor.get());
        m_oxrSubmitter->SetPostLocateCallback(
            [this, toPose6, toFovTan](XrTime displayTime,
                                       const XrPosef& lPose, const XrFovf& lFov,
                                       const XrPosef& rPose, const XrFovf& rFov) {
                auto* cbOrch = SubsystemContext::Get().GetVrOrchestrator();
                if (!cbOrch || !m_oxrRuntime) return;
                const auto* cbCfgMgr = SubsystemContext::Get().GetConfig();
                const bool cbSeated = cbCfgMgr ? cbCfgMgr->GetConfig().seatedMode : false;

                XrPosef lGrip{}, rGrip{}, lAim{}, rAim{};
                bool lGripOk = false, rGripOk = false, lAimOk = false, rAimOk = false;
                m_inputManager.LocateHandPoses(
                    m_oxrRuntime->GetSession(),
                    m_oxrRuntime->GetReferenceSpace(cbSeated),
                    displayTime,
                    lGrip, lGripOk, rGrip, rGripOk, lAim, lAimOk, rAim, rAimOk);

                VrHandPoseState leftHand{};
                leftHand.gripPose = toPose6(lGrip, lGripOk);
                leftHand.aimPose  = toPose6(lAim, lAimOk);
                leftHand.isTracked = lGripOk || lAimOk;
                m_inputManager.GetHandAnalogState(0, leftHand.trigger, leftHand.grip, leftHand.thumb);

                VrHandPoseState rightHand{};
                rightHand.gripPose = toPose6(rGrip, rGripOk);
                rightHand.aimPose  = toPose6(rAim, rAimOk);
                rightHand.isTracked = rGripOk || rAimOk;
                m_inputManager.GetHandAnalogState(1, rightHand.trigger, rightHand.grip, rightHand.thumb);

                cbOrch->GetPoseRig().PublishFrame(
                    static_cast<int64_t>(displayTime),
                    toPose6(lPose, true),
                    toFovTan(lFov),
                    toPose6(rPose, true),
                    toFovTan(rFov),
                    leftHand,
                    rightHand,
                    cbSeated);
                if (m_oxrInitState) {
                    m_oxrInitState->posePublishedThisFrame = true;
                }
            });
      }

      StereoParams params;
      params.convergence = 0.5f;
      if (activeCfg.ipd > 0.0f) params.ipd = activeCfg.ipd;
      if (activeCfg.convergence > 0.0f) params.convergence = activeCfg.convergence;

      if (m_aiScheduler) {
          ai::AIJob aiJob;
          aiJob.frameId = m_globalFrameCounter;
          aiJob.colorTarget = camSnapshot.resourceIdentity.nativeHandle;
          aiJob.depthTarget = depthSnapshot.identity.nativeHandle;
          aiJob.width = m_currentSnapshot.width;
          aiJob.height = m_currentSnapshot.height;
          m_aiScheduler->PushJob(aiJob);
      }

      if (m_oxrInitState) {
          m_oxrInitState->posePublishedThisFrame = false;
      }

      m_graphicsBackend->SubmitStereoFrame(
          m_oxrRuntime.get(),
          m_oxrSwapchain.get(),
          m_oxrSubmitter.get(),
          m_currentSnapshot,
          camSnapshot,
          depthSnapshot,
          params,
          m_stateMonitor,
          m_cpuProfiler,
          m_gpuProfiler,
          m_lastCompatibility.shouldAttemptStereo,
          m_aiScheduler ? m_aiScheduler->GetLatestUIMask() : nullptr
      );

      if (m_oxrInitState && m_oxrInitState->posePublishedThisFrame) {
          m_cachedHeadsetPose = m_currentSnapshot.leftPose;
          m_cachedHeadsetPose.position.x = 0.5f * (m_currentSnapshot.leftPose.position.x + m_currentSnapshot.rightPose.position.x);
          m_cachedHeadsetPose.position.y = 0.5f * (m_currentSnapshot.leftPose.position.y + m_currentSnapshot.rightPose.position.y);
          m_cachedHeadsetPose.position.z = 0.5f * (m_currentSnapshot.leftPose.position.z + m_currentSnapshot.rightPose.position.z);
      }

      // Milestone 1: Publish coherent HMD + eye + hand poses and run SceneModeClassifier + HudLayerController
      bool theaterActiveNow = activeCfg.forceCinemaMode;
      if (vrOrch && m_oxrSubmitter) {
          auto nowTp = std::chrono::steady_clock::now();
          float dtSec = 1.0f / 72.0f;
          if (m_oxrInitState && m_oxrInitState->lastFrameTime.time_since_epoch().count() != 0) {
              dtSec = std::chrono::duration<float>(nowTp - m_oxrInitState->lastFrameTime).count();
              if (dtSec < 0.001f || dtSec > 0.25f) dtSec = 1.0f / 72.0f;
          }
          if (m_oxrInitState) m_oxrInitState->lastFrameTime = nowTp;

          if (!m_oxrInitState || !m_oxrInitState->posePublishedThisFrame) {
              const XrTime displayTime = m_oxrSubmitter->GetPredictedDisplayTime();
              XrPosef lGrip{}, rGrip{}, lAim{}, rAim{};
              bool lGripOk = false, rGripOk = false, lAimOk = false, rAimOk = false;
              m_inputManager.LocateHandPoses(
                  m_oxrRuntime->GetSession(),
                  m_oxrRuntime->GetReferenceSpace(activeCfg.seatedMode),
                  displayTime,
                  lGrip, lGripOk, rGrip, rGripOk, lAim, lAimOk, rAim, rAimOk);

              VrHandPoseState leftHand{};
              leftHand.gripPose = toPose6(lGrip, lGripOk);
              leftHand.aimPose  = toPose6(lAim, lAimOk);
              leftHand.isTracked = lGripOk || lAimOk;
              m_inputManager.GetHandAnalogState(0, leftHand.trigger, leftHand.grip, leftHand.thumb);

              VrHandPoseState rightHand{};
              rightHand.gripPose = toPose6(rGrip, rGripOk);
              rightHand.aimPose  = toPose6(rAim, rAimOk);
              rightHand.isTracked = rGripOk || rAimOk;
              m_inputManager.GetHandAnalogState(1, rightHand.trigger, rightHand.grip, rightHand.thumb);

              XrPosef lastL{}, lastR{};
              XrFovf lastLFov{}, lastRFov{};
              if (m_oxrSubmitter->GetLastKnownEyePoses(lastL, lastLFov, lastR, lastRFov)) {
                  vrOrch->GetPoseRig().PublishFrame(
                      static_cast<int64_t>(displayTime),
                      toPose6(lastL, true),
                      toFovTan(lastLFov),
                      toPose6(lastR, true),
                      toFovTan(lastRFov),
                      leftHand,
                      rightHand,
                      activeCfg.seatedMode);
              } else {
                  const VrFramePosePacket existing = vrOrch->GetPoseRig().ReadLatest();
                  if (existing.trackingValid) {
                      vrOrch->GetPoseRig().PublishFrame(
                          existing.predictedDisplayTimeNs,
                          existing.rawEyePose[0],
                          existing.eyeFovTan[0],
                          existing.rawEyePose[1],
                          existing.eyeFovTan[1],
                          leftHand,
                          rightHand,
                          activeCfg.seatedMode);
                  } else {
                      vrOrch->GetPoseRig().PublishFrame(
                          static_cast<int64_t>(displayTime),
                          toPose6(m_currentSnapshot.leftPose, false),
                          toFovTan(m_currentSnapshot.leftFov),
                          toPose6(m_currentSnapshot.rightPose, false),
                          toFovTan(m_currentSnapshot.rightFov),
                          leftHand,
                          rightHand,
                          activeCfg.seatedMode);
                  }
              }
          }

          const BackendTelemetry bTel = m_graphicsBackend->GetBackendTelemetry();
          vrOrch->UpdatePerformanceTelemetry(
              dtSec * 1000.0f,
              bTel.gpuStereoPassMs,
              bTel.dedicatedVramUsageBytes,
              bTel.dedicatedVramBudgetBytes,
              bTel.sharedVramUsageBytes);
          vrOrch->SetDlssFrameGenWarning(bTel.dlssFrameGenDetected);
          vrOrch->RecordFrameDiagnostics(
              dtSec * 1000.0f,
              static_cast<float>(m_cpuProfiler.GetLastLatency(CpuSegment::EntireFrame)),
              bTel.gpuStereoPassMs,
              static_cast<float>(m_oxrSubmitter->GetLastXrWaitMs()),
              m_oxrSubmitter->GetFramesDropped(),
              bTel.poseAgeFrames,
              bTel.poseLedgerPaired,
              camSnapshot.IsValid(),
              bTel.stereoExecuted,
              bTel.osrExecuted,
              bTel.dedicatedVramUsageBytes,
              bTel.dedicatedVramBudgetBytes);

          CURSORINFO ci{};
          ci.cbSize = sizeof(CURSORINFO);
          const bool cursorVisible = (GetCursorInfo(&ci) != FALSE) && ((ci.flags & CURSOR_SHOWING) != 0);

          const float p00 = camSnapshot.projection.m[0][0];
          const float p11 = camSnapshot.projection.m[1][1];
          const bool validProj = camSnapshot.IsValid() &&
              std::isfinite(p00) && std::isfinite(p11) &&
              std::abs(p00) > 0.05f && std::abs(p11) > 0.05f;
          auto* pageScanner = SubsystemContext::Get().GetPageScanner();

          SceneClassifierInputs sIn{};
          sIn.dtSeconds = dtSec;
          sIn.depthClearCount = bTel.frameDepthClearCount;
          sIn.draw3DCount = bTel.frameDrawIndexedCount;
          sIn.hasValidCameraLock = camSnapshot.IsValid();
          sIn.cursorVisibleInGame = cursorVisible;
          sIn.autoTheaterEnabled = activeCfg.autoTheaterMode;
          if (activeCfg.forceCinemaMode) {
              sIn.manualOverride = TheaterOverrideMode::FORCE_THEATER;
          }
          sIn.profileAllowSyntheticFppViewmodel = activeCfg.allowSyntheticFppViewmodel;
          sIn.thirdPersonObstructionCleared = activeCfg.thirdPersonObstructionCleared;
          sIn.readOnlyCameraDiscovery = activeCfg.readOnlyCameraDiscovery;
          sIn.hasValidProjectionMatrix = validProj;
          sIn.stereoSessionActive = xrReady && m_lastCompatibility.shouldAttemptStereo && bTel.depthVerifiedForStereo;
          sIn.pageScanActive = pageScanner ? pageScanner->IsScanActive() : false;
          sIn.trackerCandidateCount = static_cast<uint32_t>(m_deltaTracker.GetCandidateCount());
          sIn.trackerValidating = m_deltaTracker.IsValidating();

          HudLayerSettings hSet{};
          hSet.showVrHud = activeCfg.showVrHud;
          hSet.hideOriginalHud = activeCfg.hideOriginalHud;
          hSet.distanceMeters = activeCfg.hudDistance;
          hSet.scale = activeCfg.hudScale;
          hSet.opacity = activeCfg.hudOpacity;
          hSet.curvature = activeCfg.hudCurvature;
          hSet.yawDeadzoneDeg = activeCfg.hudYawDeadzoneDeg * 0.5f;

          const float vpAspect = (m_currentSnapshot.height > 0)
              ? (static_cast<float>(m_currentSnapshot.width) / static_cast<float>(m_currentSnapshot.height))
              : (16.0f / 9.0f);
          bool forceRec = false;
          if (m_oxrInitState && m_oxrInitState->forceRecenterNextFrame) {
              forceRec = true;
              m_oxrInitState->forceRecenterNextFrame = false;
          }

          SceneClassifierOutput sOut{};
          CinemaAnchorPose cinemaAnchor{};
          HudLayerOutput hOut{};
          StereixStereoTier activeTier = STEREIX_STEREO_TIER_5_MONO_THEATER;
      if (vrOrch) {
          const FirstPersonPreset fppBefore = vrOrch->GetFirstPersonPreset();
          vrOrch->UpdateFrame(
              m_globalFrameCounter, sIn, hSet,
              activeCfg.stereoModePreference,
              depthSnapshot.IsValid() && bTel.depthVerifiedForStereo,
              bTel.osrReady && bTel.osrExecuted,
              vpAspect,
              activeCfg.theaterDistance,
              forceRec,
              sOut, cinemaAnchor, hOut, activeTier);
          if (!vrOrch->IsExternalPluginConnected() &&
              vrOrch->GetFirstPersonPreset() != fppBefore &&
              !m_deltaTracker.GetLockedViewAddress()) {
              SubsystemContext::Get().GetPageScanner()->RequestRescan();
          }
          if (!vrOrch->IsExternalPluginConnected() &&
              vrOrch->GetFirstPersonPreset() != FirstPersonPreset::OffThirdPerson &&
              vrOrch->GetFppNonPersistingStreak() >= 90u &&
              m_deltaTracker.GetLockedViewAddress() != nullptr) {
              LOG_WARN("[L2-CAM-FPP] Evicting non-persisting camera matrix %p (overwritten before render) — searching for persistent transform.",
                       m_deltaTracker.GetLockedViewAddress());
              m_deltaTracker.RejectLockedAddress(2400ULL);
              m_prevCameraLocked = false;
              SubsystemContext::Get().GetPageScanner()->NotifyCameraLost();
          }
      }

          theaterActiveNow = (sOut.mode == SceneDisplayMode::THEATER_2D);
          if (vrOrch && m_oxrSubmitter) {
              static SceneDisplayMode s_prevSceneMode = SceneDisplayMode::THEATER_2D;
              static float s_theaterDurationSec = 0.0f;
              static bool s_hasEnteredGameplay = false;
              if (sOut.mode == SceneDisplayMode::THEATER_2D) {
                  s_theaterDurationSec += dtSec;
              } else if (sOut.mode == SceneDisplayMode::GAMEPLAY_STEREO &&
                         (!s_hasEnteredGameplay ||
                          (s_prevSceneMode == SceneDisplayMode::THEATER_2D && s_theaterDurationSec >= 1.5f))) {
                  vrOrch->GetPoseRig().RequestRecenter();
                  s_hasEnteredGameplay = true;
                  s_theaterDurationSec = 0.0f;
                  LOG_INFO("[POSE] Auto-recentered VR yaw origin on entering 3D gameplay.");
              } else {
                  s_theaterDurationSec = 0.0f;
              }
              s_prevSceneMode = sOut.mode;
          }
          if (theaterActiveNow && cinemaAnchor.valid) {
              XrPosef cPose{
                  {cinemaAnchor.pose.qx, cinemaAnchor.pose.qy, cinemaAnchor.pose.qz, cinemaAnchor.pose.qw},
                  {cinemaAnchor.pose.px, cinemaAnchor.pose.py, cinemaAnchor.pose.pz}};
              const float cDist = (activeCfg.theaterDistance >= 1.0f) ? activeCfg.theaterDistance : 2.0f;
              const float cW = 2.8f * (cDist / 2.0f);
              const float cH = cW / ((vpAspect >= 0.5f && vpAspect <= 4.0f) ? vpAspect : (16.0f / 9.0f));
              m_oxrSubmitter->SetCinemaQuadPose(true, cPose, cW, cH);
          }

          if (hOut.renderVrHudLayer && m_oxrSwapchain->GetHudSwapchain() != XR_NULL_HANDLE &&
              m_aiScheduler && m_aiScheduler->GetLatestUIMask() != nullptr) {
              XrPosef hPose{
                  {hOut.quadPose.qx, hOut.quadPose.qy, hOut.quadPose.qz, hOut.quadPose.qw},
                  {hOut.quadPose.px, hOut.quadPose.py, hOut.quadPose.pz}};
              m_oxrSubmitter->SetHudQuadPose(
                  m_oxrSwapchain->GetHudSwapchain(),
                  m_oxrSwapchain->GetHudWidth(),
                  m_oxrSwapchain->GetHudHeight(),
                  hPose, hOut.quadWidthMeters, hOut.quadHeightMeters);
          }
      }

      // Drive native game camera head-look when in active 3D gameplay (paused in menus, Theater, overlay, or when Layer 2 owns 6DOF orientation)
      bool external6DofActive = false;
      if (auto* vrOrch = SubsystemContext::Get().GetVrOrchestrator()) {
          const auto snap = vrOrch->GetTelemetrySnapshot();
          external6DofActive = vrOrch->IsExternalPluginConnected() && snap.inGame6DofActive;
      }
      m_inputManager.UpdateHeadTracking(
          m_cachedHeadsetPose,
          !theaterActiveNow && !external6DofActive && (m_lastCompatibility.shouldAttemptStereo || camSnapshot.IsValid()));

      m_stateMonitor.UpdateOpenXrHealth(true);
    } else {
      m_stateMonitor.UpdateStereoHealth(false);
      m_stateMonitor.UpdateOpenXrHealth(false);
    }
  } else {
    if (m_graphicsBackend && m_graphicsBackend->Healthy()) {
      m_graphicsBackend->SetState(StereoRendererState::DEGRADED);
    }
    m_stateMonitor.UpdateStereoHealth(false);
    m_stateMonitor.UpdateOpenXrHealth(false);
  }
  rollbackGuard.committed = true;
}

void FrameCoordinator::OnPresentEnd() {
  if (!m_frameActive)
    return;

  if (m_graphicsBackend && m_currentSnapshot.backend == GraphicsBackend::DX11) {
    m_gpuProfiler.EndFrame(
        static_cast<ID3D11DeviceContext *>(m_currentSnapshot.nativeContext));
  }

  auto report = m_stateMonitor.EvaluateHealth();
  m_dashboard.Update(report, m_cpuProfiler, m_gpuProfiler);

  m_dashboard.PrintToConsole();

  m_frameActive = false;
}

} // namespace vrinject
