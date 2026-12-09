# STEREIX VR Phased Implementation Roadmap

**Sequencing Rule:** Each phase isolates a single coherent layer of defects and establishes deterministic telemetry before the next phase modifies downstream rendering or gameplay behavior. **No implementation begins until explicit approval.**

---

## PHASE 1 — Camera Stability, Layer 2 Authority & Pose-Locked OpenXR Framing

### 1. Root Causes Addressed
* **RC-2:** Blind RAM `CameraDeltaTracker` overriding Layer 2 `stereix_re_bridge` camera (`camValid=0` in 73.9% of samples, 31 evictions, fake `90°` projection).
* **RC-3 (Partial):** Pose mismatch (`Present`-time `LocateViews` submitted vs `UpdateMotion` camera pose), `SubmitStereoFrame` executing before `PoseRig::PublishFrame`, and missing disk timing telemetry.
* **RC-9:** Menu laser pointer trailing by 1 frame and spawning behind viewer (`{0.24, -0.34, -0.22}`) on hand tracking gaps.

### 2. Required Source Files
* [stereix-client/src/vr/external_adapter_bridge.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/external_adapter_bridge.h) & `external_adapter_bridge.cpp`
* [stereix-client/src/vr/vr_pose_rig.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/vr_pose_rig.cpp)
* [stereix-client/src/core/frame_coordinator.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp)
* [stereix-client/src/openxr/openxr_frame_submitter.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp)
* [stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp)
* [stereix-client/adapters/reengine/stereix_re_bridge.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp)

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `include/Camera/ImagePoseLedger.hpp` (`L11-L64` record/submit pose pairing) and `src/Runtimes/OpenXRFrameLoop.cpp` (`L2975` submitting exact rendered pose).
* **Project B (All Rights Reserved — clean-room architectural insight only):** `code/bridge/session.h` (`L68-L105` `rendered[2]` cached pose invariant) and `code/vr/core/xr/pacing_policy.h` (multi-stage CPU/GPU/XR latency logging).

### 4. Proposed Modifications
1. **Publish Layer 2 Camera Matrices Over ABI:** Extend `StereixAdapterFrameOutput` with exact RE Engine `viewMatrix[16]`, `projMatrix[16]`, `nearPlane`, `farPlane`, `verticalFovDeg`, `renderedPoseId`, and `cameraValid` written inside `stereix_re_bridge.cpp`.
2. **Bypass RAM Scanner When Layer 2 Active:** In `FrameCoordinator::OnPresentBegin`, when `vrOrch->IsExternalPluginConnected()` provides valid `StereixAdapterFrameOutput`, populate `CameraSnapshot` directly from Layer 2, enforce `CameraLockManager` locked (`confidence = 100%`), and pause `PageScanner`/`CameraDeltaTracker`.
3. **Order `LocateHandPoses` + `PoseRig::PublishFrame` BEFORE `SubmitStereoFrame`:** Move lines `660-700` of `frame_coordinator.cpp` ahead of `SubmitStereoFrame` (`L626`) or into `BeginAndAcquireDX12`.
4. **Pose Ledger Pairing (`poseId`):** Tag each `StereixAdapterFrameInput` with monotonic `poseId` + OpenXR `XrPosef[2]`/`XrFovf[2]`. When `ReleaseAndEndDX12` submits to `xrEndFrame`, look up `renderedPoseId` so ATW sees the exact pose that rendered the frame.
5. **Fix Laser Beam Origin:** Replace `{0.24f, -0.34f, -0.22f}` rear hip fallback (`dx12_graphics_backend.cpp:L1223`) with fade-out or last valid forward vector when `!vrRightHandTracked`, and transform `hands[1].aimPose` and `calHeadPose` from the identical `poseId`.
6. **Disk Telemetry Logging:** Emit periodic `[PERF-DIAG]` lines (`cpuMs`, `gpuStereoMs`, `xrWaitMs`, `droppedFrames`, `poseAgeMs`, `predictedPeriodNs`) and `[CAM-DIAG]`/`[OXR-DIAG]` at higher cadence (`1/60` frames or configurable).

