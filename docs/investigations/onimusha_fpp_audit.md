# Stereix Engine — Onimusha True First-Person Recovery: Phase 0 Source Audit & Baseline Freeze

> **Status Classification Legend:** `VERIFIED` | `HIGH CONFIDENCE` | `PARTIAL` | `UNAVAILABLE` | `UNKNOWN` | `NOT TESTED`  
> **Phase:** Phase 0 Only (Read-Only Source & Baseline Audit — Zero Production Code Changes)  
> **Date:** 2026-11-29  
> **Target Title:** *Onimusha: Way of the Sword* (`OnimushaWotS.exe`, Capcom RE Engine, DirectX 12, SteamVR/OpenXR)

---

## 1. Baseline & Version Control State (Baseline Freeze)

| Field | Observed Value |
| :--- | :--- |
| **Repository Root** | `c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine` |
| **Current Git Branch** | `main` (tracking `origin/main`) |
| **Current `HEAD` Commit** | `1e0ee855` — `fix(security,engine,launcher): v0.1.122 root-cause security, VR stability & binary hardening` |
| **Latest Git Tag** | `v0.1.119` (tags stop before `v0.1.122` and uncommitted local work) |
| **Working Tree State** | **Dirty (uncommitted local `v0.1.150` working tree on `main`)**: ~50 modified tracked files + untracked `stereix-client/adapters/`, `stereix-client/include/`, `stereix-client/src/vr/`, `stereix-client/src/rendering/dx12/dx12_{command_state_tracker,dred_diagnostics,fpp_viewmodel,gpu_profiler,osr_reconstructor,ui_surface_tracker,upscaler_observer}.*`, `stereix-client/shaders/osr_stereo.hlsl`, `stereix-client/tests/testbed/`, `docs/m0_baseline_v0_1_149.md`, and new unit tests |
| **Application Version (`version.h`)** | `0.1.150` (`NEXVR_ENGINE_VERSION`) in `stereix-client/src/core/version.h` |
| **Launcher Version (`package.json`)** | `0.1.150` in `stereix-client/launcher/package.json` |
| **Update Manifest (`manifest.json`)** | `"engineVersion": "0.1.150"` in `updates/manifest.json` *(stale metadata note: `"date"` says `2026-09-18` and `"changelog"` text still references `v0.1.110`)* |
| **Build Configuration** | Root `CMakeLists.txt` (CMake 3.25+) redirects to `stereix-client/CMakeLists.txt`; MSVC x64 (VS 2022/2026 Build Tools), Windows-only; outputs to root `build/bin/` and `build/bin/proxy/`; FetchContent deps (MinHook, DirectML 1.13.1, ONNX Runtime DirectML 1.16.3, OpenXR SDK 1.0.34, nlohmann/json, ImGui, GoogleTest); Vulkan SDK; Electron/Vite/React/TS launcher |
| **Live Game Binary & Runtime Config** | `C:\Games\Onimusha - Way of the Sword\OnimushaWotS.exe` (`603,245,984` bytes), `vrinject.dll` (`1,975,712` bytes), `vr-inject-cli.exe` (`182,176` bytes), `dxgi.dll` (`34,208` bytes), `sl.interposer.dll` + `sl.dlss*.dll`, `amd_fidelityfx_dx12.dll`, `D3D12\D3D12Core.dll` |
| **Live Log Evidence (`v0.1.150`)** | `C:\Games\Onimusha - Way of the Sword\vrinject.log` (`436,710` bytes, `03:54:24`–`03:56:40`, `8640+` frames) & `%APPDATA%\Stereix Engine\logs\latest_session.log` (`870,945` bytes) via `SteamVR/OpenXR : null` (`v2.18.4`, `1812x2016`) — **no physical HMD attached (`NOT TESTED` on physical HMD)** |

