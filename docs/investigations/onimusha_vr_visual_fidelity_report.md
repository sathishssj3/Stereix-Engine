# STEREIX Engine — VR Visual Fidelity Investigation Report

**Target Application:** *Onimusha: Way of the Sword* (`OnimushaWotS.exe`)  
**Rendering Stack:** DirectX 12 (`D3D12Core.dll` Agility SDK) · OpenXR (`Oculus` v1.208.0, `Oculus Quest2`, 72.0 Hz) · First-Person VR  
**Host Hardware / Settings Observed:** NVIDIA GeForce RTX 3050 6GB Laptop GPU ([config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L68-L73)) · Borderless `1920×1080` · DLSS Quality + TAA + FSR3 Frame Generation (`On`)  
**Investigation Branch / Commit:** `recovery/onimusha-fpp-stage-a` @ `261580bf`  
**Mode:** Strictly read-only diagnostic audit (no production source files or game binaries modified)  
**Attached Visual Reference:** [media_1796546588799_c7322443.jpg](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/.user_uploaded/media_1796546588799_c7322443.jpg) *(treated strictly as symptom confirmation of blur, foliage shimmer, edge distortion, and haloing — not as standalone root-cause proof)*

---

## Executive Summary

The degraded image quality, double images, severe foliage shimmer, poor depth perception, head-rotation instability, stutter, and intermittent third-person/theater fallbacks in *Onimusha: Way of the Sword* are **not caused by a single shader knob**. Runtime telemetry from [`_storage_/vrinject.log`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log), REFramework logs ([`re2_framework_log.txt`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_framework_log.txt)), game configuration ([`config.ini`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini)), STEREIX configuration ([`vrinject.json`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json)), and C++/HLSL pipeline source establish a **four-layer compounding failure chain**:

1. **50% Stereo/Mono Flapping & Synthetic Odd-Frame Corruption (`CONFIRMED`):** In-game **FSR3 Frame Generation** (`AlgorithmFG=FSR3`, `FrameGenerationMode=On`, `GenerateFramesCount=1` in [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L3-L49)) inserts an optically interpolated Present frame containing **zero UI clear / 3D pass work** on every alternate Present (`[UI-RT-DIAG]` `found=1/0`: `19,676` vs `18,427` across session). Meanwhile [`DepthLockManager::OnFrameEnd`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L110-L122) immediately transitions `LOCKED → LOST` and wipes `m_snapshot` to `0×0` on any 1-frame candidate mismatch across competing `854×480` DSVs (`dsvFmt=20` vs `19`, cleared vs uncleared). Result: `[PERF-DIAG]` measures `stereoOk=49%–50%` (session tail `49%–84%`), alternating real stereo reprojection (`finalStereo=1`) with flat/mono fallback (`finalStereo=0`), while odd FSR3 frames carry stale `renderedPoseId` poses into Oculus ATW — producing **double images, ghosting, unstable stereo, and head-motion judder**. [`DX12UpscalerObserver::ProbeLoadedModules`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_upscaler_observer.cpp#L7-L43) only checks `sl.dlss_g.dll` (`DLSS-G=0`) and misses FSR3 FG (`FidelityFX=1`).
2. **Severe Angular Resolution Collapse (`CONFIRMED`):** [`stereix_re_bridge.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L2572-L2606) expands Onimusha's vertical FOV from **`41.0° → 102.0°`** (`~6.2×` solid-angle magnification) on a single `1920×1080` mono backbuffer, **while** dedicated VRAM usage (`3673–3812 MB`) exceeds the RTX 3050 6GB's Windows DXGI budget (`3278–3330 MB`, `110%–116%`), forcing internal scene/depth resolution down to **`854×480`** (dipping to `742×418` and `640×360`). Stretching `854×480` over a `102° V × ~131° H` frustum leaves only **`4.7–6.5 internal pixels/degree`** before warping into Quest 2's **`1824×1872`** per-eye swapchains (`~18.7–19.1 px/deg`) — directly explaining **blurry/low-detail textures**.
3. **Coarse Depth Reprojection + Dead Bilateral Filter + CAS Over-Sharpening + Defeated Anisotropic Sampling (`CONFIRMED`):** Tier 3 OSR ([`osr_stereo.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/osr_stereo.hlsl)) **never executed (`osr=0%`, `0 / 18,950` `[STEREO-DIAG]` samples)** because [`DX12GraphicsBackend::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L502-L517) blocks OSR when `depthWidth * 2 < colorWidth` (`854×2 < 1920`) and when VRAM exceeds `85%` budget (`110%–116%`). Fallback [`stereo_reprojection.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L482-L680) defines [`SampleSmoothBilateralDepth`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L433-L478) as **dead code** (never called), samples `854×480` depth with `PointSampler`, runs only a 6-step epipolar search + 4-tap [`InpaintDisocclusionCoarse`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L217-L244), applies `0.78` CAS sharpening on `1920×1080` ([`stereo_reprojection.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1155)) despite `2.25×` depth mismatch, and uses `SampleLevel(LinearSampler, uv, 0)` in compute shaders (defeating `D3D12_FILTER_ANISOTROPIC` `MaxAnisotropy=16` declared in [`dx12_pipeline_state_cache.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_pipeline_state_cache.cpp#L94-L106)). Result: **foliage flicker, texture distortion around grass/enemies/sword/hands, and poor depth perception**.
4. **2.5-Frame Motion-to-Photon Pose Lag + Missing OpenXR Depth Layer + VRAM Paging Spikes (`CONFIRMED`):** [`OpenXRFrameSubmitter`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L157-L198) executes `xrWaitFrame`/`xrLocateViews` inside `Present()` rather than prior to simulation, producing `poseAge=(avg=2.5, max=3–4)` frames (`~35–55 ms` pose staleness). Although Oculus supports `XR_KHR_composition_layer_depth` (`depth=1`), [`OpenXRFrameSubmitter::ReleaseAndEndDX12`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L608-L668) submits **no `XrCompositionLayerDepthInfoKHR`** (disabling Positional TimeWarp / ASW 2.0), while VRAM oversubscription causes `p95=21.87–26.62 ms` / `max=45.94 ms` frame stalls and `VSync=True` fights OpenXR pacing. Separately, `[BODY-YAW-DIAG]` in [`re2_framework_log.txt`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_framework_log.txt) shows `joints=2 → joints=0` spine-twist loss (`spineTwist=0.0deg` with up to `-160.1°` yaw residual) in [`ApplyBodyFollowSpineTwist`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L3161-L3226).

---

## Phase 0 — Repository Preservation & Binary Hash Verification

### 0.1 Git Branch & Working Tree Inventory

- **Repository:** [c:\Users\sathi\.gemini\antigravity\scratch\Stereix-Engine](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine)
- **Active Branch:** `recovery/onimusha-fpp-stage-a`
- **HEAD Commit:** `261580bf` — `phase-b2: add readOnlyCameraDiscovery gate and read-only live discovery telemetry`
- **Working Tree Status (`git status --short`):** `268` dirty/untracked entries preserved verbatim (zero `reset`, `clean`, `checkout`, or production-file edits performed):
  - **Modified C++ / HLSL / Launcher / Config / Docs:** `stereix-client/CMakeLists.txt`, `stereix-client/adapters/reengine/stereix_re_bridge.cpp`, `stereix-client/adapters/reengine/stereix_re_bridge_math.h`, `stereix-client/include/stereix/engine_adapter_abi.h`, `stereix-client/shaders/{osr_stereo.hlsl, stereo_reprojection.hlsl}`, `stereix-client/src/core/{config_manager.*, engine_detector.cpp, frame_coordinator.cpp, version.h}`, `stereix-client/src/hooks/{dx11_hook.*, dx12_hook.cpp, dxgi_factory_hook.*, input_hook.*, input_manager.*}`, `stereix-client/src/memory_scanner/camera_delta_tracker.*`, `stereix-client/src/openxr/{openxr_frame_submitter.*, openxr_swapchain_manager.cpp}`, `stereix-client/src/rendering/dx11/dx11_lifecycle_manager.cpp`, `stereix-client/src/rendering/dx12/{dx12_descriptor_tracker.*, dx12_fence_manager.*, dx12_fpp_viewmodel.*, dx12_graphics_backend.*, dx12_lifecycle_manager.*, dx12_osr_reconstructor.*, dx12_stereo_renderer.*, dx12_stereo_resource_manager.*}`, `stereix-client/src/rendering/igraphics_backend.h`, `stereix-client/src/vr/{data_space_camera_adapter.*, vr_pose_rig.*, vr_session_orchestrator.*}`, `stereix-client/tests/test_*.cpp`, `stereix-client/launcher/{package.json, package-lock.json, electron/aiProfileService.ts, src/types/index.ts, e2e/regression-static.spec.ts}`, `stereix-client/profiles/custom_1794136173946_onimushawots.json`, `updates/*`, `stereix-docs/landing-page/*`, `skills-lock.json`, and `.agents/skills/*`.
  - **Untracked Existing Entries:** `SKILL.md`, `docs/research/`, and `stereix-client/src/rendering/dx12/musashi_menu_hands_mesh.h`.
  - **Only file created by this investigation:** [docs/investigations/onimusha_vr_visual_fidelity_report.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/investigations/onimusha_vr_visual_fidelity_report.md).

### 0.2 Build vs Deployed Runtime Binary Comparison

| Artifact | Location | Size (Bytes) | Modified (Local) | SHA-256 | Match Status |
| :--- | :--- | :---: | :---: | :--- | :--- |
| `vrinject.dll` (build) | [build/bin/vrinject.dll](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/build/bin/vrinject.dll) | `2,345,888` | `2026-12-06T00:30:01` | `B09EFE4B1EF31F1657C899A228BA1F548172D7226906DCAA118F4C7CB0DB4303` | Reference |
| `vrinject.dll` (game) | [C:/Games/Onimusha - Way of the Sword/vrinject.dll](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.dll) | `2,345,888` | `2026-12-06T00:30:01` | `B09EFE4B1EF31F1657C899A228BA1F548172D7226906DCAA118F4C7CB0DB4303` | **EXACT MATCH** |
| `vrinject.dll` (`_storage_`) | [C:/Games/Onimusha - Way of the Sword/_storage_/vrinject.dll](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.dll) | `2,345,888` | `2026-12-06T00:30:01` | `B09EFE4B1EF31F1657C899A228BA1F548172D7226906DCAA118F4C7CB0DB4303` | **EXACT MATCH** |
| `vr-inject-cli.exe` (build) | [build/bin/vr-inject-cli.exe](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/build/bin/vr-inject-cli.exe) | `182,176` | `2026-12-06T00:30:07` | `D575AFE0ECBD5E6F089A8A6B9101C4824CBEBD5733981DBEA6225868E73CF005` | Reference |
| `vr-inject-cli.exe` (game) | [C:/Games/Onimusha - Way of the Sword/vr-inject-cli.exe](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vr-inject-cli.exe) | `182,176` | `2026-12-06T00:30:07` | `D575AFE0ECBD5E6F089A8A6B9101C4824CBEBD5733981DBEA6225868E73CF005` | **EXACT MATCH** |
| `stereix_re_bridge.dll` (build) | [build/bin/adapters/reengine/stereix_re_bridge.dll](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/build/bin/adapters/reengine/stereix_re_bridge.dll) | `169,376` | `2026-12-05T19:34:31` | `BBAC47684387925319287453C3DC963A07EA95B7CABFA4D02EE45BAA6128A64C` | Reference |
| `stereix_re_bridge.dll` (plugin) | [C:/Games/Onimusha - Way of the Sword/reframework/plugins/stereix_re_bridge.dll](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/reframework/plugins/stereix_re_bridge.dll) | `169,376` | `2026-12-05T19:34:31` | `BBAC47684387925319287453C3DC963A07EA95B7CABFA4D02EE45BAA6128A64C` | **EXACT MATCH** |
| `OnimushaWotS.exe` | [C:/Games/Onimusha - Way of the Sword/OnimushaWotS.exe](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/OnimushaWotS.exe) | `603,245,984` | `2026-10-31T05:30:00` | `69FFEADC34CF3C828D5713FB9E869AA6D187231A117C385BA6D434A711C99B26` | Verified target |

Key installed runtime/mod support files present in `C:\Games\Onimusha - Way of the Sword\`:
- [dinput8.dll](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/dinput8.dll) (`21,987,328` B; REFramework `Commit hash: stereix-l2`), [dxgi.dll](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/dxgi.dll) (`34,208` B; proxy present next to game), [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json) (`1,090` B), [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini) (`25,392` B), [re2_fw_config.txt](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_fw_config.txt) (`3,298` B), [_storage_/vrinject.log](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log) (`24,917,038` B, ending `2026-12-06T00:12:29`), and [re2_framework_log.txt](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_framework_log.txt) (`560,085` B).

---

## Phase 1 — Rendering Pipeline Trace & Implementation Map

### 1.1 End-to-End Rendering Pipeline Diagram

```mermaid
flowchart TD
    subgraph Game["1. OnimushaWotS.exe (RE Engine DX12) + REFramework"]
        L2["stereix_re_bridge.dll (UpdateMotion + via.Camera Hook)<br/>Forces single mono camera vFOV 41.0° -> 102.0°<br/>Body yaw + spine twist (drops joints=2 -> joints=0)"]
        RE["RE Engine DX12 Scene + DLSS Quality + TAA<br/>Internal Depth/Color drops 1280x720 -> 854x480 -> 640x360<br/>Upscaled Backbuffer: 1920x1080 R10G10B10A2_UNORM (fmt=24)"]
        FG["FSR3 Frame Generation (config.ini: AlgorithmFG=FSR3, On)<br/>Even Present: Real 3D + UI | Odd Present: Synthetic FG (aClr +0)"]
        L2 --> RE --> FG
    end

    subgraph Hooks["2. STEREIX DX12 Interception & Discovery (vrinject.dll)"]
        DXH["DXGIFactoryHook + DX12Hook<br/>CreateSwapChain / Present / ResizeBuffers / ExecuteCommandLists<br/>OMSetRenderTargets / ClearDepthStencilView / ResourceBarrier / CreateDSV"]
        LCM["Dx12LifecycleManager (1920x1080 R10G10B10A2_UNORM)<br/>DX12UiSurfaceBridge (1280x720 f29 UI RT found 51.6%)"]
        DLM["Dx12DescriptorTracker -> DepthCandidateCollector -> DepthLockManager<br/>Locks 854x480 f20/f19; zero-grace LOCKED->LOST on mismatch (depth=0x0)<br/>Drops STEREIX own 1824x1872 D32_FLOAT FPP DSV (274,725 drops)"]
        DXH --> LCM
        DXH --> DLM
    end

    subgraph Coord["3. Orchestration & OpenXR Acquisition (Present-Time)"]
        FC["FrameCoordinator::OnPresentBegin<br/>Reads Pose N -> used NEXT game tick (poseAge=2.5 frames)<br/>SceneModeClassifier (false THEATER_2D on 0-draw/cursor frames)"]
        OXRB["OpenXRFrameSubmitter::BeginAndAcquireDX12<br/>PacingThreadLoop (xrWaitFrame) -> xrBeginFrame -> xrLocateViews<br/>Acquire/Wait 1824x1872 fmt=29 swapchain images"]
        FC --> OXRB
    end

    subgraph Stereo["4. Stereo Reconstruction & Composition (DX12GraphicsBackend / DX12StereoRenderer)"]
        RES["DX12StereoResourceManager::UpdateFrameResources<br/>Backbuffer 1920x1080 (t0) + Depth 854x480 R32_FLOAT_X8X24 (t1)<br/>LeftEye/RightEye 1824x1872 R8G8B8A8_UNORM UAV (u0/u1)<br/>3-slot ring fence + ComPtr retention + Barrier state validation"]
        OSR["DX12OsrReconstructor (osr_stereo.hlsl)<br/>SKIPPED 100% (osrExec=0: depth 854*2 < 1920 & VRAM > 85%)"]
        REPROJ["Fallback: stereo_reprojection.hlsl (cs_5_0/dx12)<br/>1) SampleLevel(LinearSampler,0) -> Bilinear only (AF=16 bypassed)<br/>2) PointSampler on 854x480 depth (SampleSmoothBilateralDepth unused)<br/>3) 6-tap epipolar search + 4-tap InpaintDisocclusionCoarse<br/>4) ApplyCasSharpening 0.78 | SrgbCorrection=0 | 50% Mono Fallback"]
        EXTRA["DX12FppViewmodelRenderer (MenuHands / disabled in-game FPP)<br/>ImGuiDX12Integration + UI 32-pt Readback Probe<br/>SafeCopyDX12Texture (f28 -> f29 OpenXR Swapchain)"]
        RES --> OSR -. blocked .-> REPROJ --> EXTRA
        RES --> REPROJ
    end

    subgraph Runtime["5. OpenXR Submission -> Oculus v1.208.0 -> Quest 2"]
        OXRE["OpenXRFrameSubmitter::ReleaseAndEndDX12<br/>SetSubmitPoseOverride (paired=100%, stale on odd FSR3 FG frame)<br/>Submits Projection Layer ONLY (NO XrCompositionLayerDepthInfoKHR)"]
        OC["Oculus Runtime (72 Hz, 1824x1872 Rec, 1280x720 HUD Swapchain unused/shader fallback)<br/>Rotational ATW + Optical ASW when p95 > 13.89ms (NO PTW)"]
        OXRE --> OC
    end

    FG --> DXH
    DLM --> FC
    LCM --> FC
    OXRB --> RES
    EXTRA --> OXRE
```

### 1.2 Exact Source Files, Functions & Resource Lifetimes

| Pipeline Stage | Source File & Key Symbols | Line References | Verified Behavior & Resource Lifetime / Sync Contract |
| :--- | :--- | :--- | :--- |
| **Game Hook Entry & DX12 Interception** | `dx12_hook.cpp` (`HookPresent`, `HookResizeBuffers`, `HookExecuteCommandLists`, `HookOMSetRenderTargets`, `HookClearDepthStencilView`, `HookResourceBarrier`, `HookCreateDepthStencilView`) | Logged in [vrinject.log](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log#L25-L57) | Intercepts `ID3D12CommandList4::BeginRenderPass`, `Enhanced Barriers` on `D3D12Core.dll`, `Present` via `DXGIFactoryHook`, DSV creation/binds, and barrier state transitions. |
| **Swapchain / Backbuffer Lifecycle** | `dx12_lifecycle_manager.cpp`, [dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L350-L369), `ReleaseResources` | [dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L350-L369), [vrinject.log](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log#L103-L113) | `ResizeBuffers` drains `DX12FenceManager` to GPU idle and clears `m_inFlight*`, `m_slotRetainedResources`, `m_stateTracker`, and backbuffer refs before swapchain resize. Zero persistent game backbuffer `ComPtr` leaks across resizes. |
| **DSV & Barrier Depth Tracking** | [`Dx12DescriptorTracker`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_descriptor_tracker.cpp#L6-L350) (`PopulateMetadata`, `RegisterDescriptor`, `ResolveDescriptorRaw`, `ObserveDepthTransitionBarrier`) | [`dx12_descriptor_tracker.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_descriptor_tracker.cpp#L38-L167) | Filters out `DENY_SHADER_RESOURCE` and non-typeless DSVs (`D32_FLOAT` `fmt=40` dropped `274,725` times — notably STEREIX's own `1824×1872` `DX12FppViewmodelRenderer` DSV). |
| **Depth Candidate Lock State Machine** | [`DepthCandidateCollector::OnFrameEnd`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_candidate_collector.cpp#L109-L133), [`DepthValidator::Validate`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_validator.cpp#L6-L93), [`DepthLockManager::OnFrameEnd`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L38-L185) | [`depth_lock_manager.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L67-L123) | Allows aspect-matched sub-res depth down to `0.20×` (`384×216` floor). `LOCKED` immediately transitions to `LOST` and resets `m_snapshot` on any 1-frame `bestCandidate->identity != m_snapshot.identity` mismatch (`depthValid=0`). |
| **Frame Coordination & OpenXR Pacing** | [`FrameCoordinator::OnPresentBegin`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L75-L962), [`OpenXRRuntimeManager`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_runtime_manager.cpp#L105-L153), [`OpenXRFrameSubmitter`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L72-L700) | [`frame_coordinator.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L607-L834) | Background `PacingThreadLoop` calls `xrWaitFrame`; `BeginAndAcquireDX12` consumes `predictedDisplayTime`, calls `xrBeginFrame` + `xrLocateViews` + `postLocateCallback_` (`PublishFrame`), acquires/waits `1824×1872` swapchains. |
| **Scene & FPP Orchestration** | [`VrSessionOrchestrator::UpdateFrame`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/vr_session_orchestrator.cpp#L422-L639), [`SceneModeClassifier::Update`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/scene_mode_classifier.cpp#L8-L127) | [`vr_session_orchestrator.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/vr_session_orchestrator.cpp#L465-L582) | Reads Layer 2 shared-memory camera (`stereix_re_bridge`), checks `stereoSessionActive`, manages `THEATER_2D` vs `GAMEPLAY_STEREO`, `[F4]` viewmodel 9-gate check (blocked: `f4_toggle_off` & `allowSyntheticFppViewmodel=false`). |
| **RE Engine Camera & Body Adapter** | [`stereix_re_bridge.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L1285-L2606), [`stereix_re_bridge_math.h`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge_math.h#L160-L845) | [`ApplyBodyFollowSpineTwist`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L3161-L3226) | Hooks `via.Camera::get_ViewMatrix` & `UpdateMotion`; reads `L_Eye`/`R_Eye`/`Head` joints; sets FOV to `102.0°` vertical; scales `Hair`/`Head`/accessories (`Cloak`, `Gauntlet`, etc.); publishes single mono camera + `renderedPoseId`. |
| **Stereo Resources & Samplers** | [`DX12StereoResourceManager`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L130-L944), [`DX12PipelineStateCache`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_pipeline_state_cache.cpp#L38-L182) | [`dx12_stereo_resource_manager.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L442-L902) | 3-frame ring (`MAX_FRAMES_IN_FLIGHT = 3`) of `ComPtr`s (`m_slotRetainedResources[3][3]`), `512 B` CBVs, `1824×1872` `R8G8B8A8_UNORM` UAVs; creates SRVs `t0` (`gameFmt=24`), `t1` (`R32_FLOAT_X8X24_TYPELESS`), `t2` (UI `f29`). |
| **Stereo Compute & Queue Sync** | [`DX12GraphicsBackend::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L395-L768) & [`SubmitStereoFrame`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L808-L1676), [`DX12StereoRenderer::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L241-L1017) | [`dx12_stereo_renderer.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L451-L1016) | Verifies `DX12BarrierBridge` state (`Known`) before touching depth/UI; retries cleanly in mono on any barrier fault; records `cs_5_0`/`dx12` compute dispatch + optional `DX12FppViewmodelRenderer` + ImGui + 32-pt UI readback + `SafeCopyDX12Texture`; syncs fences across queues if needed. |
| **OpenXR Submission** | [`OpenXRFrameSubmitter::ReleaseAndEndDX12`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L594-L700) | [`openxr_frame_submitter.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L608-L668) | Submits `XrCompositionLayerProjection` (`layerCount = 1`, `views = 2`); no `XrCompositionLayerDepthInfoKHR` depth chaining anywhere in OpenXR submitter. |

---

## Phase 2 — Image Quality Audit (16 Required Checks)

### 1. Actual Desktop Render Resolution
- **Measured:** Game swapchain backbuffer is **`1920×1080`** ([`[STATUS]`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log) `1920x1080 @ 70.4 FPS`, [`[DEPTH-DIAG]`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log) `swap=1920x1080`). Note [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L22-L44) has `WindowMode=Borderless` (`NormalWindowResolution=(1280,768)`, resized at startup from `1280×720` to `1920×1080` after initial `ResizeBuffers` at `vrinject.log:80,102-134`).
- **Pre-upscale scene render resolution:** Drops dynamically to **`854×480`** during active gameplay in the latest session (`12/06 00:11–00:12`), with earlier dynamic dips to **`742×418`** and **`640×360`** (`vrinject.log:14316-14367`).

### 2. Actual Left-Eye and Right-Eye Render Resolution
- **Measured:** **`1824×1872`** per eye (`3,414,528` pixels per eye, `6,829,056` pixels total).
- **Source & Telemetry Evidence:** [`frame_coordinator.cpp:607-635`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L607-L635), [`dx12_stereo_resource_manager.cpp:97-174`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L97-L174), and `vrinject.log:97`: `Dual-Eye Swapchain Created (1824x1872, Recommended=1824x1872, Format: 29)`.

### 3. OpenXR Recommended and Maximum View Dimensions
- **Recommended View Dimensions (Measured):** **`1824×1872`** (`vrinject.log:83`: `OpenXR: xrGetSystem succeeded (systemId=20, HMD='Oculus Quest2', RecommendedEye=1824x1872)`).
- **Maximum View Dimensions:** **`UNKNOWN`** — [`OpenXRRuntimeManager::QuerySystemCapabilities`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_runtime_manager.cpp#L145-L152) queries `XrViewConfigurationView` but stores only `views[0].recommendedImageRectWidth/Height`, discarding `maxImageRectWidth/Height` without logging.

### 4. OpenXR Swapchain Dimensions and Format
- **Stereo Projection Swapchain (Measured):** **`1824×1872`** (L/R separate swapchains), **`Format: 29`** (`DXGI_FORMAT_R8G8B8A8_UNORM_SRGB`) (`vrinject.log:97`). Internal compute UAV targets (`NexVR_LeftEyeTexture`, `NexVR_RightEyeTexture`) are **`1824×1872`**, **`Format: 28`** (`DXGI_FORMAT_R8G8B8A8_UNORM`, `[COLOR-DIAG]` `eyeFmt=28`), bitwise-copied into OpenXR's `Format: 29` swapchain via [`DX12StereoRenderer`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L108-L111).
- **HUD Quad Swapchain (Measured):** **`1280×720`**, **`Format: 29`** (`vrinject.log:98`), initialized at initial startup backbuffer size before Borderless expanded to `1920×1080` and left un-resized afterward ([`frame_coordinator.cpp:646-655`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L646-L655)); in-shader HUD fallback (`shader3d`) was used when HUD active (`uiFmt=29 uiMode=2`).

### 5. Per-Eye Viewport and Scissor Rectangles
- **Compute Dispatch:** No raster viewport/scissor is used for stereo reprojection; [`DX12StereoRenderer::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L770-L772) dispatches `((1824+7)/8, (1872+7)/8, 1) = (228, 234, 1)` threadgroups writing `[0..1823, 0..1871]`.
- **OpenXR Projection Views:** [`OpenXRFrameSubmitter::ReleaseAndEndDX12`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L618-L629) sets both `projectionViews[0]` and `[1]` `imageRect = { offset={0,0}, extent={1824, 1872} }`.
- **Optional 3D Viewmodel Raster Pass:** Uses full `[0..1824, 0..1872]` viewport/scissor on eye RTVs (only when MenuHands or `[F4]` FPP viewmodel active).

### 6. Actual Render Scale, Dynamic Resolution & Angular Pixel Density
- **STEREIX Output Scale:** `ResScale=1.00`, `useRecommendedResolution=true` ([vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L11), `vrinject.log:10`), so OpenXR eye swapchains stay `1824×1872`.
- **In-Game Dynamic Scaling:** Although [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L18,L37-L38) specifies `ImageQualityRate=1`, `UpscaleTypeOption=DLSS`, `UpscaleModeOption=Quality` (nominally `0.667×` = `1280×720` → `1920×1080`), **locked depth resolution collapsed mid-session** as follows:
  - Initial menus / startup (`16:12:22` & `23:50:25`): **`1280×720`** (`0.667×` of 1080p)
  - Active gameplay (`23:50:30`, `00:11–00:12`): **`854×480`** (`0.445×` linear / `19.8%` pixel area of 1080p; `2.25×` downscale ratio)
  - Heavy load dips (`23:56:08–23:56:16`): **`742×418`** (`0.386×`) and **`640×360`** (`0.333×`, Ultra Performance floor)
- **Quantitative Angular Resolution Collapse (Pixels Per Degree):**

| Scenario | Horizontal × Vertical Source | Vertical FOV | Horizontal FOV | Vertical px/deg | Horizontal px/deg |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Desktop Native 1080p (unmodified)** | `1920×1080` (DLSS internal `1280×720`) | `41.0°` ([`[FPV-DIAG]`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_framework_log.txt)) | `67.9°` (`16:9`) | `26.3` (`17.6` internal) | `28.3` (`18.9` internal) |
| **Quest 2 Recommended VR Eye Target** | `1824×1872` | `98.0°` (`L/R_rad -0.8727..+0.8378`) | `97.0°` (`-0.9076..+0.7854`) | `19.1 px/deg` | `18.8 px/deg` |
| **STEREIX Gameplay (102° vFOV + `854×480` internal)** | `1920×1080` (internal `854×480`) | `102.0°` (`m11=0.810`) | `~130.9°` (`m00=0.456`) | `10.6` (**`4.7` internal**) | `14.7` (**`6.5` internal**) |
| **STEREIX Heavy Load Dip (`640×360` internal)** | `1920×1080` (internal `640×360`) | `102.0°` | `~130.9°` | `10.6` (**`3.5` internal**) | `14.7` (**`4.9` internal**) |

Because Quest 2's optical FOV spans `98°` vertically (`L_tan=(-1.2799, 1.0000, -1.1918, 1.1106)`) and `stereix_re_bridge` increases RE Engine's vFOV from `41° → 102°`, internal pixel density collapses by **~4× to 5× linear (`16×–25×` per solid angle)** relative to desktop!

### 7. Upscaling and Temporal Reconstruction
- **Active in Game ([config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L3-L4,L9,L37-L38,L48-L49)):**
  - `UpscaleTypeOption=DLSS` (`DLSSPresetOption=PresetL`, `UpscaleModeOption=Quality`, `nvngx_dlss.dll` / `sl.dlss.dll` loaded)
  - `AntiAliasing=TAA`
  - `AlgorithmFG=FSR3`, `FrameGenerationMode=On`, `GenerateFramesCount=1` (`amd_fidelityfx_dx12.dll` loaded; `sl.dlss_g.dll` loaded on disk? Present in dir, not active per `DLSS-G=0`)
- **STEREIX Runtime Telemetry:** `vrinject.log:71`: `DX12UpscalerObserver: Streamline=1 (SetConstants=1, SetTag=1, Eval=1, DLSS-G=0) | FidelityFX=1 (ffxDispatch=1)`. **No FSR3 FG warning was emitted** because [`DX12UpscalerObserver::ProbeLoadedModules`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_upscaler_observer.cpp#L18-L43) only warns on `sl.dlss_g.dll`.

### 8. Depth Buffer Match to Color Frame
- **Mismatch (`CONFIRMED`):** Color texture bound at `t0` is `1920×1080` (`DXGI_FORMAT_R10G10B10A2_UNORM`), while depth bound at `t1` is **`854×480`** (`resFmt=19` `R32G8X24_TYPELESS`, `dsvFmt=20` `D32_FLOAT_S8X24_UINT`) — a **`2.25×` per-axis (`5.06×` area)** spatial mismatch on valid frames, and **completely absent (`depth=0x0`, `depthValid=0`) on 49.7% of Presents** (`[PERF-DIAG] stereoOk=49%–50%`).

### 9. Depth Copy, Resolve, or Reconstruction Path
- **Direct Typeless Binding (No Copy/Resolve):** [`DX12StereoResourceManager::UpdateViews`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L870-L896) creates an SRV on `depthRes` with `DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS`, `sampleCount=1` (no MSAA resolve needed).
- **Shader Reconstruction Behavior:** Because `osrExec=0` on 100% of frames, only [`stereo_reprojection.hlsl::ReprojectEye3D`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L482-L680) executes:
  - [`SampleSmoothBilateralDepth`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L433-L478) is **never invoked anywhere in the shader** (dead code).
  - Instead, `ReprojectEye3D` samples raw `854×480` depth using `PointSampler` (`s1`) over 6 coarse epipolar steps (`maxShiftTan` reduced from `0.135` to `~0.121` and `zSoftPad` inflated to `~0.17` because `depthDownscaleRatio = 2.25` triggers `coarseT = 0.30`).
  - Disoccluded pixels fall back to 4-tap [`InpaintDisocclusionCoarse`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L217-L244) (`depthDownscaleRatio` `2.25` lies in `(2.2, 5.0]`), smearing background/foreground texels horizontally.

### 10. Color and Depth Same-Frame Identity
- **Even / Real Game Frames:** Pre-upscale `854×480` depth and post-DLSS `1920×1080` swapchain backbuffer belong to the same simulation tick (subject to DLSS/TAA temporal sub-pixel jitter and history accumulation).
- **Odd / FSR3 FG Frames & Ping-Pong Thrashing:** On `found=0` Presents, `aClr` increments by `0` (no UI clear, synthetic FG Present); across real frames, competing `854×480` DSV candidates (`clears=0 binds=409083` vs `clears=31928 binds=125064`, `dsvFmt=20` vs `19`) cause `DepthLockManager` to swap/drop to `LOST` (`depthValid=0`). When `finalStereo=0`, [`DX12StereoRenderer`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L484) binds the `1×1` `NexVR_DummyDepthTexture`, detaching stereo depth entirely for that frame.

### 11. Texture Mip Selection and Mip Bias
- **In-Game Material Sampling:** Exact internal shader mip bias is **`UNKNOWN`** (not inspectable from DX12 hooks alone; DLSS typically applies a negative LOD bias relative to `854×480`→`1080p`, which cannot recover sub-480p geometry/silhouette loss under `102°` vFOV).
- **STEREIX Compute Shader Sampling:** [`DX12StereoResourceManager::UpdateViews`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L816) binds `GameColor` (`MipLevels=1`) and `stereo_reprojection.hlsl` samples via `SampleLevel(LinearSampler, uv, 0)` (locked to mip 0).

### 12. Sampler States and Anisotropic Filtering
- **Game Config ([config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L29)):** `SamplerQuality=Anisotropic16`.
- **STEREIX Root Signature ([`dx12_pipeline_state_cache.cpp:93-120`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_pipeline_state_cache.cpp#L93-L120)):**
  - `s0` (`LinearSampler`): `D3D12_FILTER_ANISOTROPIC`, `MaxAnisotropy=16`, `AddressU/V/W=CLAMP`, `MipLODBias=0.0f`.
  - `s1` (`PointSampler`): `D3D12_FILTER_MIN_MAG_MIP_POINT`, `MaxAnisotropy=1`, `AddressU/V/W=CLAMP`.
- **Critical Defect (`CONFIRMED`):** In HLSL Compute Shaders, `Texture2D::SampleLevel(..., 0)` takes explicit mip LOD `0` with **zero screen-space UV gradients (`ddx`/`ddy`)**. Hardware cannot compute an anisotropic footprint without gradients (nor `SampleGrad` with true footprint Jacobian under stereo warp/canted FOV), so `s0` **silently collapses to isotropic bilinear filtering** at mip `0`.

### 13. MSAA, TAA, and Anti-Aliasing Compatibility
- **MSAA:** Inactive (`sampleCount=1` on game backbuffer `1920×1080` and depth `854×480`, plus `Dx12DescriptorTracker` only accepts `SampleDesc.Count == 1`).
- **TAA + DLSS + FSR3 FG Interaction:** `AntiAliasing=TAA` + `DLSS` + `FSR3 FG` (`config.ini:3-4,38,48`) is maximally hostile to post-Present VR injection:
  - Camera pose jumps every frame due to 6DoF head motion at `poseAge=2.5` frames, invalidating mono TAA/DLSS temporal history whenever head angular velocity is non-zero -> smeared foliage and ghosted object trails.
  - `stereo_reprojection.hlsl` applies backward warp on jittered post-TAA color using un-jittered/coarse point depth and adds **CAS sharpening** (`0.78`, `casStrength` only drops to `0.62` above `2.5×` whereas `1920/854 = 2.25×` at [`stereo_reprojection.hlsl:1155`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1155)), turning TAA shimmer into high-frequency sparkling edges.

### 14. Alpha-Tested Foliage and Transparency Handling
- **Measured / Source Behavior:** Foliage canopies (matching the orange/green leaves in [media_1796546588799_c7322443.jpg](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/.user_uploaded/media_1796546588799_c7322443.jpg)) have sub-pixel alpha-cutout gaps at `1920×1080` DLSS output while the `854×480` pre-upscale depth buffer stores single binary depth samples per `2.25×2.25` screen block.
- On real frames (`finalStereo=1`), background sky/trunk depth leaks between leaves in the `854×480` DSV, causing `ReprojectEye3D` to warp some foliage blocks at foreground disparity and adjacent leaves/halos at background disparity (`0` disparity), while `InpaintDisocclusionCoarse` streaks foreground leaf colors along `+eyeSign` epipolars.
- Translucent particles/effects do not write depth and are warped using whatever opaque geometry lies behind them, causing double-vision separation around foreground sword/alpha FX.

### 15. HDR, Color-Space, and Format Conversion
- **Game Side:** `HDRMode=False`, `Gamma=1`, `Saturation=0.64`, `OpenColorIOSDRConfig=ForPCMonitor` ([config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L15,L17,L23,L30)); swapchain format `24` (`DXGI_FORMAT_R10G10B10A2_UNORM`).
- **STEREIX Pipeline (`[COLOR-DIAG]` in `vrinject.log:123+`):**
  - `gameFmt=24` (`R10G10B10A2_UNORM`), `eyeFmt=28` (`R8G8B8A8_UNORM`), `uiFmt=29` (`R8G8B8A8_UNORM_SRGB`), `uiMode=2`, `srgbCorr=0`.
  - [`DX12StereoResourceManager::UpdateFrameResources`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L467-L469) sets `consts.srgbCorrection = (c.srgbCorrection && !targetIsSrgb) ? 1 : 0`. Because OpenXR swapchain format is `29` (`UNORM_SRGB`), `targetIsSrgb = true`, so `srgbCorr=0` (avoiding double-sRGB darkening in `stereo_reprojection.hlsl`).
  - **Latent Bug Found:** [`dx12_graphics_backend.cpp:587`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L587) assigns `osrParams.srgbCorrection = c.srgbCorrection` **without** the `!targetIsSrgb` guard! If OSR is ever re-enabled while `vrinject.json` has `srgbCorrection=true`, `osr_stereo.hlsl` will apply IEC sRGB gamma transfer onto data copied raw to an `_SRGB` swapchain (severe dark crush / double gamma).
  - **10-bit → 8-bit Truncation:** `R10G10B10A2_UNORM` is written to `R8G8B8A8_UNORM` without dithering (minor banding in fog/dark forest).
  - **SDR Transfer Curve Precision:** **`UNKNOWN`** whether RE Engine `OpenColorIOSDRConfig=ForPCMonitor` on `R10G10B10A2_UNORM` outputs pure 2.2 power-law or IEC 61966-2-1 sRGB before raw copy to Oculus `Format: 29`.

### 16. Motion Vectors and Temporal-History Validity
- **Motion Vectors:** **`NONE` captured or consumed.** Neither `stereo_reprojection.hlsl` nor `osr_stereo.hlsl` reads RE Engine motion vectors.
- **OSR Temporal History (`HistoryColor`/`HistoryDepth`):** Inactive (`osr=0%`, `0` dispatches across entire session).
- **Game-Side Motion Vectors:** Valid only for desktop mono DLSS/TAA (degraded by 2.5-frame Pose Lag); **invalid across synthetic FSR3 FG frames** and unavailable to Oculus ATW/ASW.

---

## Phase 3 — Stereo & Depth Investigation

### 3.1 Stereo Synchronization & Alternating Mono Collapse
- **Architecture:** Single-view mono game render + depth-based post-process warp (`HookManager: UNIVERSAL MODE (Depth Reprojection)`, `vrinject.log:52`). `stereix_re_bridge.cpp` hooks `via.Camera` **once per game tick** at the HMD eye midpoint (`src=EyeMidpoint`), **not** dual-eye or alternate-eye.
- **Measured Stability:** Across `18,950` `[STEREO-DIAG]` transition samples over the entire log, `depthValid=1` (`9,748`) vs `depthValid=0` (`9,202`), with `finalStereo=1` (`8,586`, `45.3%` of transitions) and **`osrExec=1: 0` (`0.0%`)**. Across real-time per-second `[PERF-DIAG]` windows during gameplay (`00:11:20–00:11:41`), **`stereoOk=49%–84%`** (settling at **`49%–50%`** during active gameplay `00:11:32–00:11:41`).
- **Observed Mechanism in Logs ([`vrinject.log:74968–75054`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log)):**
  - Alternating Presents (`~13–15 ms` apart) flip `[UI-RT-DIAG] found=1` (real game frame, `aClr +4`, UI RT present) and `found=0` (FSR3 FG synthetic frame, `aClr +0`, zero UI RT).
  - Competing `854×480` DSV candidates (`dsvFmt=20` vs `19`, `clears=0/binds=409083` vs `clears=31928/binds=125064` in `[DEPTH-DIAG]`) cause [`DepthLockManager::OnFrameEnd`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L110-L121) to enter `LOST` (`state=6`) whenever `bestCandidate->identity != m_snapshot.identity`, clearing `m_snapshot` to `0×0` (`depthValid=0`, `ShouldAttemptStereo=0`). Note that `DepthLockManager` recovers `m_snapshot.identity` immediately on the next frame in `VERIFYING` (`state=3`) before logging `[OK] Depth Buffer Locked` after 5 verification frames — causing rapid `finalStereo=1 / finalStereo=0` frame-by-frame flashing (`~35 Hz` stereo alternating with `~35 Hz` flat convergence-shifted mono `menuConv = halfIpd / max(TheaterDistance, 2.5f)`!).
  - Notice that in the `ShouldAttemptStereo == 0` mono fallback branch ([`stereo_reprojection.hlsl:1061-1127`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1061-L1127)), STEREIX still applies a flat horizontal convergence shift (`menuConv`), so **every object within ~5 meters alternates depth by ~2–10 cm every ~14 ms**, creating double images/ghosting.

### 3.2 Projection Matrices, Eye Offsets & IPD Double-Scaling
- **Headset Optical Asymmetric FOV (`[OXR-DIAG]`):**
  - Left Eye: `L_rad=(-0.9076, 0.7854, -0.8727, 0.8378)` → `L_tan=(-1.2799, +1.0000, -1.1918, +1.1106)` (`97.0° H × 98.0° V`)
  - Right Eye: `R_rad=(-0.7854, 0.9076, -0.8727, 0.8378)` → `R_tan=(-1.0000, +1.2799, -1.1918, +1.1106)`
  - OpenXR measured Quest 2 lens IPD: **`0.0682 m` (`68.2 mm`)**.
- **Game Camera Projection & Bridge Expansion (`[CAM-DIAG]` & `[FPP-DIAG]`):**
  - During gameplay: `camValid=1 conf=100.00 LH=0 revZ=1 hasView=1`, `gameProj=(m00=0.456, m11=0.810)` → `gameTanX = 1/0.456 = 2.193`, `gameTanY = 1/0.810 = 1.235` (matching `fov=102.0°` vertical, `~130.9°` horizontal).
  - **C++ Projection Clamp Mismatch (`CONFIRMED`):** Both [`DX12StereoResourceManager::UpdateFrameResources`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L540) and [`DX12GraphicsBackend::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L532) clamp `gameTanX` at **`1.85`**, whereas `1/0.456 = 2.193`. In `stereo_reprojection.hlsl`, [`ComputeEffectiveGameTan`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L419-L420) accidentally recomputes `immersiveTanX = immersiveTanY * gameAspect = 1.235 * 1.778 = 2.195` (bypassing the clamped `GameTanHalfFovX`), **but** if OSR runs (`osr_stereo.hlsl`), clamped `1.85` shrinks horizontal FOV by `~16%`, misaligning world geometry and disparity!
- **IPD Mismatch & `StereoConvergence` Hyper-Stereo Inflation (`CONFIRMED`):**
  - OpenXR reports physical HMD IPD = **`0.0682 m`**, yet [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L16-L17) hardcodes `ipd = 0.064 m` (`-4.2 mm`) **and** `convergence = 3.2 m` (whose `aiNotes` mistakenly describes it as *"3.2m third-person convergence"*).
  - [`stereo_reprojection.hlsl:1131-1134`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1131-L1134) computes `depthStrength = clamp(sqrt(5.0f / StereoConvergence), 0.75f, 1.65f) = sqrt(5.0 / 3.2) = 1.25×`!
  - Effective half-IPD becomes `0.032 × 1.25 = 0.040 m` (`80 mm` effective IPD — **`1.17×` Quest 2's true `68.2 mm` IPD**), causing miniature world scale, excessive eye strain, and **`25%` wider disocclusion holes** on foreground grass, enemies, sword, and arms.
- **Coordinate Conventions:** Game adapter outputs canonical row-major right-handed (`LH=0`) Reverse-Z (`revZ=1`), `near = 0.08 m` ([`frame_coordinator.cpp:250`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L250) & [`stereix_re_bridge.cpp:2606`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L2606)), `far = 1000.0 m`. Note `vrinject.json:8` (`rowMajorMatrices: true`) contradicts `vrinject.json:21` `aiNotes` ("Column-Major matrices"), though Layer 2 bypasses Layer 1 memory scanning (`camValid=1 conf=100`).
- **Temporal History Sharing Between Eyes:** Not currently occurring in STEREIX (since `osr=0%`), though if `osr_stereo.hlsl` is enabled without per-eye separated history/DLSS jitter cancellation, single-buffer history contamination would apply.

### 3.3 Depth Resource Aliasing & Stale References
- **Self-Observation Drop Noise (`CONFIRMED`):** [`Dx12DescriptorTracker`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_descriptor_tracker.cpp#L152-L162) logged `resolveNotReadableDrops = 274,725` with `lastDrop=1824x1872 dF=40 rF=40 fl=0x2` — STEREIX's own [`DX12FppViewmodelRenderer`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L784-L810) creates `1824×1872` `DXGI_FORMAT_D32_FLOAT` (`fmt=40`) DSVs that hook callbacks re-observe every frame. `resolveStaleResourceDrops=0`, `resolveMisses=0`, and barrier validation (`SafeRetainTrackedResource`) kept device-removal faults at `0`.

---

## Phase 4 — Head-Motion Stability & Frame Pacing Audit

### 4.1 OpenXR Pacing, Display Time & Pose Age
- **Execution Order ([`openxr_frame_submitter.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L72-L198,L542-L700)):**
  1. Dedicated `PacingThreadLoop` calls `xrWaitFrame(session)` asynchronously to obtain `predictedDisplayTime` for the *next* Present.
  2. Inside `IDXGISwapChain::Present` → `SubmitStereoFrame` → `BeginAndAcquireDX12`: consumes that pre-waited `predictedDisplayTime`, calls `xrBeginFrame`, triggers the next background `xrWaitFrame`, calls `xrLocateViews(displayTime)`, and fires `postLocateCallback_` → `VrPoseRig::PublishFrame(framePoseId)` ([`frame_coordinator.cpp:690-729`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L690-L729)).
  3. Acquires and waits OpenXR `1824×1872` swapchain images (`WaitImages`).
  4. Executes `RenderStereo` on DX12 queue, then looks up `renderedPoseId` in `VrPoseRig` Ledger (`SetSubmitPoseOverride`, [`dx12_graphics_backend.cpp:1645-1660`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L1645-L1660)) and calls `ReleaseAndEndDX12` (`xrEndFrame`).
- **Measured Pose Pipeline Latency:** Every `[PERF-DIAG]` sample in the latest session reports **`poseAge=(avg=2.5 max=3–4 pair=100%)` frames**. At 70.4 FPS (`14.21 ms`/Present), `2.5–4` frames equals **`~35–57 ms` between `xrLocateViews` camera sampling and GPU Present**!
  - Why `poseAge` reaches 2.5–4 frames: Present-time pose publication cannot affect the *current* frame (already rendered); it feeds the *next* game `UpdateMotion` tick, passes through RE Engine's `UsingIndepentRenderWorker=Enable` + `ParallelBuildCommandList=Enable` (`8` threads in [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L62-L67)), plus **+1 frame** queued by FSR3 Frame Generation (`GenerateFramesCount=1`).
  - **Odd-Frame ATW Contradiction:** Even though `pair=100%`, `renderedPoseId` only updates on real simulation frames. On every odd FSR3-interpolated Present, pixels contain an optical-flow midpoint blend between pose `N-1` and `N`, yet `SetSubmitPoseOverride` labels them with a single discrete `renderedPoseId`. Oculus Asynchronous Timewarp computes `delta = HMD_pose(displayTime) * inv(submittedPose)` against a mismatched optical midpoint — creating double-vision rotational swim whenever turning your head.

### 4.2 Command Queue & GPU Synchronization
- [`DX12StereoRenderer::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp#L273-L297,L974-L1016) checks `QueuesShareSameDevice`, prefers `Dx12LifecycleManager::GetMainQueueComPtr()`, performs fence synchronization (`MAX_FRAMES_IN_FLIGHT = 3`), waits on `m_frameFences[frameIndex]` before reusing ring buffers, and restores exact observed resource barrier states.
- GPU work of STEREIX's compute pass is lightweight (**`gpuMs = 1.09–1.58 ms`**), and CPU hook + OpenXR work is **`cpuMs = 1.65–5.33 ms`** (including `xrWaitMs = 0.00–3.62 ms`).

### 4.3 Missing `XR_KHR_composition_layer_depth` (Reprojection Deficiency)
- `OpenXRRuntimeManager` (`vrinject.log:81`) logs **`OptionalExts: depth=1 cylinder=1 fbRefresh=1`**, confirming Oculus v1.208.0 supports depth layer submission.
- However, [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L13) has **`"depthSubmission": false`**, and [`OpenXRFrameSubmitter`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L608-L668) contains **zero `XrCompositionLayerDepthInfoKHR` creation or `.next` chaining code**.
- Without depth submission, Quest 2 cannot perform **Positional TimeWarp (PTW) / ASW 2.0**; translational jitter and sub-72 Hz reprojection degrade into 2D rotational warp + optical-flow ASW 1.0 artifacts.

### 4.4 Separating Rendering Stutter vs. Headset Runtime Reprojection

| Metric Window | Effective FPS | Avg Frame (`ms`) | `p95` (`ms`) | `max` (`ms`) | StdDev (`ms`) | `cpuMs` | `gpuMs` | `xrWaitMs` | Drops | VRAM (`Used / Budget`) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `00:11:06–00:11:19` (3 windows) | `56.2–56.7` | `17.63–17.78` | `24.60–25.33` | `27.92–45.94` | `3.06–4.63` | `3.15–5.33` | `1.23–1.58` | `1.55–2.70` | `2–13` | `3708–3729 / 3278–3330 MB` |
| `00:11:20–00:11:41` (12 windows) | `64.3–71.2` | `14.04–15.55` | `15.86–26.62` | `23.62–34.16` | `1.66–3.88` | `1.65–5.29` | `1.09–1.58` | `0.00–3.62` | `0–12` | `3673–3812 / 3277–3330 MB` |

- **Actual Rendering Stutter (`CONFIRMED`):**
  1. **VRAM Oversubscription (`110%–116%`):** GPU usage (`3673–3812 MB`) continuously exceeds the RTX 3050 6GB's Windows DXGI budget (`3277–3330 MB`) due to `TextureQualityOption=HIGH`, `ShadowQualityOption=HIGHEST`, `VFogQualityOption=HIGH`, desktop swapchains + FSR3 FG buffers + STEREIX OpenXR `1824×1872` swapchains & UAVs. DX12 WDDM eviction/paging spikes `p95` to **`21.87–26.62 ms`** and `max` up to **`45.94 ms`** (far above `13.89 ms` 72 Hz frame budget).
  2. **Desktop `VSync=True` + FSR3 FG:** [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L40) enables `VSync=True` on a Borderless desktop display (mode table shows 60 Hz/144 Hz display modes), conflicting with Oculus 72.0 Hz `xrWaitFrame` pacing (`drop=0–13` per window, `sd` up to `4.63 ms`).
  3. **Base Frame Rate Below Target:** `70.4` effective Presents with FSR3 FG (`1:1` synthesis) implies real game simulation/rendering runs at only **`~28–35 FPS` (`~28–35 ms` real scene time)**!
- **Headset Runtime Reprojection (`HIGH CONFIDENCE` / Telemetry Partial):** Because `frameMs` (`avg=14.04–17.78 ms`, `p95=24–26 ms`) constantly misses the `13.89 ms` (72 Hz) deadline, Oculus runtime (`v1.208.0`) forces continuous **ATW/ASW** without depth (`depthSubmission=false`). True Oculus runtime ASW invocation count is not directly exposed by STEREIX (`UNKNOWN` from Oculus compositor stats), but missed GPU/Present deadlines guarantee runtime reprojection amplification on top of desktop FSR3 FG artifacts.

---

## Phase 5 — Official `praydog/REFramework` Architecture Comparison

**Reference:** [https://github.com/praydog/REFramework](https://github.com/praydog/REFramework) (**MIT License**). Note also STEREIX's prior clean-room study ([vr_reference_architecture_comparison.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/research/vr_reference_architecture_comparison.md)) and the fact that STEREIX already hosts `stereix_re_bridge.dll` inside REFramework (`dinput8.dll`, revision `stereix-l2`).

### 5.1 Architectural Comparison (`praydog/REFramework` vs. STEREIX Engine)

| Dimension | `praydog/REFramework` (`VR.cpp`, `D3D12Component.cpp`, `OpenXR.cpp`) | STEREIX Engine (`vrinject.dll` + `stereix_re_bridge.dll`) | Safe Integration Lessons & Constraints for STEREIX |
| :--- | :--- | :--- | :--- |
| **Stereo Rendering Method** | **True Native Stereo / Synchronized Sequential / AFR (`VR_AlternateFrameRendering`)** via RE Engine `via.Camera` + `via.render.RenderTargetOperator` / SceneView hooks: engine actually renders distinct left and right camera matrices (either both views sequentially in one tick or strictly synchronized alternate eyes). | **Single-View 2D+Depth Reprojection:** `stereix_re_bridge.cpp` sets **one** center camera (`102°` vFOV) per tick; `stereo_reprojection.hlsl` warps that mono backbuffer into 2 eyes using `854×480` depth (`osr=0%`). | **Do not attempt synchronous dual-eye full-res RE Engine rendering on RTX 3050 6GB** (`3673/3330 MB` already exceeds VRAM; real game is `~35 FPS` mono). **Alternating-Eye + Tier 3 OSR (`osr_stereo.hlsl`)** is feasible at `1×` render cost if paired with true per-eye view/projection hooks and clean depth! |
| **Eye Resolution & FOV** | Sizes game internal render target (`OpenXRResolutionScale` in [re2_fw_config.txt](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_fw_config.txt#L95)) and overrides per-eye asymmetric projection matrices directly to match OpenXR `XrFovf` (`1824×1872` Quest 2 frustum, square pixels). | Forces desktop `1920×1080` camera to symmetric `102°` vFOV (`~131° H`), overflowing GPU dynamic scaler to `854×480`, then warps into `1824×1872` asymmetric Quest 2 views. | Align per-frame render aspect & frustum to OpenXR eye tangents (or decoupled desktop-window bypass once RE Engine SceneView sizing is verified safe). |
| **OpenXR Pacing & Latency** | Executes OpenXR `xrWaitFrame` / `xrLocateViews` synchronized cleanly with engine tick / render begin (`VR_AsyncRendering_V3`, fence sync), feeding fresh predicted poses into camera matrices *before* command lists record. | Calls `xrWaitFrame` on async pacing thread consumed inside **`Present()`**, publishing pose only *after* frame `N` finished GPU rendering (`poseAge=2.5` frames, `35–57 ms`). | Shift OpenXR pose prediction / sample timing closer to `UpdateMotion` / frame-begin simulation tick, keeping `ImagePoseLedger` pairing mandatory for `xrEndFrame`. |
| **TAA, Upscaling & Jitter** | Hooks RE Engine jitter / TAA (`pd-upscaler` / per-eye history isolation) or provides toggles for `VR_ForceAntiAliasing`, `VR_ForceMotionBlur` (see [re2_fw_config.txt](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_fw_config.txt#L84-L91)) to prevent cross-eye temporal smearing. | Reads post-DLSS/TAA/FSR3-FG backbuffer without jitter awareness, without FG detection for FSR3, and applies CAS sharpening (`0.78`). | Require **FSR3/DLSS Frame Generation OFF** (`FrameGenerationMode=Off`). If keeping DLSS/TAA, pass jitter & `depth >= 50%` cleanly; test native sharpening disabled first when validating base fidelity. |
| **OpenXR Depth & Composition** | Submits OpenXR projection swapchains cleanly synced on DX12 queue; desktop mirror uses `VR_DesktopRecordingFixSkipPresent`. | Creates OpenXR swapchains without `XrCompositionLayerDepthInfoKHR` (`depthSubmission=false`, no implementation in `openxr_frame_submitter.cpp`). | Implement optional `XR_KHR_composition_layer_depth` (supported by Oculus `depth=1`) once depth is stable at >=50% resolution and clean barriers are maintained. |
| **Dependencies & Portability Risks** | Depends on RE Engine RTTI/TDB layouts, DirectStorage/D3D12 hook signatures, and game-specific RE Engine version (`re2_framework_log.txt` shows missing `Renderer::hasInstance`, missing `LooseTextureLoader` DStorage GUID, and RE9 fallback warnings on *Onimusha WotS*). | STEREIX `stereix_re_bridge.dll` already uses REFramework C Plugin API cleanly for read/write of `app.CameraManager`, `via.Camera`, and skeleton joints without fragile D3D12 hook duplication inside REFramework. | **CRITICAL:** REFramework is **MIT-licensed**, allowing clean-room study and compliant adaptation (with MIT notice if code reused), **but DO NOT assume RE2/RE4/MHRise render-target or camera offsets match *Onimusha: Way of the Sword***. Verify every RE Engine method via RTTI before hooking dual-eye or AFR passes, and never let two D3D12 hook layers (`REFramework VR` + `vrinject.dll`) hook the same DX12 vtable simultaneously (`re2_fw_config.txt` currently has REFramework VR `VR` inactive / no HMD ownership, avoiding conflict). |

---

## Phase 6 — Developer-Only VR Visual Fidelity Diagnostic Report

Every metric below is directly observed in [`_storage_/vrinject.log`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log), [`config.ini`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini), [`vrinject.json`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json), or source code (`stereix-client/src/`). Where telemetry is not currently emitted, it is explicitly marked `UNKNOWN`.

| # | Diagnostic Field | Measured Value / Configuration State | Evidence Source |
| :---: | :--- | :--- | :--- |
| 1 | **Desktop resolution** | **`1920×1080`** swapchain (`DXGI_FORMAT_R10G10B10A2_UNORM`, Borderless; initial window `1280×720` resized at boot) | [`vrinject.log`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log#L80), `[STATUS]` (`1920x1080`), `[COLOR-DIAG]` (`gameFmt=24`), [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L44) |
| 2 | **Left-eye resolution** | **`1824×1872`** (`R8G8B8A8_UNORM` internal UAV -> `R8G8B8A8_UNORM_SRGB` OpenXR swapchain) | [`frame_coordinator.cpp:632`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L632), `vrinject.log:97`, `[COLOR-DIAG]` |
| 3 | **Right-eye resolution** | **`1824×1872`** (`R8G8B8A8_UNORM` internal UAV -> `R8G8B8A8_UNORM_SRGB` OpenXR swapchain) | [`frame_coordinator.cpp:632`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L632), `vrinject.log:97`, `[COLOR-DIAG]` |
| 4 | **OpenXR recommended resolution** | **Recommended: `1824×1872`** (`Oculus` v1.208.0, `Oculus Quest2`, `72.0 Hz`) · **Max: `UNKNOWN`** (not stored/logged) | [`vrinject.log:81-83`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/_storage_/vrinject.log#L81-L83), [`openxr_runtime_manager.cpp:149-150`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_runtime_manager.cpp#L149-L150) |
| 5 | **Render scale** | **OpenXR target:** `1.00` (`useRecommendedResolution=true`) · **In-game internal render scale (via DSV):** **`0.445×`** (`854×480` / `1920×1080`), dropping to **`0.386×`** (`742×418`) and **`0.333×`** (`640×360`); startup `0.667×` (`1280×720`); `config.ini` `ImageQualityRate=1`, `UpscaleModeOption=Quality` | [`vrinject.json:11`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L11), `vrinject.log:10,80,14316-14367`, [`config.ini:18,37`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L18-L37) |
| 6 | **Frame time** | **Avg: `14.04–17.78 ms`** (`56.2–71.2` effective FPS; last sample `70.4 FPS`, `avg=14.21 ms`), **`p95=15.86–26.62 ms`**, **`max=23.62–45.94 ms`**, **`sd=1.66–4.63 ms`** *(approx. 28–35 real FPS + 2× FSR3 FG)* | `[PERF-DIAG]` (`vrinject.log:71640–74894`) |
| 7 | **GPU time** | **STEREIX stereo compute pass: `1.09–1.58 ms`** (last sample `1.22 ms`) · **Full game scene GPU time:** `UNKNOWN` *(not separately instrumented; implied `~25–35 ms` per real game render frame)* | `[PERF-DIAG]` `gpuMs`, [`dx12_graphics_backend.cpp:1680-1682`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L1680-L1682) |
| 8 | **CPU time** | **STEREIX `OnPresentBegin` CPU time: `1.65–5.33 ms`** (includes `xrWaitMs = 0.00–3.62 ms`; last sample `cpuMs=4.25 ms`, `xrWaitMs=2.47 ms`) · **Game simulation thread CPU time:** `UNKNOWN` | `[PERF-DIAG]` `cpuMs` & `xrWaitMs`, [`frame_coordinator.cpp:82,823-825`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L821-L826) |
| 9 | **Reprojection status** | **App-side STEREIX:** `osr=0%` (`0/18,950`), fallback `stereo_reprojection.hlsl` active on `stereoOk=49%–84%` (`50%` recent gameplay), `depthSubmission=false` (`0` OpenXR depth layers), `poseAge=2.5 (max 3–4)` frames · **Oculus Runtime ASW/ATW trigger rate:** `UNKNOWN` *(not queried from Oculus compositor stats, but `p95 > 13.89 ms` guarantees active runtime reprojection)* | `[PERF-DIAG]`, `[STEREO-DIAG]`, [`vrinject.json:13`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L13), [`openxr_frame_submitter.cpp:608-668`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L608-L668) |
| 10 | **Dropped frames** | **`drop=0–13` per `[PERF-DIAG]` reporting window** (`0, 1, 2, 3, 12, 13` observed across recent 15 windows; last window `drop=1`) | `[PERF-DIAG]` (`vrinject.log:71640–74894`), [`openxr_frame_submitter.cpp:167,685`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L167-L685) |
| 11 | **Depth resource dimensions** | **`854×480`** during active gameplay (`dsvFmt=20` / `resFmt=19`, `arr=1`), flapping with **`0×0`** (`depthValid=0`); earlier transitions `1280×720`, `742×418`, `640×360` | `[STEREO-DIAG]` (`2,087` `854×480` vs `2,066` `0×0` in last 15k lines), `[DEPTH-DIAG]`, `vrinject.log:80,14316-14367` |
| 12 | **Depth validity** | **`50.3%` in recent `[STEREO-DIAG]`** (`2,087 / 4,153` valid; full session `9,748 / 18,950 = 51.4%`); **`stereoOk=49%–50%`** per-frame in recent `[PERF-DIAG]`; `274,725` DSV drops on non-readable `1824×1872` `D32_FLOAT` (`fmt=40`) | `[STEREO-DIAG]`, `[PERF-DIAG]`, [`dx12_descriptor_tracker.cpp:152-162`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_descriptor_tracker.cpp#L152-L162) |
| 13 | **Color/depth frame identity** | **Same tick on real (`found=1`) frames spatially (modulo `2.25×` resolution ratio + TAA jitter)**; **mismatched/absent (`depth=0x0`, `aClr +0`) on alternate synthetic FSR3 FG frames & DSV swap frames** · Color source also alternates between post-clear full-res backbuffer (`[PRE-UI-RT] active=1`) and non-cleared/fallback (`active=0`: `640` vs `640`) | `[STEREO-DIAG]`, `[UI-RT-DIAG]`, `[PRE-UI-RT]`, [`depth_lock_manager.cpp:110-121`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L110-L121) |
| 14 | **Stereo mode** | **Requested:** `Auto` ([vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L24)) · **Actual:** **Tier 4 Compute Depth Reprojection ([`stereo_reprojection.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl)) alternating ~50/50 with Mono (`ShouldAttemptStereo=0`) + intermittent `THEATER_2D` fallback** (`osr=0%`) | `vrinject.log:52,71-72`, `[STEREO-DIAG]` `osrExec=0`, `[PERF-DIAG]` `osr=0% stereoOk=50%`, `[FPV]` |
| 15 | **Upscaling mode** | **Game:** `DLSS` (`Quality`, `PresetL`) + **`FSR3 Frame Generation On (1x)`** (`Streamline=1`, `FidelityFX=1`, `DLSS-G=0`) · **STEREIX:** No ML upscaler (`SampleLevel` bilinear warp + `0.78` CAS sharpening) | [`config.ini:3,9,37-38,48-49`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L3-L49), `vrinject.log:71`, [`stereo_reprojection.hlsl:1155`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1155) |
| 16 | **Anti-aliasing mode** | **`TAA`** (`AntiAliasing=TAA` in `config.ini`, MSAA `1x` / disabled) + **CAS sharpening `0.78`** in `stereo_reprojection.hlsl` | [`config.ini:4`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L4), [`stereo_reprojection.hlsl:1155`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1155) |
| 17 | **Texture sampling configuration** | **Game:** `SamplerQuality=Anisotropic16` · **STEREIX Compute:** `s0 = D3D12_FILTER_ANISOTROPIC (MaxAnisotropy=16)` + `s1 = MIN_MAG_MIP_POINT`, **but `SampleLevel(..., 0)` in `CSMain` disables anisotropic gradients -> effective Bilinear + Point depth (`SampleSmoothBilateralDepth` unused)** | [`config.ini:29`](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L29), [`dx12_pipeline_state_cache.cpp:93-120`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_pipeline_state_cache.cpp#L93-L120), [`stereo_reprojection.hlsl:433-643`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L433-L643) |

### 6.1 Proposed Developer-Only `[VF-DIAG]` Extension (For Future Validation)
To eliminate remaining `UNKNOWN` items without per-frame overhead, log once every 360 frames (or on change):
1. `oxrMaxW/H` from `XrViewConfigurationView` alongside `RecommendedEye`.
2. `GameColorW/H` vs `GameDepthW/H` vs `EyeTargetW/H` + derived `ColorDepthRatio` and `EffectiveHalfIpdMeters` (`ipd * 0.5 * depthStrength`).
3. `OculusFrameStats` (via OpenXR `XR_EXT_performance_settings` / runtime timing delta `actualPresent - predictedDisplay`) & `fDraw3D` / `fDepthClears` / `fUiClears` per Present so synthetic FG frames are flagged explicitly.

---

## Phase 7 — Ranked Root-Cause Report & Repair Sequence

### 7.1 Confidence Ranking Overview

| ID | Category | Finding | Rating | Symptoms Explained |
| :---: | :--- | :--- | :---: | :--- |
| **RC-01** | Stereo / Stability | In-game **FSR3 Frame Generation (`On`)** + **`DepthLockManager` zero-grace `LOST` wipe** -> **50% stereo/mono flapping & odd-frame ATW pose mismatch** | **CONFIRMED** | Double images (3), ghosting (3), unstable stereo (7), head-turn instability (5), stutter/judder (8) |
| **RC-02** | Visual Quality | **Extreme angular PPD collapse (`41°→102°` vFOV on `854×480`–`640×360` internal scene)** stretched to `1824×1872` VR eyes (`~3.5–4.7` internal px/deg) | **CONFIRMED** | Blurry/low-detail textures (1), foliage/object shimmer (2), texture distortion (6) |
| **RC-03** | Visual Quality / Perf | **VRAM oversubscription (`3673–3812 / 3330 MB`, 110%–116%)** triggers DX12 paging stutter, dynamic resolution collapse, and **disables Tier 3 OSR (`osr=0%`)** | **CONFIRMED** | Stutter/poor pacing (8), blurry textures (1), foliage/disocclusion tearing (2, 4, 6) |
| **RC-04** | Head-Motion Stability | **Present-time `xrWaitFrame`/`xrLocateViews` + worker queue + FG -> `poseAge=2.5` (max `3–4`) frames (~35–57 ms lag)** | **CONFIRMED** | Severe instability during head rotation (5), ghosting (3) |
| **RC-05** | Head-Motion Stability | **Missing `XR_KHR_composition_layer_depth` submission** (`depth=1` supported by Oculus, `depthSubmission=false`, no implementation in submitter) | **CONFIRMED** | Translational judder during head motion (5), sub-72 Hz ASW 1.0 warp artifacts (6, 8) |
| **RC-06** | Visual Quality / Stereo | **Dead `SampleSmoothBilateralDepth` + `PointSampler` `854×480` depth + 6-tap coarse epipolar warp + `InpaintDisocclusionCoarse` + `0.78` CAS sharpening** | **CONFIRMED** | Foliage/edge flickering (2), distortion around grass/enemies/sword/hands (6), poor depth (4) |
| **RC-07** | Visual Quality | **Compute shader `SampleLevel(LinearSampler, ..., 0)` bypasses `Anisotropic16` filter** (isotropic bilinear fallback at mip 0) | **CONFIRMED** | Ground/foliage texture blur at grazing angles (1) |
| **RC-08** | Stereo / Depth | **`StereoConvergence=3.2 m` inflates effective IPD by `1.25×` (`80 mm`)** while `ipd=0.064` ignores OpenXR Quest 2 IPD (`0.0682 m`) | **CONFIRMED** | Exaggerated close-range parallax, wider disocclusion halos on sword/enemies/grass (4, 6) |
| **RC-09** | Head-Motion Stability | **Desktop `VSync=True` fighting 72 Hz OpenXR compositor pacing** | **HIGH CONFIDENCE** | Periodic Present stalls (`drop=0–13`, `p95=24–26 ms`) (8) |
| **RC-10** | Camera / FPP | **`SceneModeClassifier` triggers `THEATER_2D` on 0-draw/cursor frames -> intermittent 3rd-person fallback (`reason=theater_mode_active`, 137 transitions)** | **CONFIRMED** | Intermittent third-person fallback (9) |
| **RC-11** | Visual Quality | **Latent OSR double-gamma bug (`osrParams.srgbCorrection` ignores `!targetIsSrgb`) + `gameTanX` clamped to `1.85` (true `2.193`)** | **CONFIRMED** | *(Masked while `osr=0%`; will crush shadows & distort 102° FOV immediately when OSR enables)* |
| **RC-12** | FPP / Body Align | **`stereix_re_bridge` loses spine twist (`joints=2 → joints=0`, `spineTwist=0.0°`, up to `-160.1°` yaw residual)**; `vrinject.json` `aiNotes` vs `rowMajorMatrices` contradiction | **CONFIRMED** | Incorrect camera/body alignment (10) |
| **RC-13** | HUD / Diagnostics | **`[PRE-UI-RT]` 50% flapping (`640/640`) & `DX12FppViewmodelRenderer` `1824×1872` DSV self-observation (`274,725` DSV drops)** | **CONFIRMED** | UI-RT flicker & diagnostic tracker overhead *(separated from 3D world fidelity)* |
| **RC-14** | Runtime Metrics | **Exact Quest 2 runtime ASW ratio, exact in-game DLSS pre-input resolution per frame, and in-game shader mip bias** | **UNKNOWN** | Not instrumented in current STEREIX telemetry |

---

### 7.2 Detailed Analysis of Confirmed Issues (7 Required Fields Each)

> **Separation Note:** Issues are grouped cleanly into **(A) Visual Quality & Rendering Pipeline**, **(B) Stereo, Depth & Head-Motion Stability**, **(C) Camera Discovery & First-Person Integration**, and **(D) HUD & Diagnostic Overhead**.

#### Group A — Visual Quality & Image Fidelity

##### RC-02: Angular Pixel Density Collapse (`102°` vFOV on `854×480`–`640×360` Internal Render)
1. **Source file & function:** `stereix_re_bridge_math.h` [`ComputeOpenXrMatchedFovDeg`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge_math.h#L789-L833) called from [`stereix_re_bridge.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L2525-L2606); [`DepthLockManager`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L98-L101) telemetry.
2. **Evidence:** `[FPV-DIAG]` `fov=41.0->102.0`, `[CAM-DIAG]` `gameProj=(m00=0.456,m11=0.810)`, `[DEPTH-DIAG]` `top=(854x480 ...)` (`742×418` and `640×360` dips at `vrinject.log:14316-14367`).
3. **Root cause:** Widening vertical FOV from `41° → 102°` stretches a single `1920×1080` mono viewport across `~6.2×` more solid angle while overloading GPU/VRAM so RE Engine's dynamic scaler drops internal rendering to `854×480` (`~0.445×` / `480p`), giving only **`4.7 internal px/deg` vertically** (`3.5` at `360p`) before magnifying onto `1824×1872` Quest 2 lenses (`19.1 px/deg`).
4. **User-visible symptom:** Blurry, painterly low-detail foliage/bark/ground textures (Symptom 1), blocky silhouettes (Symptom 6).
5. **Proposed correction:** First free VRAM/GPU headroom (RC-03, RC-01) so internal depth holds `1280×720+`; second, evaluate supersampled desktop swapchain target (`2560×1440` or `2880×1620` if VRAM permits after fixing settings) or true per-eye AER rendering with matched per-eye projection tangents instead of hyper-wide `102°×131°` mono capture.
6. **Regression risk:** Increasing desktop render resolution directly increases GPU load & VRAM on the 6GB RTX 3050 *(Quality-vs-FPS trade-off must be benchmarked one step at a time)*.
7. **Validation test:** Verify `[DEPTH-DIAG]` stays `>= 1280×720` continuously and `[VF-DIAG]` confirms `>= 10–14 internal px/deg` while maintaining `< 13.89 ms` real frame time.

##### RC-03: VRAM Oversubscription (`3673–3812 / 3330 MB`) & Tier 3 OSR Bypass (`osr=0%`)
1. **Source file & function:** [`DX12GraphicsBackend::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L491-L517); [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L2-L39).
2. **Evidence:** `[PERF-DIAG]` `vram=3673/3330MB` to `3812/3330MB` (`osr=0%`), `[STEREO-DIAG]` `osrExec=0` (`0 / 18,950`), `frameMs max=45.94 ms`.
3. **Root cause:** High game preset (`HIGH` textures/meshes/bloom/SSR/VFog, `HIGHEST` shadows, FSR3 FG buffers) plus Quest 2 `1824×1872` OpenXR swapchains/UAVs exceeds Windows DXGI dedicated budget by `~400–530 MB`. Concurrently, `RenderStereo` disables `preferOsr` whenever `depthWidth * 2 < colW` (`854×2 < 1920`) OR `usage/budget >= 0.85` (`110% >= 85%`), locking Tier 3 OSR completely off.
4. **User-visible symptom:** Severe paging stutter (`p95=24–26 ms`, Symptom 8), forced fallback to coarse single-pass shader (Symptoms 2, 4, 6), dynamic resolution collapse (Symptom 1).
5. **Proposed correction:** Document quality-vs-FPS trade-off and reduce in-game VRAM consumers (`TextureQualityOption` HIGH → MEDIUM, `ShadowQualityOption` HIGHEST → MEDIUM, disable `FSR3 FG` & extra post-FX buffers) until `vram < 80%` budget (`< 2660 MB`), AND fix `osrParams.srgbCorrection` / `gameTanX` clamp bugs before testing Tier 3 OSR.
6. **Regression risk:** Lower shadow/texture tier slightly reduces ultra-close texture sharpness if over-cut, though `1920×1080` `854×480` dynamic drop currently destroys far more detail than Medium textures *(verify net sharpness visually)*.
7. **Validation test:** Confirm `[PERF-DIAG]` `vramUsage < 0.85 * vramBudget` across 5+ minutes of combat and `p95 frameMs` drops cleanly without `max > 25 ms` paging spikes.

##### RC-06: Dead Bilateral Depth Filter, Point-Sampled Coarse Warp & CAS Over-Sharpening
1. **Source file & function:** [`stereo_reprojection.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L217-L244,L433-L478,L482-L680,L1155) (`SampleSmoothBilateralDepth`, `ReprojectEye3D`, `InpaintDisocclusionCoarse`, `CSMain`).
2. **Evidence:** Source inspection proves `SampleSmoothBilateralDepth` (lines `433–478`) has **0 call sites**; `ReprojectEye3D` calls `GameDepth.SampleLevel(DEPTH_SAMPLER, ..., 0)` where `DEPTH_SAMPLER = PointSampler` (`s1`), runs 6 epipolar taps + `InpaintDisocclusionCoarse`, and `CSMain:1155` applies `casStrength = 0.78` (`1920/854 = 2.25 <= 2.5`).
3. **Root cause:** Point-sampled `854×480` binary depth snaps `2.25×2.25` pixel blocks across thin leaves, enemies, katana blades, and hand outlines; 6-tap search misses thin foreground hits or smears coarse blocks via `InpaintDisocclusionCoarse`; aggressive `0.78` CAS sharpens coarse block boundaries and TAA noise.
4. **User-visible symptom:** Foliage and object-edge flickering (Symptom 2), wavy texture distortion around grass/enemies/sword/hands (Symptom 6), flat/stair-stepped depth cutouts (Symptom 4).
5. **Proposed correction:** (After depth resolution & stability are restored in RC-01/RC-03): disable or dial back CAS sharpening during diagnostic baseline (`casStrength=0`), wire edge-aware bilateral depth sampling on sub-res depth if needed, and graduate to Tier 3 OSR multi-pass scatter+halo-guard once `osrParams` bugs (RC-11) are fixed.
6. **Regression risk:** Over-smoothing depth can soften near-foreground edges; CAS must remain off during baseline fidelity checks so artifacts are not masked by sharpening.
7. **Validation test:** Visual A/B inspection on static trees/foliage and foreground sword edges with CAS=0 vs fixed bilateral/OSR path.

##### RC-07: Compute Shader `SampleLevel(..., 0)` Defeating `Anisotropic16` Sampler
1. **Source file & function:** [`dx12_pipeline_state_cache.cpp:93-106`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_pipeline_state_cache.cpp#L93-L106) (`GetStereoRootSignature`) and [`stereo_reprojection.hlsl`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L643,L737,L1085) (`CSMain` / `ReprojectEye3D`).
2. **Evidence:** `s0` configures `D3D12_FILTER_ANISOTROPIC` `MaxAnisotropy=16`, while compute shader invokes `GameColor.SampleLevel(LinearSampler, uv, 0)`.
3. **Root cause:** `SampleLevel` with explicit LOD `0` supplies zero screen-space partial derivatives in a compute shader, forcing GPU hardware into simple 4-tap bilinear filtering. Additionally, `GameColor` only has `MipLevels=1`, and warping across asymmetric canted Quest 2 rays (`1824×1872` vs `1920×1080`) stretches UV footprints non-uniformly across the peripheral lens.
4. **User-visible symptom:** Additional softness/blur on angled surfaces and oblique ground/foliage when warped (Symptom 1).
5. **Proposed correction:** Compute analytical/finite-difference UV footprint derivatives `ddx/ddy` across neighboring eye rays (`SampleGrad`) or supersampled 4-tap Lanczos/bicubic reconstruction in `CSMain` when magnifying `GameColor` (`1920×1080` → `1824×1872` peripheral distortion), rather than relying on hardware `Anisotropic16` with `SampleLevel(...,0)`.
6. **Regression risk:** Higher ALU/texture bandwidth in stereo compute pass (estimate `+0.2–0.4 ms` GPU time).
7. **Validation test:** Measure stereo pass `gpuMs` in `[PERF-DIAG]` and inspect angled ground/bark detail at `0°` and `45°` gaze eccentricity.

##### RC-11: Latent OSR Double-Gamma Bug & Horizontal FOV Clamp Mismatch (`CONFIRMED` Code Defect, Currently Masked by `osr=0%`)
1. **Source file & function:** [`DX12GraphicsBackend::RenderStereo`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L532,L587); [`DX12StereoResourceManager::UpdateFrameResources`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp#L540).
2. **Evidence:** `dx12_graphics_backend.cpp:587` sets `osrParams.srgbCorrection = c.srgbCorrection` unconditionally (ignoring `targetIsSrgb = (m_targetFormat == R8G8B8A8_UNORM_SRGB)`), unlike `dx12_stereo_resource_manager.cpp:467-469`; line `532` clamps `gTanX <= 1.85` while `102°` vFOV `16:9` has `1/0.456 = 2.193`.
3. **Root cause:** OSR parameter setup omitted both the `!targetIsSrgb` check added for `stereo_reprojection.hlsl` and the wider tangent bound needed for `102°` vFOV.
4. **User-visible symptom:** Masked now because `osr=0%`; the moment OSR activates, it will double-darken colors and distort horizontal scale by `~16%`.
5. **Proposed correction:** Share one helper computing `StereoShaderCalibration` for both fallback constants and `DX12OsrDispatchParams` (no duplicated logic, consistent `!targetIsSrgb` and unclamped `gameAspect`-derived tangent).
6. **Regression risk:** Low if unified via a single tested helper and unit-tested against `_SRGB` swapchains.
7. **Validation test:** Extend [`test_osr_projection_math.cpp`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/build/bin/test_osr_projection_math.exe) / add unit test asserting `osrParams.srgbCorrection == 0` when swapchain format is `29` (`R8G8B8A8_UNORM_SRGB`) and `gameTanHalfFovX == 2.193` when `vFov = 102°`.

---

#### Group B — Stereo, Depth & Head-Motion Stability

##### RC-01: In-Game FSR3 Frame Generation + `DepthLockManager` Zero-Grace `LOST` Wipe -> 50% Stereo/Mono Flapping
1. **Source file & function:** [`DepthLockManager::OnFrameEnd`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/heuristics/depth_lock_manager.cpp#L110-L122), [`DX12UpscalerObserver::ProbeLoadedModules`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_upscaler_observer.cpp#L7-L43), [`stereo_reprojection.hlsl:1061-1127`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1061-L1127), [config.ini](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L3,L48-L49).
2. **Evidence:** `[STEREO-DIAG]` `depthValid=1` (`9,748`) vs `depthValid=0` (`9,202`), `[UI-RT-DIAG]` alternating `found=1` (`aClr +4`) / `found=0` (`aClr +0`) every `~14 ms`, `[PERF-DIAG] stereoOk=49%–50%` (`00:11:32–00:11:41`), `[DEPTH-DIAG]` competing `854×480` DSVs (`clears=0` vs `clears=31k`, `fmt=20` vs `19`).
3. **Root cause:** FSR3 Frame Generation injects a synthetic Present every alternate frame with zero game 3D/UI render work and mid-pose interpolated pixels (`SetSubmitPoseOverride` feeds stale `renderedPoseId` to ATW). Simultaneously, `DepthLockManager::OnFrameEnd` immediately sets `m_state = DepthLockState::LOST` and erases `m_snapshot` with zero hysteresis frames when `bestCandidate->identity != m_snapshot.identity`, forcing `ShouldAttemptStereo=0` (flat mono convergence-shift fallback) on every other frame. `DX12UpscalerObserver` only detects `sl.dlss_g.dll` and fails to flag FSR3 FG.
4. **User-visible symptom:** Persistent double images and ghosting (Symptom 3), unstable flickering stereo (Symptom 7), head-turn judder (Symptom 5), poor frame pacing (Symptom 8), and secondary triggers into RC-10 / RC-13.
5. **Proposed correction:**
   - First (config test, 1 variable): Disable in-game Frame Generation (`FrameGenerationMode=Off` in `config.ini`) and re-capture telemetry.
   - Second (engine fixes): Extend `DX12UpscalerObserver` to detect active FSR3 FG / warn; add hysteresis (`3–5` missing-frame grace in `DepthLockManager::LOCKED` before `LOST`, provided `DX12BarrierBridge::SafeRetainTrackedResource` keeps resource valid); stabilize ping-pong `854×480` DSV selection (prefer cleared scene depth over uncleared copies cleanly).
6. **Regression risk:** Turning off FG lowers effective desktop counter from `~70` back to native `~35 FPS` until GPU load (`102°` mono vs `88°` / game quality) is tuned for `72 Hz` or true ASW — **mandatory documented trade-off**. Adding grace frames in `DepthLockManager` must strictly verify resource liveness and state via `DX12BarrierBridge` before use to preserve `0x887A002B` safety.
7. **Validation test:** Re-run Onimusha session and verify `[PERF-DIAG] stereoOk == 99%–100%` and `[UI-RT-DIAG]` shows `found=1` consecutively without `found=0` alternate-frame alternation.

##### RC-04: `2.5`-Frame Motion-to-Photon Latency (`poseAge=2.5`, Max `3–4` Frames)
1. **Source file & function:** [`FrameCoordinator::OnPresentBegin`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp#L690-L729) (`postLocateCallback_` → `PublishFrame`), [`OpenXRFrameSubmitter::BeginAndAcquireDX12`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L542-L592).
2. **Evidence:** Every `[PERF-DIAG]` sample shows `poseAge=(avg=2.5 max=3–4 pair=100%)`.
3. **Root cause:** `xrWaitFrame` / `xrLocateViews` executes at `Present()`, so the published headset pose does not take effect until the *following* game `UpdateMotion` tick, traverses RE Engine's `UsingIndepentRenderWorker=Enable` + `ParallelBuildCommandList=Enable` (`config.ini:62-67`) pipeline, plus `+1` frame buffer from FSR3 FG (`GenerateFramesCount=1`), totaling `~35–57 ms` lag.
4. **User-visible symptom:** World lags/swims behind head rotation before ATW catches up, intensifying ghosting/blur during turns (Symptoms 5, 3).
5. **Proposed correction:** Eliminate FG queue (`+1` frame removed immediately); invoke pre-tick `xrLocateViews` using latest predicted display time inside `stereix_re_bridge`'s pre-camera update hook (or synchronize `xrWaitFrame` with simulation start as in REFramework), tagging the resulting pose into the command-list Pose Ledger so ATW delta stays `< 1–1.5` frames.
6. **Regression risk:** Calling `xrLocateViews` from game update thread requires thread-safe `XrSession` access and valid `predictedDisplayTime` monotonicity checks.
7. **Validation test:** `[PERF-DIAG]` `poseAge avg <= 1.2` (`max <= 2`), `pair == 100%`, with crisp head-turn stability.

##### RC-05: Missing `XR_KHR_composition_layer_depth` Submission
1. **Source file & function:** [`OpenXRFrameSubmitter::ReleaseAndEndDX12`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp#L594-L700), [`OpenXRSwapchainManager`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp), [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L13).
2. **Evidence:** `vrinject.log:81` `OptionalExts: depth=1`, `vrinject.json:13` `"depthSubmission": false`, and zero `XrCompositionLayerDepthInfoKHR` usage in `openxr_frame_submitter.cpp`.
3. **Root cause:** OpenXR depth swapchain creation and `XrCompositionLayerDepthInfoKHR` `.next` chaining are not implemented in `OpenXRFrameSubmitter`/`OpenXRSwapchainManager`.
4. **User-visible symptom:** Quest 2 runtime cannot execute Positional TimeWarp / ASW 2.0 on sub-72 Hz frames, amplifying translational judder and distortion during lean/strafe + head turn (Symptoms 5, 8).
5. **Proposed correction:** Allocate per-eye `R32_FLOAT` OpenXR depth swapchains when `depthLayerSupported_` & `config.depthSubmission` are enabled, project/copy reconstructed/warped eye depth during stereo compute, and chain `XrCompositionLayerDepthInfoKHR` with exact `nearZ`/`farZ` matching `DX12StereoResourceManager`.
6. **Regression risk:** Adds `2 × 1824×1872 × 4 B × swapLen` (`~40–55 MB`) VRAM — only enable *after* RC-03 resolves VRAM budget, or scale swapchain appropriately.
7. **Validation test:** Verify `xrEndFrame` `XR_SUCCESS` with `depthInfo` attached on Oculus v1.208.0 and test translational lean smoothness at capped 36 FPS.

##### RC-08: `StereoConvergence=3.2 m` Hyper-Stereo Inflation (`1.25×` IPD = `80 mm`)
1. **Source file & function:** [`stereo_reprojection.hlsl:1131-1134`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl#L1131-L1134), [`dx12_graphics_backend.cpp:580-582`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L580-L582), [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L16-L17).
2. **Evidence:** `[OXR-DIAG]` shows physical Quest 2 IPD = `0.0682 m`, while `vrinject.json` sets `ipd=0.064` & `convergence=3.2`. Formula `clamp(sqrt(5.0 / 3.2), 0.75, 1.65) = 1.25` yields `effectiveHalfIpd = 0.040 m` (`80 mm`).
3. **Root cause:** Config inherited a *"3.2m third-person convergence"* value (`aiNotes`) into a FPP formula normalized around `5.0 m = 1.0×`! In First-Person VR, close objects (hands, sword, grass at `0.5–1.5 m`) get `25%` exaggerated horizontal disparity and `25%` wider disocclusion tear bands.
4. **User-visible symptom:** Exaggerated miniature depth scale and larger tearing halos around sword/hands/grass (Symptoms 4, 6).
5. **Proposed correction:** Default FPP `convergence` to `5.0 m` (`depthStrength = 1.00×` orthoscopic) and prefer OpenXR's hardware-reported `oxrIPD` (`0.0682 m`) when `config.ipd` is unset/default.
6. **Regression risk:** Distant vista depth feels slightly subtler (natural 1:1 human scale) vs miniature hyper-stereo; third-person mode users who want toy-scale pop can keep manual slider override.
7. **Validation test:** Verify `effectiveHalfIpd == 0.5 * oxrIPD` (`0.0341 m`) via unit test & `[VF-DIAG]`, confirm reduced sword/grass disocclusion width.

---

#### Group C — Camera Discovery & First-Person Integration

##### RC-10: Intermittent Third-Person / Theater Fallback (`reason=theater_mode_active`)
1. **Source file & function:** [`SceneModeClassifier::Update`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/scene_mode_classifier.cpp#L56-L112), [`VrSessionOrchestrator::UpdateFrame`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/vr_session_orchestrator.cpp#L482-L483), [`DX12GraphicsBackend::SubmitStereoFrame`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L1107-L1124).
2. **Evidence:** Full log `[FPV]` counts show **`137` transitions** to `CAMERA_ATTACHED reason=theater_mode_active requested=FPP_WIDE effective=OFF (3rd-Person VR)` alongside `210` `OVERRIDE_ACTIVE`, e.g. `vrinject.log:69059-69166`:
   - `00:10:38.083 [FPV] state=CAMERA_ATTACHED reason=theater_mode_active ... effective=OFF (3rd-Person VR)`
   - `00:10:38.096 [MENU-QUAD] cinema=1 ... (force=0 f8Mode=0 cursor=1 theater=1 stereo=1 latchedLost=0 uiMenu=0 alpha=0/16 sol=0)`
   - `00:10:38.597 [FPV] state=OVERRIDE_ACTIVE ...` (`+514 ms` later, restored!)
3. **Root cause:** Note two triggers: (a) Onimusha / mouse pointer events set `cursor=1` (`CURSOR_SHOWING`, `+0.50` score), and whenever transient FG/empty Presents drop `depthClearCount == 0` (`+0.45`–`+0.70`) or `cursorVisibleInGame` combines with transient angular velocity / adapter hints, `nonGameplayScore >= 0.65` enters `THEATER_2D` (`kEntryHysteresisSec` expires) and forces FPP `effective=OFF (3rd-Person VR)` before flipping back 0.5 s later. Notice at `00:10:38.096`, `uiMenu=0 alpha=0/16 sol=0` proves there was **no actual pause/title menu open**!
4. **User-visible symptom:** Intermittent sudden drop out of First-Person VR into 3rd-person / Theater screen during gameplay (Symptom 9).
5. **Proposed correction:** Ensure `stereix_re_bridge` emits authoritative `STEREIX_SCENE_HINT_GAMEPLAY` vs `MAIN_MENU`/`PAUSE`/`CUTSCENE` (`adapterSceneHint`) whenever `app.CameraManager` confirms normal gameplay so `SceneModeClassifier` takes Signal 4 directly instead of fragile cursor/clear heuristics; also suppress cursor-only score when Layer 2 confirms gameplay and controller is active.
6. **Regression risk:** Must still transition cleanly to Theater/Menu when genuine Pause/Title/Cutscene occurs (check `mGetIsNormalMode`, `mInGameCheckOverwriteIsInGame`, `uiOpaqueSamples >= 12`).
7. **Validation test:** Play 5+ minutes with mouse untouched / combat active; verify `0` unintended `theater_mode_active` flips while pause menu still triggers cleanly on Esc.

##### RC-12: Incorrect Body / Camera Yaw Alignment (`joints=2 → joints=0` Spine Loss)
1. **Source file & function:** [`stereix_re_bridge.cpp::ApplyBodyFollowSpineTwist`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp#L3161-L3226) & `ComputeBodyYawFollowStep` ([`stereix_re_bridge_math.h:535-601`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge_math.h#L535-L601)).
2. **Evidence:** In [re2_framework_log.txt](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/re2_framework_log.txt#L3109-L3154), `[BODY-YAW-DIAG]` initially logs `joints=2` (`residual=32.8deg spineTwist=36.1deg`, spikes up to `residual=-160.1deg spineTwist=-63.9deg`); later in the same log at `00:12:12–00:12:29`, every sample degrades to **`[BODY-YAW-DIAG] residual=3.5deg spineTwist=0.0deg joints=0 rootTurnCap=1`** while `origEye=[2.27,8.65,139.33]` stays frozen and `newEye` shifts `~5–8 cm` from `head` (`head=[4.60,7.35,139.65] -> newEye=[4.56,7.43,139.72]`).
3. **Root cause:** Spine joint transforms (`Spine_0`, `Spine_1`) become invalid/unwritable or zero-twist late in session (`joints=0`), while `residual=-160.1°` indicates root turn rate (`mTfSetRotation` vs game character locomotion root override) fails to follow rapid real-body HMD turns. (Separately, [vrinject.json](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L8,L21) states `rowMajorMatrices: true` vs `aiNotes` `"Column-Major"` — benign while Layer 2 is active, confusing for fallback maintenance).
4. **User-visible symptom:** Camera offsets slightly behind/above character body or torso remains twisted/misaligned from head look direction (Symptom 10).
5. **Proposed correction:** Audit `DiscoverPlayerSkeletonAndMeshes` / `cachedSpine0JointObj` invalidation on actor reload or cutscene return, and log why `joints=0` triggers (`jointObj == null`, `mJointSetRotation` overwritten by animation evaluator, or `residual <= triggerDeg` early-out hiding `cachedSpine0Name`).
6. **Regression risk:** Modifying joint writes during animation poses crash risk if `playerGo` is destroyed between scenes (`SafeRetain` / `IsValid` guard mandatory).
7. **Validation test:** Verify `[BODY-YAW-DIAG]` holds `joints=2` across transitions/reloads and head-yaw turn keeps `|residual| < 15°`.

---

#### Group D — HUD & Diagnostic Separation (Secondary Noise, Not World Image Root Cause)

##### RC-13: `[PRE-UI-RT]` 50% Flapping & `DX12FppViewmodelRenderer` `1824×1872` DSV Self-Observation
1. **Source file & function:** [`DX12GraphicsBackend::SubmitStereoFrame`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp#L1508-L1579), [`Dx12DescriptorTracker::ResolveDescriptorRaw`](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_descriptor_tracker.cpp#L152-L162), `DX12FppViewmodelRenderer`.
2. **Evidence:** `[PRE-UI-RT]` flips `640` `active=1` / `640` `active=0`; `[STEREO-DIAG]` reports `drop=274725 lastDrop=1824x1872 dF=40 rF=40 fl=0x2`.
3. **Root cause:** Alternate synthetic FSR3 FG Presents contain no UI RT clears (`found=0`), toggling `[PRE-UI-RT]` on/off every frame; additionally `DX12FppViewmodelRenderer` allocates an `1824×1872` `DXGI_FORMAT_D32_FLOAT` (`fmt=40`) DSV inside the hooked DX12 device, which `DX12Hook::OMSetRenderTargets` intercepts and discards `274k+` times!
4. **User-visible symptom:** HUD transparency flickering when HUD enabled; zero direct 3D texture degradation from the DSV drop itself, though diagnostic pollution hides true game DSV drops.
5. **Proposed correction:** Exclude STEREIX-owned internal DSV/RTVs (`m_fppViewmodel`, `NexVR_*`) from `Dx12DescriptorTracker` and `DX12UiSurfaceTracker`, and re-test `[PRE-UI-RT]` stability with FSR3 FG off.
6. **Regression risk:** Very low (filtering known mod-owned pointers/resources).
7. **Validation test:** Verify `resolveNotReadableDrops` on `1824×1872 dF=40` drops to `0` and `[PRE-UI-RT]` stops alternating once FG is off.

---

## Non-Destructive Verification Baseline (Current Session)

Ran the existing C++ GoogleTest unit suites (`build/bin/`, zero code changes):
- `test_osr_projection_math.exe`: **5/5 PASSED** (`0 ms`)
- `test_re_bridge_math.exe`: **20/20 PASSED** (`0 ms`)
- `test_dx12_resize_and_queue_capture.exe`: **8/8 PASSED** (`723 ms`)
- `test_vr_session_orchestrator.exe`: **8/8 PASSED** (`0 ms`)

*(Note: All existing unit suites pass mathematically; the defects above live in live runtime interaction, configuration conflicts, OpenXR pacing/depth omission, and unexecuted OSR / bypassed bilateral/anisotropic shader paths not covered by those 4 offline suites.)*

---

## Proposed Repair Sequence (Do Not Implement Until Approved)

Per strict safety rules (**change one rendering variable at a time**, **no speculative memory writes**, **no sharpening-filter cover-ups**, **document every FPS/quality trade-off**):

### Phase A — Clean Config Baseline Isolation (Zero Code Edits Required to Test First)
1. **Step A1 — Disable FSR3 Frame Generation (`config.ini`):** Change `FrameGenerationMode=Off` ([config.ini:48](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L48)).
   - *Expected impact:* Eliminates synthetic odd frames, odd-frame ATW pose corruption, and `[UI-RT-DIAG]` `found=1/0` cycling; drops effective FPS readout from `~70` back to native engine render rate until Phase A3/D frees GPU budget.
2. **Step A2 — Disable Desktop `VSync` (`config.ini`):** Change `VSync=False` ([config.ini:40](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L40)).
   - *Expected impact:* Removes conflict between Borderless display VSync and 72 Hz OpenXR pacing.
3. **Step A3 — Free VRAM Below `80%` Budget (`config.ini`):** Set `TextureQualityOption=MEDIUM` and `ShadowQualityOption=MEDIUM` ([config.ini:33,36](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/config.ini#L33-L36)) *(quality trade-off: slightly lower max mip/shadow cascade res vs eliminating `3700/3300 MB` VRAM thrashing, `45 ms` paging stutters, and `854×480` dynamic resolution collapse)*.
4. **Step A4 — Fix FPP IPD / Convergence (`vrinject.json`):** Set `convergence: 5.0` ([vrinject.json:17](file:///C:/Games/Onimusha%20-%20Way%20of%20the%20Sword/vrinject.json#L17)) so `depthStrength == 1.00×` (removing `25%` hyper-stereo disocclusion widening).

### Phase B — Targeted STEREIX Stabilization Fixes (One Subsystem at a Time)
1. **Step B1 — `DepthLockManager` Hysteresis + DSV Stability:** Require `3–5` consecutive missing frames (while retaining safe barrier-verified handle) before `LOCKED → LOST`, and detect FSR3 FG (`amd_fidelityfx_dx12.dll` FG or 0-draw presents) in `DX12UpscalerObserver`. Verify `stereoOk == 100%` first.
2. **Step B2 — Exclude Self-Owned Resources in Trackers & Unify Calibration Constants:** Filter STEREIX-owned DSVs/RTVs (`1824×1872` `dF=40`) out of `Dx12DescriptorTracker`; extract a single shared calibration builder fixing `osrParams.srgbCorrection` (`!targetIsSrgb`) and `gameTanX` clamp (`> 2.25`).
3. **Step B3 — Shader Fidelity Fix (Validate at 0 Sharpening First):** Disable CAS (`casStrength = 0` or config toggle) during measurement, fix depth filtering (`SampleSmoothBilateralDepth` / depth-aware weights), and replace `SampleLevel(..., 0)` on distorted eye color rays with gradient-correct bicubic/Lanczos or `SampleGrad` sampling; then safely test Tier 3 `DX12OsrReconstructor` once `depth >= 50%` and `vram < 80%`.

### Phase C — Camera, Scene Classifier & Pose Latency
1. **Step C1 — Fix Intermittent 3rd-Person Fallback (`SceneModeClassifier`):** Emit authoritative `STEREIX_SCENE_HINT_GAMEPLAY` from `stereix_re_bridge.cpp` during active `app.CameraManager` gameplay so `cursor=1` mouse glitches never drop FPP into `THEATER_2D`.
2. **Step C2 — Investigate & Fix Body Yaw Spine Loss (`joints=0`):** Diagnose `DiscoverPlayerSkeletonAndMeshes` / `cachedSpine0/1` lifecycle on reloads in `stereix_re_bridge.cpp`.
3. **Step C3 — Reduce `poseAge` from `2.5` to `<= 1.0` Frame:** Align predicted HMD `xrLocateViews` sample directly ahead of RE Engine `UpdateMotion` camera computation with Pose Ledger binding.

### Phase D — Long-Term Architecture Upgrade (REFramework-Informed VR Quality Leap)
1. **Step D1 — Evaluate Native Per-Eye Frustum / Alternating-Eye OSR (`AFR + OSR`):** Instead of forcing a single `102°×131°` mono camera onto `1920×1080`, evaluate RE Engine per-eye alternating asymmetric frustums (`~97°×98°` matching OpenXR `L_tan`/`R_tan` + higher native game res ratio) fed into `osr_stereo.hlsl` (`HistoryColor` + `StillThere` + `NearD`), recovering ~`2×` horizontal detail at `1×` GPU render cost.
2. **Step D2 — Implement OpenXR `XR_KHR_composition_layer_depth`:** Enable `depthSubmission=true` and chain `XrCompositionLayerDepthInfoKHR` so Oculus runtime can perform clean Positional TimeWarp & ASW 2.0 when scenes dip below 72 Hz.

---

## Validation Methodology (After Each Individual Change)
1. **Offline Unit Gates:** Run `test_osr_projection_math.exe`, `test_re_bridge_math.exe`, `test_dx12_resize_and_queue_capture.exe`, `test_vr_session_orchestrator.exe`, plus new regression tests covering `!targetIsSrgb` in `osrParams`, `gameTanX >= 2.2`, and `DepthLockManager` 1-frame dropout hysteresis.
2. **Controlled Runtime Capture (Static Foliage Test + Fast Head-Turn Combat Test):**
   - Measure 60 seconds looking at the forest canopy (reference scene matching [media_1796546588799_c7322443.jpg](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/.user_uploaded/media_1796546588799_c7322443.jpg)), then 60 seconds panning left/right & strafing.
   - Pass criteria per milestone: `stereoOk >= 99%`, `depth >= 1280×720` (`ratio <= 1.5`), `vramUsage < 0.85 * vramBudget`, `poseAge <= 1.5`, `THEATER_2D` unintentional transitions `== 0`, `[BODY-YAW-DIAG] joints == 2`.

---

## Remaining Unknowns
1. **OpenXR `maxImageRectWidth / Height`:** Queried via `xrEnumerateViewConfigurationViews` but discarded by `OpenXRRuntimeManager` (`UNKNOWN`).
2. **Exact In-Game Pre-DLSS Dynamic Render Resolution vs. DSV Dimension:** `854×480` DSV confirms scene raster resolution under DLSS+DRS, though exact per-frame Streamline DLSS render-extent constants (`slSetConstants` payload) are not hooked/logged (`UNKNOWN`).
3. **In-Game Texture Mip Bias:** Exact negative LOD bias applied by RE Engine under DLSS `854×480`→`1920×1080` (`UNKNOWN`).
4. **Full Game GPU Frame Time & Oculus ASW Activation Duty Cycle:** STEREIX measures only its own stereo pass GPU time (`1.09–1.58 ms`); full game DX12 queue frame GPU time and Oculus runtime ASW percentage are `UNKNOWN` without ETW / PresentMon / Oculus Debug Tool HUD capture.
5. **Exact SDR EOTF Curve (`2.2` vs `IEC sRGB`) on `R10G10B10A2_UNORM`:** `OpenColorIOSDRConfig=ForPCMonitor` exact gamma transfer vs Oculus `Format: 29` hardware decode (`UNKNOWN`).
6. **Cause of Mid-Session `joints=2 → joints=0` Transition in `stereix_re_bridge`:** Log confirms transition occurred between startup (`23:51–23:52`) and late session (`00:12`), but exact actor reload/transition event was outside retained log tail (`UNKNOWN` until instrumented).