### 5. Dependencies
* None (foundational phase; requires `v0.1.169` baseline intact).

### 6. Risks
* Thread synchronization race if `stereix_re_bridge` consumes `poseId` on game thread while DX12 Present reads back `renderedPoseId` on render thread (mitigate with ring buffer of 8 pose entries keyed by `poseId`).
* Breaking Layer 1 universal games if `IsExternalPluginConnected()` is not cleanly isolated (preserve `DX11`/`DX12`/`Vulkan` Layer 1 fallback path untouched).

### 7. Validation Procedure
* Run Stationary (`T0+0..10s`), Slow/Medium/Fast Head Turn (`T0+10..32s`), and Pointer Beam UI tests on physical Meta Quest 2 using `docs/research/stereix_vr_validation_matrix.md` Tests 1–4.

### 8. Pass / Fail Criteria
* **PASS:** `0` `[CAM-LOCK-EVICT]` events during gameplay; `camValid=1` on `>=99%` of `[STEREO-DIAG]` samples; `poseAgeMs` jitter `<1 frame`; menu pointer beam visually originates from the right Quest 2 controller tip without jumping behind the user; `[PERF-DIAG]` logs valid CPU/GPU/XR timings.
* **FAIL:** Any `[CAM-LOCK-EVICT]` fallback, stale laser behind head, or ATW swim during stationary/slow turns.

---

## PHASE 2 — Real Stereo Depth Perception (Alternating-Eye OSR + `XR_KHR_composition_layer_depth`)

### 1. Root Causes Addressed
* **RC-1:** Bypassed OSR (`osrExec=0`), single-view 6-tap coarse depth warp, dead `SampleSmoothBilateralDepth`, `ComputeEffectiveGameTan` 2× angular magnification stretch ("objects too close / flat screen glued to eyes").
* **RC-3 (Depth Part):** Missing `XrCompositionLayerDepthInfoKHR` preventing Quest Link PTW/SpaceWarp.

### 2. Required Source Files
* [stereix-client/adapters/reengine/stereix_re_bridge.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp) & `stereix_re_bridge_math.h`
* [stereix-client/src/rendering/dx12/dx12_osr_reconstructor.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_osr_reconstructor.h) & `dx12_osr_reconstructor.cpp`
* [stereix-client/shaders/osr_stereo.hlsl](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/osr_stereo.hlsl)
* [stereix-client/shaders/stereo_reprojection.hlsl](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/stereo_reprojection.hlsl) (Layer 1 fallback hardening)
* [stereix-client/src/openxr/openxr_swapchain_manager.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_swapchain_manager.cpp) & `openxr_frame_submitter.cpp`
* [stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp)

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `src/Render/Osr.cpp:L30-L301` (`Clear`/`NearD` 4×4 halo guard, `Splat` 2×2 InterlockedMax with jitter subtraction, `Resolve` + `StillThere` moving-hand/body filter, `Inpaint` 384px background mirror), `include/Runtimes/AsymmetricProjection.hpp` (matching engine frustum to OpenXR `XrFovf`), and `src/Runtimes/OpenXRFrameLoop.cpp:L2696-L2703` (`XR_KHR_composition_layer_depth`).
* **Project B (All Rights Reserved — concept only):** `code/bridge/shaders/eye_chain.hlsl:L22-L43` (camera-relative unprojection precision invariant).