### Rollback / Baseline Preservation Note
- Because `HEAD` (`1e0ee855`) is at `v0.1.122` and all `v0.1.123`–`v0.1.150` work currently lives as uncommitted changes in the `main` working tree, **do not run `git reset`/`git checkout --`** on `main`.
- Before Stage A code edits begin, create a clean snapshot branch/commit from the current `v0.1.150` working state (with user confirmation) so all edits remain isolated and trivially reversible back to `v0.1.150`.

---

## 2. Onimusha Configuration & Deployment Logic Audit

### Active Profile & Runtime Config
- **Repo profile:** `stereix-client/profiles/custom_1794136173946_onimushawots.json`
  - `"name": "OnimushaWotS"`, `"engine": "Generic"`, `"api": "DX12"`, `"reverseZ": true`, `"rowMajorMatrices": false`, `"matrixPrecision": "Float32"`, `"srgbCorrection": true`, `"depthSubmission": false`, `"enableLayer2Adapter": false`, `"convergence": 3.2`, `"ipd": 0.064`.
- **Live game config (`C:\Games\Onimusha - Way of the Sword\vrinject.json`):**
  - `"id": "custom_1795688485854"`, `"engine": "Generic"`, `"api": "DX12"`, `"reverseZ": true`, `"rowMajorMatrices": false`, `"depthSubmission": false`, `"stereoModePreference": "Auto"`, `"targetRefreshHz": 72`, `"seatedMode": true`, `"enableLayer2Adapter": false`.
  - Despite `"engine": "Generic"` in JSON, `EngineDetector::Detect()` (`stereix-client/src/core/engine_detector.cpp:66, 126-140`) explicitly ignores `"generic"`/`"auto"` and detects `Capcom RE Engine (ReverseZ=1 RowMaj=0)` from `re_chunk_000.pak`, `shader.cache2`, and `piplinelist.bin`.
- **Live game graphics settings (`C:\Games\Onimusha - Way of the Sword\config.ini`):**
  - `[Graphics]`: `NormalWindowResolution=(1280,768)`, `WindowMode=Borderless`, `UpscaleTypeOption=DLSS`, `UpscaleModeOption=UltraPerformance`.
  - `[Graphics/DLSS_FG]`: `FrameGenerationMode=On` (`sl.dlss_g.dll` exists on disk, though `DX12UpscalerObserver` logged `DLSS-G=0` at `03:54:32.799`).
  - `[Render]`: `Capability=DirectX12`, `AllowMeshShader=Enable`, `ParallelBuildCommandList=Enable`, `ParallelBuildProcessorCount=8`, `UseComputeQueuePairing=Enable`, `UsingIndepentRenderWorker=Enable`.

### Conditions Enabling / Disabling the RE Engine Layer 2 Adapter
1. **Default Off Everywhere (`BUG-06` synced):** `config_manager.h:73` (`enableLayer2Adapter = false`), `config_manager.cpp:181`, `configManager.ts:30`, `utils.ts:107`, `types/index.ts:62`, `schema.json:107`, and `custom_1794136173946_onimushawots.json:16` all enforce `enableLayer2Adapter: false` (`regression-static.spec.ts:625-649`).
2. **Deployment Gate (`stereix-client/launcher/electron/injectionManager.ts:987-1078`):**
   - `const allowReEngineLayer2 = activeConfig.enableLayer2Adapter === true;` (`line 1001`).
   - Only when `allowReEngineLayer2` is `true` AND the target directory contains `re_chunk_000.pak`, `shader.cache2`, or `piplinelist.bin` does the launcher copy `adapters/reengine/stereix_re_bridge.dll` -> `reframework/plugins/stereix_re_bridge.dll` and `adapters/reengine/dinput8.dll` -> `<gameDir>/dinput8.dll`.
   - When `false`, `cleanReEngineLayer2Artifacts()` actively deletes owned/matched `dinput8.dll` / `stereix_re_bridge.dll` / `re2_fw_config.txt` artifacts (`line 1068`), explicitly citing `OnimushaWotS tdb_ver=82` anti-tamper GPU MMU faults and VEH conflicts (`line 1000`).
