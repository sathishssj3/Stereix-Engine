# Agent Code & Asset Map — Stereix Engine

Consult this index **before** opening large (`1,000+` line) files. Use `agy-fast` (`outline` / `read_slices` / `batch_search`) or ranged `read_file` (`<= 200` lines) on the exact slice below.

---

## Never Read Directly (Vendored / Generated / Multi-MB)
- `stereix-client/src/rendering/vulkan/vulkan_core.h` (23,203 lines — Vulkan SDK header)
- `stereix-client/src/rendering/openxr/openxr.h` (11,258 lines — OpenXR SDK header)
- `stereix-client/src/rendering/openxr/openxr_reflection.h` (9,588 lines — OpenXR reflection header)
- Raw multi-MB `vrinject.log` / `re2_framework_log.txt` files — run `scripts/filter_vr_log.ps1` instead.

---

## Hot Source Files (Symbol & Line-Range Index)

| File (Lines) | Area | Key Sections / Line Ranges |
| --- | --- | --- |
| [frame_coordinator.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp) (1,032) | Frame orchestration & OpenXR pose publish | `OnPresentBegin` (`L75`), `PostLocateCallback` -> `VrPoseRig::PublishFrame` (`L690-L731`), `EndFrame` pose-fallback & hand publish (`L753-L845`), `OnPresentEnd` (`L1015`) |
| [openxr_frame_submitter.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp) (1,012) | OpenXR wait/begin/locate/submit pacing | `GetLastKnownEyePoses` (`L19`), `EnsurePacingThreadRunning` (`L56`), `PacingThreadLoop` (`L90`), `ConsumePacedFrameState` 30ms ASW wait (`L127`), `WaitAndBeginFrame` (`L175`), `LocateViews` (`L245`), `BeginAndAcquireDX12` (`L561`), `ReleaseAndEndDX12` (`L613`) |
| [dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp) (1,758) | DX12 stereo dispatch, OSR gate, UI & laser | `Initialize` (`L210`), `Shutdown` (`L275`), `RenderStereo` + OSR VRAM hysteresis (`L398-L555`), `SubmitStereoFrame` (`L855`), Menu/UI latch (`L960-L1185`), laser/hand rays (`L1217-L1485`), Pre-UI capture (`L1519-L1595`), skipped-frame reset + `ReleaseAndEndDX12` (`L1651-L1720`) |
| [dx12_ui_surface_tracker.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_ui_surface_tracker.cpp) (918) | Separate RGBA UI capture & composite suppress | `OnClearRtv`/`OnDepthlessBind`/`OnRenderPassTarget` (`L185-L241`), `ConsumeFrame` (`L243`), `ConfigureMidFrameUiCapture` (`L410`), `OnPreResourceBarriers` (`L459`), `ConsumeUiSnapshotState` + `ResetPerFrameCounters` (`L622-L670`) |
| [dx12_fpp_viewmodel.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_fpp_viewmodel.cpp) (815) | Menu hands mesh, finger rigging & fade beams | HLSL `RotateYZ`/`PSMain`/`PSBeamMain` (`L52-L148`), `AppendTaperedFadeBeam` (`L149`), `BuildGeometry` (`L421`), `Render` (`L551`) |
| [stereix_re_bridge.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp) (3,487) | Layer 2 RE Engine REFramework plugin | `BridgeRuntimeState` (`L256`), `AtomicFppViewState` (`L385`), `PublishFppViewState` (`L441`), `HookedNativeGetViewMatrix` (`L510`), `ApplyJointAndMeshHiding` (`L1559`), `ApplyViaCameraFallback` (`L2182`), `ApplyBodyYawFollowRoot`/`SpineTwist` (`L3154-L3210`), `OnPresent` (`L3385`) |
| [osr_stereo.hlsl](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/osr_stereo.hlsl) (942) | Forward splat OSR compute shader (DX11/12/VK) | `LinearizeDepthMeters` (`L111`), `SampleFloatingMenuScreen` (`L223`), `CompositeTransparentVrHud` (`L370`), `CompositeVrLaserPointer` (`L483`), `ApplyOsrCasSharpen` (`L541`), `CSMain` Passes 0-3 (`L575-L942`) |
| [stereo_reprojection.hlsl](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl) (1,204) | Epipolar reprojection compute shader (fallback) | `InpaintDisocclusion`/`Coarse` (`L176-L245`), `ApplyCasSharpening` (`L323`), `ReprojectEye3D` (`L482`), `CompositeTransparentVrHud` (`L833`), `CompositeVrLaserPointer` (`L953`), `CSMain` (`L1010-L1204`) |
| [injectionManager.ts](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/launcher/electron/injectionManager.ts) (1,720) | Electron injection, OTA/hash check, profile merge | `verifyOtaAssetHash` (`L35`), `cleanReEngineLayer2Artifacts` (`L99`), `ipcMain.handle('inject:deploy')` (`L592`), profile discovery (`L942-L990`), `activeConfig` merge (`L1052-L1092`), Layer 2 RE adapter gating (`L1094-L1150`) |

---

## Companion Scripts & Profile Sync Map
- **Dev binary + shader deploy + hash verify:** `powershell -ExecutionPolicy Bypass -File scripts/deploy_dev.ps1`
- **Log triage (< 60 lines):** `powershell -ExecutionPolicy Bypass -File scripts/filter_vr_log.ps1`
- **Coupling ratchets:** `powershell -ExecutionPolicy Bypass -File scripts/check_coupling.ps1`
- **Onimusha (`OnimushaWotS`) profile copies (keep in sync across dev/launcher):**
  1. `stereix-client/profiles/custom_1794136173946_onimushawots.json`
  2. `%LOCALAPPDATA%\Programs\launcher\resources\profiles\custom_1794136173946_onimushawots.json`
  3. `%APPDATA%\Stereix Engine\custom_profiles\custom_1795688485854_onimushawots.json`
  4. `C:\Games\Onimusha - Way of the Sword\vrinject.json`