### 4. Proposed Modifications
1. **Alternating-Eye View Injection in `stereix_re_bridge.cpp`:** On frame `K`, shift camera world position along camera right vector by `((K & 1) ? +0.5f : -0.5f) * ipd` and build asymmetric projection matching the union (or eye-specific) OpenXR lens tangents; report exact `drawnEyeIndex` and camera basis (`pos, right, up, fwd, tanL/R/D/U, near, far`) in `StereixAdapterFrameOutput`.
2. **Clean-Room 4-Pass OSR Upgrade (`osr_stereo.hlsl` + `dx12_osr_reconstructor.cpp`):** Remove the `depthWidth*2 >= colW` lock-out when Layer 2 supplies real alternating eyes; pass `source` (drawn eye) and `dest` (made eye) full camera bases + `HistoryColor`/`HistoryDepth`; implement 4×4 `NearD` edge halo rejection, `StillThere` temporal verification (`flags.w = 1.0m` near drop for arms/sword), and 384 px background mirror inpaint.
3. **Fix Layer 1 FOV Scale (`stereo_reprojection.hlsl`):** Fix `ComputeEffectiveGameTan` (`L419-L420`) so 16:9 game FOV maps orthoscopically without 2× zoom-in distortion, and connect `SampleSmoothBilateralDepth` (`L433`) for Layer 1 fallback.
4. **OpenXR Depth Layer Submission:** Allocate per-eye depth swapchains (`DXGI_FORMAT_D32_FLOAT` / runtime-supported) when `XR_KHR_composition_layer_depth` is enabled, copy/write resolved depth per eye, and chain `XrCompositionLayerDepthInfoKHR` with true `nearZ` / `farZ` in `ReleaseAndEndDX12`.

### 5. Dependencies
* Phase 1 (`poseId` pairing & Layer 2 camera matrix export) MUST be complete first so OSR knows the exact camera pose of frame `K` and `K-1`.

### 6. Risks
* In-game TAA / DLSS temporal history blending across alternating left/right eye frames (addressed systematically in Phase 3; validate initially with TAA/DLSS off or low).
* OpenXR depth-format negotiation differences across Quest Link vs Virtual Desktop vs SteamVR (follow Project A / STEREIX swapchain format enumeration + `quadLayer`-style graceful fallback if a runtime rejects depth chaining).

### 7. Validation Procedure
* Physical Quest 2 Tests 1, 5, 6, 7, 9 (`Near/far object inspection`, `Sword/enemy depth`), comparing OSR `drawnEye` vs `madeEye` parity and stereo disparity at 0.5 m, 2 m, and 10 m.

### 8. Pass / Fail Criteria
* **PASS:** `osrExec=1` active on `>=98%` of FPP gameplay frames; measurable binocular disparity between Left/Right eye buffers matches physical IPD (`0.068m` on logged HMD); near objects (katana/barrel) sit at true scale instead of pasted to face; zero doubled foreground hands/weapons in `StillThere` mode.
* **FAIL:** `osrExec=0`, flat duplicated image, persistent doubled ghost silhouettes on moving arms/katana, or `xrEndFrame` rejection.

---

## PHASE 3 — Visual Quality, Anti-Aliasing & Edge Artifact Elimination

### 1. Root Causes Addressed
* **RC-7:** `config.ini` `854x480` DLSS Quality internal resolution + TAA + DLSS Frame Generation + Ray-Traced Reflections causing blurry textures, shimmering grass/foliage, and un-tracked synthetic frames.
* **RC-1 (Image Clarity Part):** Post-warp CAS sharpening (`0.62–0.78`) magnifying jagged/upscaled edges; TAA/DLSS jitter desync in depth reprojection/OSR.

### 2. Required Source Files
* [stereix-client/profiles/](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/profiles) & [stereix-client/src/core/config_manager.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/config_manager.cpp)
* [stereix-client/shaders/osr_stereo.hlsl](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/shaders/osr_stereo.hlsl) & `stereo_reprojection.hlsl`
* [stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_resource_manager.cpp)
* RE Engine Streamline/upscaler hook or camera-jitter inspector (if needed for DLSS/TAA under AER).

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `src/Stereo/EngineStereoDlss.cpp:L1-L200` (per-eye DLSS viewport IDs + jitter scaling + color/depth jitter mismatch mitigation), `src/Render/Osr.cpp:L83` (sub-texel jitter subtraction verified at `+3–5 dB` PSNR in `docs/osr-20261104.md:L74`), `src/Framegen/Framegen.cpp:L111` (disabling frame generation under AER/OSR), `src/Hooks/LodFov.cpp` (FOV-compensated LOD distance for foliage/grass).
* **Project B (All Rights Reserved — concept only):** `docs/GRAPHICS.md:L18-L20` (disabling PCSS/conflicting shadow/MSAA passes, starting from clean `Native` baseline).