3. **Runtime Shared-Memory Bridge (`stereix-client/src/vr/vr_session_orchestrator.cpp:218-224` & `external_adapter_bridge.*`):**
   - `VrSessionOrchestrator` polls `m_externalBridge.TryProbeExternalPlugin()` every 30 frames for `Local\StereixLayer2AdapterBridge_v1` (never creating it itself).
   - Inside `stereix-client/adapters/reengine/stereix_re_bridge.cpp:943-1057`, `TryResolveSdk()` requires all 5 camera/collision types: `app.CameraManager`, `app.cInGameCameraOperator`, `app.GameCameraController`, `ace.cCameraParam`, `app.mcCam_CameraCollision` plus methods (`get__InGameCameraOperator`, `get__GameCamera`, `get_CurrentParam`, `get/set_EyePos`, `get/set_LookAtPos`, `get/set_FOV`, `update`).
   - Prior M0 evidence (`docs/m0_baseline_v0_1_149.md:57-58`) confirms that when Layer 2 was previously tested in `v0.1.149`, `TryResolveSdk()` failed silently (no TDB camera/collision resolution), `re2_framework_log.txt` recorded `Failed to get type info: unknown exception`, and DX12 suffered `DXGI_ERROR_DEVICE_REMOVED (0x887A0006)` alongside REFramework `[PointerHook]` rehooks.

---

## 3. End-to-End Trace of Current Pipelines

### 3.1 F4 & F5 Input Paths (`stereix-client/src/vr/vr_session_orchestrator.cpp`)
- **Edge-triggered keyboard polling (and ImGui menu buttons in `overlay_manager.cpp:659, 665`):**
  - `F5` (`VK_F5` in `VrSessionOrchestrator::UpdateFrame`, `lines 204-208`) -> `CycleFirstPersonCamera()` (`lines 429-443`): lazily constructs and registers `DataSpaceCameraAdapter`, cycles `m_preset` (`OffThirdPerson -> CloseOverShoulder (+1.35m) -> EyeLevelFirstPerson (+2.10m) -> WideFirstPerson (+2.65m) -> OffThirdPerson`), and unconditionally logs `DataSpaceCameraAdapter: First-Person VR Camera cycled to <Preset> [F5] (addr=<ptr> rw=<0|1>)` (`data_space_camera_adapter.cpp:716-717`) — **even when `addr == 0x0` and `rw == 0`**. Afterward, `FrameCoordinator` (`frame_coordinator.cpp:741-744`) calls `PageScanner::RequestRescan()` if `!m_deltaTracker.GetLockedViewAddress()`.
  - `F4` (`VK_F4`, `lines 211-215`) -> `ToggleFppViewmodel()` (`lines 445-449`): flips `m_fppViewmodelEnabled` and logs `ENABLED`/`DISABLED [F4]` with **no capability or lock check**.

### 3.2 Camera Discovery -> Validation -> Attachment -> Override Pipeline

There are **four decoupled camera paths** running simultaneously with inconsistent synchronization:

1. **Path 1 (Vulkan / DX11 `CandidateCollector` -> `CameraLockManager` -> `StereoCameraGenerator`):**
   - `vulkan_camera_extractor.cpp:131` (and DX11 `CandidateCollector::OnConstantBufferUpdate`) -> `CameraClassifier::TryCreateCandidate()` (`camera_classifier.cpp:91-150`) -> `CandidateCollector::SubmitCandidate()` -> `FrameCoordinator::OnPresentBegin()` (`frame_coordinator.cpp:196-306`) -> `CameraValidator::ValidateCandidate()` (`c.temporalScore = 0.5f` hardcoded in `frame_coordinator.cpp:199`) -> `CameraRankingEngine::RankCandidates()` -> `CameraLockManager::Update()` -> `CameraSnapshot` (`camValid`, `conf`, `projection`, `view`).
   - **Critical defect:** Only this path (plus `CameraDeltaTracker`) populates `CameraLockManager::m_snapshot` (`camValid`) and `SceneClassifierInputs::hasValidCameraLock`. Because `CameraClassifier::IsPerspectiveProjection` never checks `m00 != 0` or `m11 != 0`, SteamVR/Vulkan interop `vkQueueSubmit` buffers (`id=5176589728`, `m00=+0.0000`) falsely locked `CameraLockManager` at `camValid=1, conf=0.68, hasView=0, gameProj=(m00=0.000,m11=0.000)` (`vrinject.log:119-138, 186, 1507`).
2. **Path 2 (CPU RAM `PageScanner` -> `CameraDeltaTracker` -> `DataSpaceCameraAdapter`):**
   - `PageScanner::ScanDynamicHeaps()` -> `CameraDeltaTracker::PollAndTrackCandidates()` (`FrameCoordinator::OnPresentBegin`) -> `GetLockedCamera()` -> updates `CameraLockManager` AND calls `VrSessionOrchestrator::UpdateLockedCameraMemory(...)` (`frame_coordinator.cpp:312-319`) -> `DataSpaceCameraAdapter::OnFrameUpdateImpl()` (`data_space_camera_adapter.cpp:795-1026`).
   - **Write gating:** In `VrSessionOrchestrator::UpdateFrame()` (`lines 258-267`), `DataSpaceCameraAdapter` only receives `requestFirstPerson != 0` when `allowFppWrite = (manualOverride != FORCE_THEATER && mergedScene.hasValidCameraLock && depthAvailableAndSafe)`.
3. **Path 3 (GPU DX12 CBV `DX12Hook` -> `UniversalScanner`):**
   - `hkMap` (`dx12_hook.cpp:153-167`) & `hkUnmap` (`lines 180-192`) & `hkSetGraphicsRootConstantBufferView` (`lines 194-227`) -> `UniversalScanner::ProcessConstantBuffer()` / `RecordBoundConstantBuffer()` -> flushed in `hkExecuteCommandListsInternal` (`line 604`: `ProcessPendingBoundConstantBuffers()`).
   - **Orchestration asymmetry (`vr_session_orchestrator.cpp:326-356`):** `UniversalScanner::SetFppOverride(fppRequested, ...)` runs **independently** of `allowFppWrite` (`hasValidCameraLock` & `depthAvailableAndSafe`), and `UniversalScanner` **never feeds back into `CameraLockManager` (`CameraSnapshot`)**.
4. **Path 4 (Layer 2 External Bridge `Local\StereixLayer2AdapterBridge_v1`):**
   - Inactive on Onimusha (`enableLayer2Adapter: false`).

### 3.3 Viewmodel Rendering Pipeline (`F4`)
- `DX12GraphicsBackend::SubmitStereoFrame()` -> `renderCustomViewmodel = (m_menuModeWeight < 0.50f && vrOrch && vrOrch->ShouldRenderCustomFppViewmodel())` (`dx12_graphics_backend.cpp:568`).
- `VrSessionOrchestrator::ShouldRenderCustomFppViewmodel()` (`vr_session_orchestrator.cpp:451-459`) returns `true` whenever:
  1. `m_fppViewmodelEnabled == true`
  2. `GetFirstPersonPreset() != OffThirdPerson`
  3. NOT `(m_externalBridge.IsPluginConnected() && m_telemetry.inGame6DofActive)`
  4. `(m_activeAdapterCaps & STEREIX_CAP_SKELETON_JOINT_WRITE) == 0`
  5. `activeSceneMode != SceneDisplayMode::THEATER_2D`