### 4. Proposed Modifications
1. **Curated VR Graphics Profile Baseline & Guardrails:** Flag/warn (and add automated diagnostic checks in `VrSessionOrchestrator`) when in-game `FrameGenerationMode=On` or `UpscaleModeOption=Performance/Quality` drops depth `< 50%` of native res or Ray Tracing is active in Onimusha; validate baseline with `UpscaleType=None` (Native 100%) or `DLAA` + `RT Off` + `FrameGen Off`.
2. **Jitter Subtraction in OSR (`osr_stereo.hlsl`):** If TAA/DLSS remains enabled, capture/estimate sub-texel camera jitter `(jx, jy)` from projection `m[2][0]` / `m[2][1]` or Streamline constants and subtract during `Splat`/`Trace` so depth texels align with resolved color pixels.
3. **Eliminate Harmful Post-Warp CAS:** Default CAS sharpening to `0.0` in `stereo_reprojection.hlsl` (`L1155`) and `osr_stereo.hlsl` unless explicitly requested by user, preventing dark ringing halos around katana/foliage.
4. **Evaluate Per-Eye TAA/DLSS Isolation vs Clean AA:** Measure whether alternating-eye IPD jumps cause TAA/DLSS ghosting in Onimusha; if so, either disable TAA or hook `slDLSSSetOptions`/`EvaluateFeature` (Project A `kEyeViewport[2]` pattern) to isolate Left/Right temporal history buffers cleanly.
5. **Foliage / Alpha-Tested Edge Polish:** Verify `NearD` 4×4 halo rejection (`edge.x = 0.75 px`) keeps fine grass blades and sword edges crisp without background bleeding.

### 5. Dependencies
* Phase 2 OSR pipeline must be operational so visual clarity & edge tests measure real alternating-eye reconstruction rather than the old 6-tap warp.

### 6. Risks
* Disabling DLSS Quality in Onimusha increases GPU rasterization load on RTX 3050 6GB (balanced in Phase 6 via OpenXR eye swapchain resolution scaling + Quest Link ASW/VRS).
* Per-eye Streamline viewport splitting (if needed for DLSS) increases VRAM consumption (~150–300 MB on a 6 GB card; monitor via `DX12DredDiagnostics`).

### 7. Validation Procedure
* Run Physical Quest 2 Tests 6 & 9 (`Near/far inspection`, `Grass, enemies & sword edge inspection`) with before/after mirror screenshots comparing `DLSS Quality + FG + CAS` vs `Phase 3 clean baseline`.

### 8. Pass / Fail Criteria
* **PASS:** Textures appear crisp without smeared watercolors or halo outlines around the sword, hands, enemies, and grass; zero IPD-wide ghosting during alternating-eye rendering; zero `CAS` ringing.
* **FAIL:** Persistent double-edge halos on blades/foliage, eye-to-eye TAA smear, or VRAM exhaustion (`>90%` budget).

---

## PHASE 4 — Head/Body Alignment & First-Person Weapon/Hand Presentation

### 1. Root Causes Addressed
* **RC-4:** Swapped arguments in `ApplyBodyYawFollowRoot` (`followRateHz=1.5f`, `settleDeg=9.5f > triggerDeg=5.0f`) + `OnPreUpdateBehavior` overwrite causing **`-160.5°` body yaw lag** and headless torso intrusion.
* **RC-6:** Missing hands & half-clipped katana due to `+9cm..+15.5cm` forward camera offset, unhidden torso/collar pieces, and absent FPP stance/viewmodel.