- When `true`, `DX12StereoRenderer::RenderStereo()` calls `DX12FppViewmodelRenderer::Render()` (`dx12_fpp_viewmodel.cpp:364-473`), drawing low-poly box primitives (`AppendOrientedBox`, `108` left / `204` right tris) directly onto `leftEye` and `rightEye` RTVs using a local private DSV (`m_depthStencil`), completely ignorant of whether an in-game camera override actually applied (`inGame6DofActive == false`) or whether the scene is a death screen / menu / transition where `m_menuModeWeight < 0.50f`.

---

## 4. Verification Against Supplied v0.1.150 Root Cause Report

### Confirmed Claims (with Exact Evidence)
1. **RE Engine Layer 2 Adapter is disabled and incompatible as-is (`VERIFIED`):** `enableLayer2Adapter: false` everywhere; `stereix_re_bridge.cpp:952-973` hardcodes MHWilds/DD2 TDB symbols (`app.CameraManager`, `app.cInGameCameraOperator`, `app.GameCameraController`, `ace.cCameraParam`, `app.mcCam_CameraCollision`); `OnimushaWotS.exe` logged `native=0` and unavailable third-person occlusion (`vrinject.log:546-547`).
2. **`UniversalScanner` never locked or modified any DX12 CBV (`VERIFIED`):** Zero `[FPV] Active gameplay camera candidate detected` or `[FPV] Camera transform override enabled` lines in `vrinject.log`; upload tracking rejects buffers `> 65536` bytes (`dx12_hook.cpp:144`), erases entries on `hkUnmap` while filtering `> 16384` bytes (`line 183`), lacks hooks on `SetGraphicsRootDescriptorTable`, `CopyBufferRegion`, and `ExecuteBundle`, misses buffers persistently mapped before `DX12Hook::Initialize()`, and enforces same-slice projection (`bestProjOff >= 0`) or `motionMatches >= 3` (`universal_scanner.cpp:626-627`).
3. **`PageScanner` prematurely terminates and `CameraDeltaTracker` never locks (`VERIFIED`):** Every one of all 9 sweeps in `vrinject.log` (`lines 162, 231, 335, 647, 711, 967, 1149, 1187, 1467`) exited immediately at `movedViewCandidates == 512` (`544 View, 64 Projection`) after only `1,739–2,608 MB`, never reaching high 64-bit heaps. Only one transient origin false positive (`000000017AD49E50`, `t=(0.00,0.00,0.00)`) locked and was evicted 1.25s later (`lines 485, 497`), with `DataSpaceCameraAdapter` staying at `addr=0000000000000000 rw=0`.
4. **`F4` synthetic viewmodel draws over third-person & death screens without real FPP (`VERIFIED`):** `ShouldRenderCustomFppViewmodel()` lacks any check for `inGame6DofActive`, attached camera, projection validity, third-person occlusion, or profile opt-in, directly producing `media_1795968937006_ec359b62.jpg`.
5. **Degenerate `m00=0` Vulkan probes corrupt `camValid=1` (`VERIFIED`):** `CameraClassifier::IsPerspectiveProjection()` (`camera_classifier.cpp:14-49`) never validates nonzero `m00`/`m11`, allowing `VulkanCameraExtractor` (`m00=+0.0000`) to hold `CameraLockManager` at `camValid=1, conf=0.68, hasView=0, gameProj=(m00=0,m11=0)` for 8,640+ frames.

### Contradictions & Newly Discovered Root Causes (Missed or Understated by Initial Report)
1. **CONTRADICTION — `BUG-14` vs. Uncommitted `v0.1.150` `ID3D12Resource::Map`/`Unmap` Hooks:**
   - `docs/project_memory.md` (`BUG-14`, line 35; `BUG-12`, line 142) explicitly forbids hooking `ID3D12Resource::Map`/`Unmap` in universal mode due to worker-thread contention and `0x887A0006` / `DXGI_ERROR_INVALID_CALL` device removals.
   - Yet `dx12_hook.cpp:1204-1215` in the `v0.1.150` working tree **unconditionally hooks `Map` (`vtable[8]`), `Unmap` (`vtable[9]`), and `SetGraphicsRootConstantBufferView` (`vtable[38]`)**, and `vrinject.log:26-42` confirms all 17 `D3D12Core.dll` Agility SDK hooks installed cleanly.
   - Thus `UniversalScanner` did **not** fail due to hook creation failure — and naively broadening `Map`/`Unmap` capture under Onimusha's `ParallelBuildCommandList=Enable` (8 worker threads) risks reproducing the `BUG-14` / `0x887A0006` instability.
2. **NEW ROOT CAUSE IN `CameraDeltaTracker` (`camera_delta_tracker.cpp:120-125`) — Sweep Refresh Deadlock on `size == 608`:**
   - `CameraDeltaTracker::PollAndTrackCandidates()` only clears and reloads `m_candidates` when `dynamicCands.size() != m_lastSyncedScanSize` (`line 120`).
   - Because every `PageScanner` sweep hits the exact cap (`544 View + 64 Proj = 608`), `dynamicCands.size()` stays `608` across Sweeps `2..9`. **Pressing `F5` (`RequestRescan`) re-runs `PageScanner`, but `CameraDeltaTracker` ignores the new sweep candidates** and keeps polling stale startup addresses while `idlePollCount >= 3` cools them down (`nextPollFrame = m_trackerFrame + 8`), explaining `[CAM-TRACK-DIAG] ... views=511 best=0000000000000000 score=-1.00 energy=9.61` (`vrinject.log:1327`).
3. **NEW DETAIL IN `PageScanner` (`page_scanner.cpp:397`) — Read-Only & Executable Page Pollution:**
   - `isReadable` includes `PAGE_READONLY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE`. The first `512` view slots in low memory (`0x0..~2.5 GB`) fill with non-writable UI/code/constant tables before reaching writable gameplay heap objects.
4. **CLARIFICATION ON `428x240` DEPTH SELECTION (`depth_validator.cpp` & `config.ini`):**
   - `428x240` was **not** a bug in `DepthValidator` ignoring a threshold — `DepthValidator::Validate()` (`depth_validator.cpp:36-44`) was intentionally lowered in `v0.1.127` to accept aspect-matched depth down to `20%` (`>= 384x216`), matching Onimusha's `config.ini` (`NormalWindowResolution=(1280,768)` / `720p` + `UpscaleTypeOption=DLSS`, `UpscaleModeOption=UltraPerformance` = `1/3` resolution = `428x240`).
   - However, once the swapchain resized to `1920x1080` (`vrinject.log:301`), `428x240` became `22.2%` of swapchain size (`score = 0.55f`) and still locked while `[STEREO-DIAG]` alternated `depthValid=0, barrier=NotTracked` and `osrExec=0`/`1`.
5. **UNCONFIRMED HYPOTHESES (`UNKNOWN` / Deferred to Stage B–D Verification):**
   - Exact RE Engine DX12 CBV binding pattern (`SetGraphicsRootDescriptorTable` vs `CopyBufferRegion` vs `> 64 KB` upload ring vs inline root constants) used for *Onimusha*'s main camera pass.
   - Whether Onimusha's `.ecode` binary (`tdb_ver=82`) even permits safe external/in-process TDB inspection (`dinput8.dll` crash root cause in `v0.1.149`: anti-tamper GPU MMU fault vs REFramework DX12 `[PointerHook]` + `vrinject.dll` MinHook detour collision).
   - Whether modifying a DX12 CBV or RAM matrix alone persists past Onimusha's per-frame camera controller/culling pass (`DataSpaceCameraAdapter::GetNonPersistingWriteStreak()` was never exercised because no address ever locked).

---

## 5. Dependency Map