### 2. Required Source Files
* [stereix-client/adapters/reengine/stereix_re_bridge.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp) (`ApplyBodyYawFollowRoot`, `ApplyBodyFollowSpineTwist`, `ApplyJointAndMeshHiding`, `OnPreUpdateBehavior`, `OnPostUpdateMotion`)
* [stereix-client/adapters/reengine/stereix_re_bridge_math.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge_math.h) (`PresetOffsetsForMode`, `UpdateStabilizedEyeAnchor`, `ShouldHideAccessoryName`, `ComputeBodyYawFollowStep`)
* [stereix-client/src/rendering/dx12/dx12_fpp_viewmodel_renderer.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_fpp_viewmodel_renderer.h) (optional synthetic tracked viewmodel evaluation)

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `src/Hooks/BodyYawFollow.cpp` (`L45-L58` `5–10°` cone + `300°/s` native controller turn), `src/Anim/CharacterRig.cpp` (`L149, L1183` body-anchored shoulders).
* **Project B (All Rights Reserved — concept only):** `code/vr/core/body/body_pose.h` (object-space pelvis/spine neutralizer) and `code/vr/core/render/skin_visibility.h` (strict non-hand/collar mesh suppression).

### 4. Proposed Modifications
1. **Fix `ApplyBodyYawFollowRoot` Arguments & Execution Order:** Replace `1.5f / 9.5f` (`re_bridge.cpp:L3118`) with `triggerDeg = 8.0f`, `followRateHz = 12.0f`, `maxTurnRadPerSec = 5.5f` (`~315°/s`), `settleDeg = 2.0f` (strictly `< triggerDeg`). Move root rotation application *or* feed analog right-stick/camera facing delta so RE Engine's locomotion state machine turns with the player rather than overwriting `rootTf` after `PreUpdateBehavior`.
2. **Head/Neck/Collar Cleanliness & Anchor Bounds:** Reduce `PresetOffsetsForMode(2, true)` forward shift from `+0.090m` (+`0.065m` look-down) to eye-bridge `+0.030m..+0.045m` so shoulder/upper-arm geometry stays in front; extend `ShouldHideAccessoryName` / `Mesh` hiding (while keeping `Gauntlet` / hands / katana / sheath intact) to upper-collar/neck pieces (`Neck`, inner collar) if visible when looking straight down; tighten 6DOF horizontal lean bounds (`±0.12m`) so the camera never slips backward out of the neck cavity.
3. **First-Person Arms / Sword Evaluation (Honest Engine Constraint):** Test calibrated eye-offset + slight vertical shoulder/chest framing (`upMeters`) with `via.Camera::NearClip = 0.05m` (vs `0.08m`) first. If Samanosuke's native 3rd-person idle animation keeps hands/sword too low outside combat, evaluate enabling/refining `DX12FppViewmodelRenderer` (`allowSyntheticFppViewmodel`) or RE Engine upper-arm IK targets on `L_UpperArm`/`R_UpperArm`/`L_Hand`/`R_Hand` as an opt-in experimental toggle (only if skeleton writes survive RE Engine animation evaluate without freezing limbs).

### 5. Dependencies
* Phase 1 (stable `via.Camera` + paired pose) and Phase 2 (true stereo scale & near-plane depth).

### 6. Risks
* Hiding additional meshes could hide Samanosuke's arms or scabbard if substring tokens collide (strictly preserve `kKeepTokens` and verify `[MESH-DIAG]` names first).
* Writing root rotation after `UpdateBehavior` without updating RE Engine's internal character controller yaw may desync dodge/block direction—test forward movement direction during combat!

### 7. Validation Procedure
* Physical Quest 2 Tests 4, 7, 8 (`Walking & turning`, `Sword & enemy inspection`, `Hand/body visibility while looking down and spinning 180°`).

### 8. Pass / Fail Criteria
* **PASS:** `[BODY-YAW-DIAG]` `|residual|` remains `< 15°` on slow/medium turns and recovers within `< 250 ms` to `< 15°` on fast 180° spins; zero floating headless body/neck/collar fragments visible at any pitch (`-75°..+75°`); sword hilt/blade & gauntlets stay unclipped during guard/swing.
* **FAIL:** `|residual| > 30°`, visible decapitated neck/collar geometry, or movement direction desynchronized from HMD facing.

---

## PHASE 5 — Engine-Authoritative Cutscene & Gameplay State Restoration