```text
User / SteamVR
  ├─ [F4] ──► VrSessionOrchestrator::ToggleFppViewmodel()
  │             └─ ShouldRenderCustomFppViewmodel() [MISSING camera/lock/occlusion/menu gates!]
  │                   └─ DX12GraphicsBackend -> DX12StereoRenderer -> DX12FppViewmodelRenderer (box overlay on Eye RTVs)
  │
  ├─ [F5] ──► VrSessionOrchestrator::CycleFirstPersonCamera()
  │             ├─ DataSpaceCameraAdapter::CycleFirstPersonPreset() [logs preset even when addr=0, rw=0]
  │             └─ PageScanner::RequestRescan() (when DeltaTracker unlocked)
  │
  ├─ CPU Path: PageScanner (aborts @ 544 View in ~2.5 GB, includes PAGE_READONLY)
  │             └─► CameraDeltaTracker (size==608 blocks reload; idle cooldown -> score=-1.00)
  │                   ├─► CameraLockManager (optional override if locked)
  │                   └─► VrSessionOrchestrator::UpdateLockedCameraMemory -> DataSpaceCameraAdapter (NEVER LOCKED)
  │
  ├─ GPU Path: DX12Hook (Map/Unmap/RootCBV only; <=64KB upload ceiling; no DescriptorTable/CopyBufferRegion)
  │             └─► UniversalScanner (bypassed allowFppWrite check; no feed to CameraSnapshot; ZERO LOCKS)
  │
  ├─ Vulkan/DX11 Path: VulkanCameraExtractor -> CameraClassifier (misses m00==0 check!) -> CandidateCollector
  │             └─► CameraLockManager -> CameraSnapshot (FALSE camValid=1 conf=0.68 hasView=0 gameProj=0)
  │                   └─► CompatibilityScorer + StereoCameraGenerator (corrupted projection/camValid state)
  │
  └─ Layer 2 Path: injectionManager.ts (enableLayer2Adapter=false; cleans dinput8/stereix_re_bridge)
                └─► ExternalAdapterBridge (Local\StereixLayer2AdapterBridge_v1) [INACTIVE]
```

---

## 6. Regression Risks & Existing Guardrails