### 1. Root Causes Addressed
* **RC-5:** Fragile distance (`dist < 0.65m` / `> 9.5m`) and FOV (`< 33°`) cutscene classifier (`EvaluateCameraScenePolicy`), firing 40 false cutscenes and missing native cutscenes (`externalCutsceneOrMovieActive = 0` in 20 min).
* **RC-2 (Latched State Trap):** `m_stereoLostLatched` locking gameplay permanently into flat `cinema=1` after cutscenes.

### 2. Required Source Files
* [stereix-client/adapters/reengine/stereix_re_bridge.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/adapters/reengine/stereix_re_bridge.cpp) & `stereix_re_bridge_math.h`
* [stereix-client/src/vr/vr_session_orchestrator.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/vr_session_orchestrator.cpp)
* [stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp)

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `src/Hooks/MenuMode.cpp:L112-L135` (`OnMenuModeHookCallback`), `src/Anim/CharacterRig.cpp` (suspension during authored scenes).
* **Project B (All Rights Reserved — concept only):** `code/vr/core/xr/theatre_policy.h:L22-L60` (`CUTSCENE_DIRECTOR && playback && !blendingOut`), `code/bridge/theatre_layer.inl:L36-L89` (room-anchored Stereo 3D Theatre quad inside normal projection layer with deterministic exit).

### 4. Proposed Modifications
1. **RE Engine Cutscene TDB Audit & Authoritative Classifier:** Log and inspect `re2_framework_log.txt` `[TDB-DIAG]` type/method matches in Onimusha (`TimelineEventManager`, `MovieManager`, `CameraManager::get_ActiveOverwriteCamera`, `InGameCameraOperator::get_ActiveCameraType`, player input/event lock flags) to replace `camToHeadDist < 0.65m` collision false positives and narrow-FOV lock-on false positives.
2. **Stereo 3D Cutscene Theatre:** During verified cutscenes (`STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE`), present a world-anchored **Stereo 3D** curved theatre viewport using Alternating-Eye OSR or 2-eye theatre capture rather than dropping stereo or flat-zooming the HMD inside a cutscene character's head.
3. **Deterministic 1-Frame Gameplay Return:** Remove `m_stereoLostLatched` dependency on Layer 1 when Layer 2 is connected (`dx12_graphics_backend.cpp:L920`); reset cooldown cleanly upon verified gameplay controller resumption so gameplay returns straight to full 6DOF OSR FPP—never stuck in flat 2D screen mode.

### 5. Dependencies
* Phase 1 (Layer 2 authority) & Phase 2 (OSR stereo pipeline).

### 6. Risks
* Some scripted camera blends in Onimusha may briefly use `CameraType == 1` or overwrite layers without setting `MovieManager`; mitigate with a logged TDB field dump across a real dialogue/cutscene playthrough before finalizing thresholds.

### 7. Validation Procedure
* Physical Quest 2 Tests 4, 7, 10, 11 (`Wall collision / combat lock-on` ensuring ZERO false 3rd-person drops; `Gameplay -> Cutscene -> Gameplay` end-to-end transitions).

### 8. Pass / Fail Criteria
* **PASS:** `0` uncommanded 3rd-person or flat-screen switches during gameplay combat or wall proximity; `100%` of cutscenes enter Stereo Theatre cleanly without sudden 1st-person snaps mid-scene; gameplay returns to full 6DOF stereo FPP within `<= 0.5 s` of regaining character control on `100%` of exits.
* **FAIL:** Any false 3rd-person drop during wall collision/combat, mid-cutscene snap back into 1st person, or flat-screen view after cutscene exit.

---

## PHASE 6 — Performance & 72 Hz Meta Quest 2 Optimization

### 1. Root Causes Addressed
* **RC-8:** `36.72 FPS` average (`17.5 FPS` combat minimum, `9.48 ms` interval variance) on RTX 3050 6GB + Quest 2 `72 Hz` (`13.89 ms` budget), plus 32 UI probe readback copies/frame and `16 ms` pacing wait stall.

### 2. Required Source Files
* [stereix-client/src/openxr/openxr_frame_submitter.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/openxr/openxr_frame_submitter.cpp)
* [stereix-client/src/core/frame_coordinator.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/core/frame_coordinator.cpp)
* [stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/rendering/dx12/dx12_stereo_renderer.cpp)
* New / extended DX12 VRS or eye-scale profile configuration (`config_manager.cpp`, `profiles/`).

### 3. Reference Implementations to Learn From
* **Project A (MIT):** `src/Hooks/SwapChain.cpp:L395-L442` (never stall before `OnPresent`), `src/Render/FixedVrs.cpp` (DX12 Tier 2 peripheral Variable Rate Shading), 1-eye OSR (`0.44–0.61 ms` overhead).
* **Project B (All Rights Reserved — concept only):** `code/vr/core/xr/eye_size_policy.h` (`0.75×`–`1.0×` 8px-aligned eye resolution scaling), `code/vr/core/xr/pacing_policy.h` (`Perf147` bottleneck attribution).

### 4. Proposed Modifications
1. **Data-Driven Bottleneck Elimination (From Phase 1 `[PERF-DIAG]`):**
   * Remove 32 per-pixel `CopyTextureRegion` UI readbacks/frame (`dx12_stereo_renderer.cpp:L898-L905`) -> replace with 1 tiny 16×1 compute downsample or run at 10–15 Hz.
   * Eliminate `16 ms` synchronous sleep in `ConsumePacedFrameState` (`openxr_frame_submitter.cpp:L104`): return non-blocking if pacing is active or align `xrWaitFrame` cleanly post-Present (`SwapChain.cpp:L395` pattern).
   * Disable redundant desktop `Present` work when VR active if game mirror not needed.
2. **RTX 3050 6GB Pixel & Shader Budget Tuning:**
   * Evaluate Quest 2 resolution scale ladder (`0.75×`–`0.85×` of `1824x1872` with 1-eye OSR + Quest Link Sharpening) vs `1.0×` with OpenXR ASW/SpaceWarp (`36 -> 72 Hz` using Phase 2 depth buffer).
   * Optionally add peripheral Fixed VRS (`D3D12_SHADING_RATE_2X2` in outer 30% lens border) on Tier 2 capable RTX 3050 hardware.
3. **VRAM Headroom Guard:** Ensure total RTX 3050 VRAM stays below `85%` of DXGI `DedicatedBudget` across extended 20-minute runs (`Test 12`) to prevent WDDM shared-VRAM paging cliffs (`17.5 FPS` drops seen at minute 19 of `v0.1.169` session).

### 5. Dependencies
* Phases 1–5 (specifically Phase 1 `[PERF-DIAG]` profiling data and Phase 2 1-eye OSR + depth submission).

### 6. Risks
* Aggressive resolution scaling (`< 0.70×`) degrades small Japanese/English HUD & katana edge legibility; RTX 3050 6GB VRAM overflow into shared system memory if Onimusha texture streaming is left at Ultra (`> 5 GB`).

### 7. Validation Procedure
* Physical Quest 2 Tests 1–12, focusing on Test 7 (`Combat` peak load) and Test 12 (`15–20 min Extended Soak`).

### 8. Pass / Fail Criteria
* **PASS (72 Hz Native Mode or Depth-Assisted 72 Hz Output):**
  * **Option A (Native 72 Hz Target, e.g., `0.75–0.85×` res, RT Off, 1-eye OSR):** Mean `>= 70.0 FPS` (`<= 14.3 ms`), p95 frame time `<= 16.5 ms`, dropped frames `< 1%`, VRAM `< 85%` budget over 15 minutes.
  * **Option B (High-Res `1.0×` Quality Preset with Meta ASW 2.0 + Depth):** Locked `36.0 FPS` game rate (`<= 27.78 ms` p99) synthesized smoothly to `72.0 Hz` in HMD via valid `XrCompositionLayerDepthInfoKHR` with zero late-session VRAM cliff down to `17.5 FPS`.
* **FAIL:** Frame times dropping to `17–25 FPS`, frame-time variance `> 5 ms` SD, WDDM VRAM thrashing, or OpenXR pacing warnings.