| Risk Area | Guardrail / Invariant to Preserve |
| :--- | :--- |
| **DX12 Device Removal (`0x887A0006` / `0x887A0005`)** | `BUG-12` / `BUG-14`: Never retain raw `ID3D12Resource*` pointers across `Release()`/`ResizeBuffers`, never synchronize heavy locks across 8 parallel command-list threads, and bound per-frame work (< 11.1 ms frame budget). |
| **Multi-Game Cross-Title Regressions** | Keep all Layer 1 discovery generic (`BUG-18` / `QUAL-04`), keep `enableLayer2Adapter: false` until verified, keep `Onimusha` experimental overrides behind explicit opt-in gates, and protect DX11 (*Sekiro*), Vulkan (*No Man's Sky*), and UE4/DX12 (*FF7 Rebirth*, *Hogwarts Legacy*). |
| **Launcher / CI Coupling & Static Checks** | `check_coupling.ps1` (`FrameCoordinator` degree <= 50), `regression-static.spec.ts` (syncs `enableLayer2Adapter` across `config_manager.*` & TS), and CTest auto-registration (`Testing.cmake`). |
| **Shader & Asset Integrity** | Keep `updates/manifest.json` + `package.json` + `version.h` aligned when releasing, and re-run `npm run sync:assets` before packaging (`BUG-19`/`BUG-20`). |

---

## 7. Prioritized Implementation Proposal & Test Matrix

| Stage | Scope | Target Files | Required Verification |
| :--- | :--- | :--- | :--- |
| **Stage A — Safety & Honest State** *(Recommended First)* | 1. Gate `F4` (`ShouldRenderCustomFppViewmodel`) on attached/valid camera + verified stereo + active override + non-menu/death scene + explicit profile opt-in (disable synthetic arms cleanly for Onimusha when third-person body is visible).<br>2. Separate requested `F5` preset from effective `FppCameraState` (`NO_CAMERA_BACKEND`, `SCANNING`, `CANDIDATE_FOUND`, `CANDIDATE_VALIDATING`, `CAMERA_ATTACHED`, `OVERRIDE_ACTIVE`, `OVERRIDE_FAILED`), blocking writes & false active logs without a locked backend. | `vr_session_orchestrator.{h,cpp}`, `data_space_camera_adapter.{h,cpp}`, `dx12_graphics_backend.cpp`, `overlay_manager.cpp`, `config_manager.{h,cpp}`, `custom_1794136173946_onimushawots.json` | Unit tests for `F4` & `F5` gating with no backend, invalid cam, theater/menu mode; static regression check. |
| **Stage B — Discovery (`UniversalScanner` + `PageScanner`/`DeltaTracker`)** | 1. Fix `PageScanner` sweep coverage (incremental cursor across full 64-bit address space, writable-first filtering, sweep generation counter so `CameraDeltaTracker` always refreshes instead of comparing `size != 608`, eviction of cooled-down/static candidates).<br>2. Harden `UniversalScanner` + DX12 discovery (safe VA range registry without retaining dangling COM pointers or triggering `BUG-14` contention, bounded budgets, evaluation of `SetGraphicsRootDescriptorTable` / `CopyBufferRegion` / `ExecuteBundle` + large upload ring suballocation, read-only validation first, verified write/persistence). | `page_scanner.{h,cpp}`, `camera_delta_tracker.{h,cpp}`, `dx12_hook.{h,cpp}`, `universal_scanner.{h,cpp}`, `data_space_camera_adapter.cpp` | Unit tests for multi-batch scan cursor, sweep generation refresh, static-origin eviction, large upload-ring VA suballocation, descriptor-table/copy-buffer tracking, false-CBV rejection, DX12 stress/resize tests. |
| **Stage C — Camera & Depth Diagnostic Integrity** | 1. Reject `m00 == 0` / `m11 == 0` / invalid-determinant matrices in `CameraClassifier::IsPerspectiveProjection` / `CandidateCollector` so Vulkan probes cannot synthesize `camValid=1 conf=0.68`.<br>2. Separate `depthValid` vs `depthSuitable` vs swapchain-aspect/scale telemetry in `DepthValidator` / `DepthLockManager` / `DX12GraphicsBackend` (distinguish DRS vs DLSS UltraPerformance vs `428x240` mismatch on `1920x1080`, diagnose `NotTracked` frame drops). | `camera_classifier.cpp`, `camera_validator.cpp`, `depth_validator.{h,cpp}`, `depth_lock_manager.cpp`, `dx12_graphics_backend.cpp` | Unit tests for `m00=0` probe rejection, depth suitability vs validity classification, resized/low-res/stale depth handling. |
| **Stage D — RE Engine Adapter Investigation** | Diagnostic-only TDB capability probe & crash/MMU isolation audit for `OnimushaWotS.exe` (`tdb_ver=82`) vs alternative non-REFramework hooking if `.ecode` blocks `dinput8.dll`. Keep `enableLayer2Adapter: false` until proven safe. | `stereix_re_bridge.cpp`, `external_adapter_bridge.{h,cpp}`, diagnostic tests, `docs/investigations/onimusha_re_engine_adapter.md` | Adapter handshake/missing-type fault-isolation tests + controlled diagnostic-only attach log. |
| **Stage E — True First-Person Integration** *(Blocked until Stages B–D pass)* | Third-person protagonist occlusion / head-torso hiding and native weapon/arm alignment (only if safe verified runtime control exists), followed by non-HMD (`PARTIAL`) and physical HMD (`VERIFIED`) validation. | Contingent on Stage D findings | Live gameplay, combat, cutscene, and death-transition verification; zero obstruction. |
