# VR Reference Architecture Comparison (`cyberpunk-vr-port` vs `GTAVXR`)

**Investigation Target:** Comparative reverse-engineering of Project A (`cyberpunk-vr-port-main.zip`) and Project B (`GTAVXR-main.zip`) against STEREIX Engine `v0.1.169` (`recovery/onimusha-fpp-stage-a @ 261580bf`).  
**Scope Rule:** Strictly read-only architectural research. Zero code has been copied into STEREIX. Every finding below cites exact verified files, symbols, and line numbers observed in the extracted archives and REA inspections.

---

## 1. Artifact Provenance, Completeness & Licensing Audit

### 1.1 Archive & Binary Verification (REA-Inspected)

| Artifact | SHA-256 | Inventory Summary | Completeness for RE |
| :--- | :--- | :--- | :--- |
| **Project A:** `cyberpunk-vr-port-main.zip` | `bc46b091aa8101749c6b964365a4a0e1aef4a8dcc825aaefdb3a8f24eaeaf143` | 4,735 files, 637 dirs, 0 integrity contradictions | **Complete native C++/HLSL/DXIL/CET/Redscript source** (`src/Hooks`, `src/Stereo`, `src/Render`, `src/Runtimes`, `src/Framegen`, `src/Anim`, `src/Core`). |
| **Project B:** `GTAVXR-main.zip` | `121f5ec78ceb5ea927f5310ff9205bf66fabb4b6db016e15f1bd3bc83ba197ab` | 507 files, 50 dirs, 0 integrity contradictions | **Partial public source selection** ([SOURCE_CODE.md](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/scratch/ref_research/gtavxr/GTAVXR-main/docs/SOURCE_CODE.md#L1-L14)): includes C++ OpenXR bridge (`code/bridge/`), header-only VR policies (`code/vr/`), C# Suite (`code/suite/`), and C++ Trainer (`code/trainer/`). **Missing proprietary GTA5.exe engine-hooking `.asi` host** (RAGE camera/drawlist hooks, `native_theatre.inl` runtime host). |
| **STEREIX Adapter:** `build/bin/adapters/reengine/stereix_re_bridge.dll` | `f088da79a84f0a52dec856a74dc5d0598965742d9cbd2cfa3d786c75f73017c6` | PE32+ amd64 (168,352 B), 2 exports | `reframework_plugin_initialize` (`0x18001aab0`), `reframework_plugin_required_version` (`0x18001acb0`). |

### 1.2 License Constraints & Code-Reuse Boundaries

| Project / Component | License | Legal & Engineering Constraints |
| :--- | :--- | :--- |
| **Project A core (`cyberpunk-vr-port-main`)** | **MIT License** ([LICENSE](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/scratch/ref_research/cp2077/cyberpunk-vr-port-main/LICENSE#L1-L21), Copyright © 2026 dariulone) | Permissive reuse allowed with copyright + license notice preservation. `src/Render/Osr.cpp` is explicitly documented as a clean-room MIT reimplementation written from `OFXR-Bridge`'s algorithm documentation without copying GPL code ([Osr.hpp](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/scratch/ref_research/cp2077/cyberpunk-vr-port-main/include/Render/Osr.hpp#L2-L5), [osr-20261104.md](file:///C:/Users/sathi/.gemini/antigravity/brain/4e7b3248-9320-4a9f-8589-22f29ec0ee2b/scratch/ref_research/cp2077/cyberpunk-vr-port-main/docs/osr-20261104.md#L3-L6)). REDengine RVAs/AOBs are CP2077-specific. |
| **Project A externals** | FidelityFX SDK (**MIT**), NVIDIA Optical Flow SDK (NVIDIA SDK License), CET/`sol_imgui`/nlohmann-json (**MIT**) | Comply with NVIDIA SDK redistribution terms if Optical Flow headers/libs are ever bundled. |
| **Project B core (`code/bridge/`, `code/vr/`, `code/suite/`)** | **No top-level OSS license file -> All Rights Reserved** | **DO NOT copy source code from GTAVXR into STEREIX.** Treat strictly as clean-room architectural research. |
| **Project B third-party (`THIRD_PARTY_NOTICES.md`)** | OpenXR (**Apache-2.0**), Zstandard (BSD/GPLv2), pugixml (**MIT**), SHVDN (**MIT**), `code/trainer/module/` (**GPLv3** via `COPYING.txt`) | **GPLv3 contamination hazard** in `code/trainer/module/` if copied into a proprietary/closed codebase. |

---

## 2. Executive Subsystem Comparison Matrix

| # | Subsystem | Project A (`cyberpunk-vr-port`) | Project B (`GTAVXR`) | Transferability to STEREIX |
| :---: | :--- | :--- | :--- | :--- |
| 1 | **Camera Control** | Hooked native write site (`PatchCamera`) with CAS aim epoch + `ImagePoseLedger` per-command-list pose stamping | Host supplies world `base` + `compose` solves left/right eye matrices (`shared086::make`, `eye036::matrices`); RAGE hook itself *Not identified* in public repo | **High** (conceptually: Layer 2 adapter + command-list pose ledger instead of RAM scanning) |
| 2 | **Stereo Rendering** | **3 modes:** REDengine single-pass SBS (`EngineStereo`), Dual-View `MAIN+VRCAM`, or **1-eye-per-frame AFW/OSR** (`Osr.cpp` 0.44–0.61 ms GPU) | Synchronous dual-eye native pair (`frame_finish.inl` requires `copied==2`); RAGE dual-eye loop *Not identified* in public repo | **Very High** for Project A **Alternating-Eye OSR** (best GPU efficiency for DX12 RE Engine on RTX 3050 6GB) |
| 3 | **Depth Handling** | DSV tracking with ComPtr retention + **per-eye `XR_KHR_composition_layer_depth`** (`nearZ`/`farZ`) + jitter-subtracted `R32_FLOAT` OSR depth | `DepthView` (`R32G8X24`->`R32F`), `CsCapture` reverse-Z unprojection + `PrevClipFromRel`; OpenXR depth layer *Not identified* | **Very High** (attach `XrCompositionLayerDepthInfoKHR` + subtract TAA jitter in OSR) |
| 4 | **Head Tracking** | OpenXR `xrWaitFrame`/`xrLocateViews` paired via `ImagePoseLedger` at GPU record & submit -> exact latency match | `rendered[2]` cached on `XR` begin, validated via `gx_pose::validate`, submitted verbatim on `finish` | **Critical / High** (must pair HMD pose used for camera render with `xrEndFrame` submission) |
| 5 | **Frame Sync** | Dedicated XR frame loop + `HookedPresent` with `WaitDeferredPresent` *after* `OnPresent` so reprojection is never starved | 4-mode `gx_pacing::Pacing` (`SERIAL`, `LEAN`, `OVERLAP`, `TWO_FRAMES`) + 20-window `Perf147` profiler + auto fallback | **High** (adopt deferred present wait + multi-stage CPU/GPU/XR instrumentation) |
| 6 | **Resolution & Frustum** | Single-source `AsymmetricProjection::Windows/ToFov/ToEngine` matching render frustum to OpenXR tangents, square pixels, canted eye yaw | `gx_eye_size::choose` (runtime-recommended × 25–200%, 8px aligned) + separate `panelEye` swapchain for menus | **Very High** (match game/OSR projection tangents identically to OpenXR submitted `XrFovf`) |
| 7 | **AA & Upscaling** | Per-eye Streamline viewport IDs (`kEyeViewport[2]`, `EyeCopy` at `(0,0)`, doubled MV X-scale, eye-pixel jitter) so DLSS/FSR/XeSS don't smear across eyes | Per-eye D3D11->D3D12 NGX DLSS SR/NR chain (`GxEyeChain`) synced via shared fences; IEC sRGB `ToLinear` `Blitter` | **Medium–High** (RE Engine uses native DLSS/FSR/TAA; per-eye jitter/history separation matters for AER/OSR) |
| 8 | **Motion Smoothing** | NVIDIA OFA + FidelityFX Optical Flow + FSR3 Interp/Extrap + DLSS-G (`SceneCut` shader), explicitly off in AFW/OSR | Optional external `OFXR-Bridge` OpenXR layer with mutual exclusion vs SSW and duplicate NR | **Low / Negative** (disable game DLSS FrameGen in VR; incompatible with HMD ATW/ASW) |
| 9 | **Body & Weapon** | `AnimPose` hook + `CharacterRig` VRIK (clavicle/shoulder anchored to body, head-rel hands, finisher/takedown suspend) + `BodyYawFollow` (5–10° deadzone, 300°/s native turn) | Header-only policies: `gx_body_view` (`HIDDEN_LOCAL`), `gx_body::neutral` pelvis/spine0..3 reset, `gx_skin::handVertex` filter, weapon grip math | **Medium–High** (fix body yaw rate/trigger + head/neck hiding; full VRIK needs per-game skeleton bones) |
| 10 | **Cutscene State** | `MenuMode` hook (`g_menuModeValue`), `g_sceneTier` (Tier 4/5), `OnePicture()`, VRIK suspend during scenes | `gx_theatre::Scene` (`CUTSCENE_DIRECTOR && playback && !blendingOut`) + room-anchored `theatreScreen` (`theatre_layer.inl`) | **High** (authoritative engine cutscene flag + Stereo 3D Theatre quad instead of distance/FOV guesses) |
| 11 | **Perf Optimization** | 1-eye OSR, peripheral `FixedVrs`, foveated DLSS, mono shadow cascades, `LodFov` patch for grass/geometry | `OVERLAP`/`TWO_FRAMES` pipelining, `gx_eye_size` resolution ladder, `screen_effects` post-FX suppression | **Very High** (1-eye OSR + eye resolution scaling + VRS + disabling RT/FG) |

---

## 3. Detailed Subsystem Reverse-Engineering

### 3.1 Camera Control

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Hooks/PatchCamera.cpp:L10-L200` (`OnPatchCameraCallback`, `ClassifyPatchCameraOwner`, `ReadCameraOwnerWorld`), `src/Hooks/LocateCamera.cpp`, `src/Hooks/FinalCamera.cpp`, `include/Camera/ImagePoseLedger.hpp:L11-L64` (`ImagePoseLedger<Payload>`).
  * **Implementation:** Intercepts the engine's native camera write instruction rather than scanning heap memory. Multiple engine worker threads invoke `OnPatchCameraCallback`, so an atomic CAS on the aim epoch ensures HMD orientation is composed once per frame (`PatchCamera.cpp:L10-L13`). It distinguishes object classes (`camKind`: main player, second eye, turret/surveillance device camera, braindance) so head translation and IPD never detach bolted surveillance cameras (`L192-L196`). Separately, `ImagePoseLedger` records `{resource, pose, stable, lifetime}` on command-list recording and promotes entries to `m_images` only when that command list is actually submitted on a queue (`ImagePoseLedger.hpp:L22-L44`), evicting stale labels if a resource is destroyed or overwritten.
  * **Why it works:** Eliminates camera pointer loss, worker-thread double composition, and stale/cross-frame pose mismatches between CPU camera update and GPU Present.
  * **Transferability to STEREIX:** **High (Architecture pattern).** Binary offsets/AOBs (`+0x50`, `+0xB0`, `+0xE0`) are REDengine-specific and non-transferable, but using REFramework's native `via.Camera::get_ViewMatrix` hook as the *sole* camera authority—paired with a command-list/frame pose ledger in `vrinject.dll`—transfers directly and eliminates Layer 1 `CameraDeltaTracker` thrashing.
  * **Estimated Complexity:** Medium.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/bridge/frame.h:L61-L75` (`shared086::make`), `code/bridge/session.h:L68-L88` (`native_xr::compose`), `code/bridge/eye_matrices.h:L20-L27` (`eye036::matrices`), `code/bridge/native_frustum.h:L8-L25` (`native_envelope`).
  * **Implementation:** Treats the game's unpatched gameplay camera `base` (leveled to gravity `out.base = level(r.gameplay_vi, {0,0,1})`) as the tracking origin (`frame.h:L63-L64`) and builds `local_to_game = inverse(xr_reference) * out.base`. Each eye's view matrix `e.view = inverse(pose(current[i]) * local_to_game)` and asymmetric projection `pose075::projection(fov[i], clip)` are computed identically from OpenXR poses/FOVs (`L68-L70`), alongside a minimal bounding frustum `native_envelope` (`Vertical/Horizontal` FOV, `near_z`, `far_z`) fed back to the game engine for culling (`native_frustum.h:L8-L25`).
  * **Not Identified in Public Source:** The proprietary GTA5.exe engine hook that injects `out.camera[e]` / `out.projection[e]` into RAGE's renderer is omitted from `GTAVXR-main.zip`.
  * **Transferability & Complexity:** Clean-room math pattern (`compose` + `native_envelope`) is straightforward (**Low–Medium**) if rewritten cleanly without copying GTAVXR code.

---

### 3.2 Stereo Rendering

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `include/Stereo/EngineStereo.hpp:L1-L161`, `include/Render/Afw.hpp:L1-L72`, `include/Render/Osr.hpp:L1-L46`, `src/Render/Osr.cpp:L30-L301` (`Clear`, `Splat`, `StillThere`, `Trace`, `Resolve`, `Inpaint`).
  * **Implementation:** Supports three distinct stereo architectures:
    1. *Engine Stereo (`EngineStereo.hpp`):* Uses an engine feature (Odyssey 3D SBS render feature 98) rendering both eyes in one scene traversal.
    2. *Dual-View Stereo:* Runs `MAIN` and a cloned `VRCAM` render-to-texture view with shared sun shadows, wind volume, and fog (`ViewReuse.cpp`, `SyncStereo.cpp`).
    3. *Alternating-Eye OSR (`Afw.hpp` + `Osr.cpp`):* Game renders **one eye per frame** (even = Left, odd = Right, via `FrameEye()`). On Present, `Osr.cpp` runs 4 `cs_5_0` compute passes on `ID3D12GraphicsCommandList`:
       * `Clear` (`Osr.cpp:L62-L70`): clears `StereoT`/`HistT` atomic uint grids and precomputes `NearD` (nearest depth across a `[-1..+2]^2` 4×4 neighborhood).
       * `Splat` (`L75-L101`): forward-splats every reversed-depth texel (with **sub-texel jitter `jit` subtracted**, sky `kSky=1` vs geometry) from both the current drawn eye (`StereoT`) and the made eye's previous frame (`HistT`) using `InterlockedMax` on a **2×2 footprint** to prevent pinholes.
       * `Resolve` (`L193-L225`) + `Trace` (`L134-L187`) + `StillThere` (`L111-L130`): for each made-eye pixel, checks `own` / `lo` / `hi` splat candidates in `StereoT` (3% relative depth tolerance `depthAB.z=0.03f`), rejecting samples within `1.5` texels of a near foreground edge (`NearD` halo guard at `L160-L168`) so anti-aliased hand/weapon outlines do not smear as floating halos. If occluded in the current eye, falls back to `HistT` *only if* `StillThere()` confirms the current drawn eye does not see past that world point and (for unconfirmable pixels) the surface is `>= 1.0 m` away (`flags.w = 100 cm`, dropping stale moving arms/weapons cleanly).
       * `Inpaint` (`L251-L300`): spans unclosed holes up to `384 px` along row/column (`Bound()` strides 1px near edge then 4px) and fills holes by **mirroring the farther bounding pixel** across the background edge.
  * **Why it works:** Halves GPU game rendering cost compared to dual-eye rendering, preserves true parallax and temporal background detail from the opposite eye's `N-1` render (`35.7–37.9 dB` PSNR in `docs/osr-20261104.md:L71-L77`), and eliminates double hands/halos in `0.44–0.61 ms` GPU time.
  * **Transferability to STEREIX:** **Very High.** MIT-licensed and algorithmically documented; STEREIX already has `osr_stereo.hlsl` and `DX12OsrReconstructor`, but currently never feeds it alternating real eyes and gates it out when `depthWidth * 2 < colorWidth`.
  * **Compatibility Concerns:** Requires clean depth (`R32_FLOAT` / reverse-Z) with known near/far planes and jitter offset when DLSS/TAA is active.
  * **Estimated Complexity:** High (alternating eye loop + OSR refinement).

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/bridge/frame_finish.inl:L7-L11`, `code/bridge/session.h:L82-L85, L97, L103-L105`, `code/vr/core/xr/pacing_policy.h:L11-L23`.
  * **Implementation:** Strict synchronous dual-eye native rendering. `frame_finish.inl:L7` enforces `demand(!submit || copied==2, "XR_INCOMPLETE_PAIR")`. Each frame executes two full eye drawlists (`BUILD_EYE0`/`BUILD_EYE1` -> `RT_EYE0`/`RT_EYE1`) on the render thread before `xrEndFrame`.
  * **Not Identified in Public Source:** Game-side RAGE drawlist cloning/eye-loop hook.
  * **Transferability to STEREIX:** **Low for Onimusha DX12** — rendering a modern RT/TAA DX12 game twice synchronously at native VR resolution exceeds an RTX 3050 6GB's `13.89 ms` (72 Hz) GPU budget and requires deep game-specific framegraph duplication.

---

### 3.3 Depth Handling

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Hooks/DepthCapture.cpp:L114-L152`, `src/Runtimes/OpenXRFrameLoop.cpp:L2373-L2380, L2663-L2703, L2984-L2985`, `src/Render/Osr.cpp:L56-L57, L83`.
  * **Implementation:**
    1. Captures DSV creation (`CreateDepthStencilView` hook) and stores active depth texture dimensions/format/state while locking `ComPtr` lifetime across frames (`DepthCapture.cpp:L140-L152`).
    2. Converts depth with exact camera `DepthA`/`DepthB` (`ZOf(d) = B / max(d - A, 1e-12)`) and applies TAA sub-texel jitter correction (`Osr.cpp:L83`, `+2–3 dB` measured gain).
    3. Submits **per-eye `XrCompositionLayerDepthInfoKHR`** chained onto `projectionViews[eye].next` (`OpenXRFrameLoop.cpp:L2696-L2703`) with `minDepth=0`, `maxDepth=1`, and real `nearZ`/`farZ`.
  * **Why it works:** Enables Meta Quest Link / Quest 2 **Positional Timewarp (PTW) & ASW 2.0** to warp translations cleanly between frames, dramatically reducing swim and judder when native FPS drops below 72 Hz.
  * **Transferability & Complexity:** **Very High / Medium.** STEREIX headers already define `XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR`, `DX12BarrierBridge` already tracks depth resources safely, and `OpenXRSwapchainManager`/`OpenXRFrameSubmitter` only need depth swapchain allocation + `XrCompositionLayerDepthInfoKHR` chaining.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/bridge/eye_chain_gpu.h:L62-L66` (`DepthView`), `code/bridge/shaders/eye_chain.hlsl:L22-L43` (`CsCapture`).
  * **Implementation:** Converts typeless hardware DSV (`R32G8X24_TYPELESS`, `R32_TYPELESS`, `R24G8_TYPELESS`) to linearizable SRVs and computes **camera-relative** motion vectors (`RelFromClip * PrevClipFromRel`) in a compute shader while subtracting `Jitter` (`eye_chain.hlsl:L32-L40`), feeding NVIDIA DLSS SR/NR.
  * **Not Identified:** OpenXR `XR_KHR_composition_layer_depth` submission (`frame_finish.inl:L8-L10` submits only projection views without `.next` depth structs).
  * **Transferability & Complexity:** Clean-room camera-relative motion vector math is **Medium** and valuable for preventing precision jitter far from world origin.

---

### 3.4 Head Tracking & Pose Pairing

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Runtimes/OpenXRFrameLoop.cpp:L1229-L1371, L2975`, `include/Camera/ImagePoseLedger.hpp:L11-L64`.
  * **Implementation:** Every presented eye image carries the exact `OpenXRHeadPose` / eye `XrPosef` sampled when that command list was recorded (`ImagePoseLedger`), so `xrEndFrame` submits the pose that **actually rendered those pixels**, never a newer Present-time `xrLocateViews` pose (`OpenXRFrameLoop.cpp:L2975`).
  * **Why it works:** Asynchronous Timewarp (ATW) computes `delta = latest_HMD_pose * inverse(submitted_image_pose)`. If the submitted pose does not match the pixels' pose, ATW fails to cancel camera latency or double-applies head motion—causing swim and flicker during medium/fast turns.
  * **Transferability & Complexity:** **Critical / Medium.** Directly fixes STEREIX's present-time pose decoupling.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/bridge/session.h:L68-L74, L104` (`rendered[2]`), `code/bridge/frame_finish.inl:L9`.
  * **Implementation:** Samples and validates both eye poses at XR frame begin (`gx_pose::validate`), stores them in `rendered[2]`, derives camera matrices from those exact poses, and passes `rendered[e].pose` and `rendered[e].fov` verbatim to `XrCompositionLayerProjectionView`.
  * **Transferability & Complexity:** Same core invariant as Project A (**Medium**).

---

### 3.5 Frame Synchronization

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Hooks/SwapChain.cpp:L194-L465`, `src/Runtimes/OpenXRFrameLoop.cpp:L55-L61, L436-L496, L610-L612`.
  * **Implementation:** `HookedPresent` executes `OnPresent` (capturing the finished backbuffer and dispatching to OpenXR) *before* calling `CyberpunkVR_WaitDeferredPresent()` (`SwapChain.cpp:L325, L395, L442`). Comment at `L395` explicitly notes: waiting *before* `OnPresent` hides finished pixels from reprojection. The XR thread owns `xrWaitFrame`/`xrBeginFrame`/`xrLocateViews`/`xrEndFrame` cadence (`OpenXRFrameLoop.cpp:L60-L61`).
  * **Transferability & Complexity:** **High / Medium.** Complementary to STEREIX's existing pacing thread (which currently sleeps up to 16 ms in `ConsumePacedFrameState` and drops frames when busy).

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/vr/core/xr/pacing_policy.h:L10-L200` (`gx_pacing::Pacing`, `FrameStamps`, `RenderStamps`).
  * **Implementation:** Four selectable synchronization modes (`SERIAL`, `LEAN`, `OVERLAP`, `TWO_FRAMES`) plus a 20-metric CPU/Render-thread/GPU timestamp profiler (`FRAME`, `SIM`, `XR_BEGIN`, `BUILD_EYE0/1`, `DRAIN`, `RT_LATENCY`, `GPU_EYE0/1`, `GPU_PAIR`). `TWO_FRAMES` overlaps frame `N+1` simulation/scripts on the update thread while the render thread executes eye pair `N`; 3 timeouts (`>500 ms`) automatically pin safe `SERIAL` mode (`L37`).
  * **Transferability & Complexity:** Telemetry taxonomy (`Perf147`) transfers directly as a diagnostic architecture (**Low–Medium**). Game thread overlap depends on engine architecture.

---

### 3.6 Rendering Resolution & Asymmetric Projection

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `include/Runtimes/AsymmetricProjection.hpp:L1-L180` (`Windows`, `ToFov`, `ToEngine`, `EyeYawsAgainstHead`).
  * **Implementation:** Computes one `EyeWindow[2]` struct from `XrFovf[2]` + headset cant (`EyeYawsAgainstHead`), fits aspect for square pixels (`CyberpunkVR_AsymSquarePixels`, growing the shorter axis rather than cropping the lens), and shares those exact bounds between the engine projection (`vfovDeg`, `aspect`, `shiftX`, `shiftY`) and `xrEndFrame` submission. Also documents off-axis screen-space shader bugs (`asym_fog`, `asym_ssr`, `asym_ao`) fixed by shader twins (`L107-L127`).
  * **Why it works:** Eliminates peripheral wasted pixels, prevents aspect distortion, and guarantees `0°` optical divergence.
  * **Transferability & Complexity:** **Very High / Low–Medium.** STEREIX's `ComputeEffectiveGameTan` already maps to `EyeUvToTanRay`, but forces `immersiveTanY` and `gameAspect` in a way that stretches the 16:9 image across asymmetric lens tangents.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/vr/core/xr/eye_size_policy.h:L40-L156` (`gx_eye_size::choose`), `code/bridge/session.h:L116-L118`.
  * **Implementation:** Separates gameplay eye swapchain sizing (`RecommendedWidth/Height * scalePercent`, clamped `[25%, 200%]` and floored to 8 px alignment) from menu/UI `panelEye` swapchains (`session.h:L116-L118`), explicitly noting image size changes sharpness/cost without altering geometry (`eye_size_policy.h:L5`).
  * **Transferability & Complexity:** **Very High / Low.** Directly applicable to RTX 3050 Quest 2 tuning.

---

### 3.7 Anti-Aliasing & Per-Eye Upscalers

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Stereo/EngineStereoDlss.cpp:L1-L200` (`kEyeViewport`, `kRrEyeViewport`, `EyeCopy`, jitter & motion-vector scaling), `include/Stereo/EngineStereoDlss.hpp`, `src/Stereo/Dlss.cpp`.
  * **Implementation:** Hooks Streamline `slDLSSSetOptions` / `slDLSSDSetOptions` / `EvaluateFeature`. Gives Left and Right eyes distinct viewport IDs (`0x43565201`/`0x43565202`, separate IDs `03`/`04` for Ray Reconstruction) and copies right-eye inputs to `(0,0)` textures because DLSS/RR fail on non-zero output offsets or mix temporal history across eyes (which caused "blur and an IPD-wide ghost" — `README.md:L63-L64`). Scales motion-vector X by `2.0f` and jitter to per-eye pixel units (`EngineStereoDlss.cpp:L15-L20`). Under `AFW`/`OSR`, jitter is tracked per-eye and subtracted in OSR (`Osr.hpp:L35`).
  * **Transferability & Complexity:** **Medium (High complexity)** — STEREIX's universal DX12 layer doesn't duplicate game internal G-buffers per eye, but understanding *why* TAA/DLSS ghost across eyes under alternating views is critical: **under 1-eye-per-frame AER/OSR without separate upscaler contexts, TAA/DLSS history blends L and R eye projections unless DLSS/TAA is off, reset, or context-split!**

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/bridge/eye_chain.h:L17-L50`, `code/bridge/eye_chain_gpu.h:L1-L160`, `code/bridge/shaders/eye_chain.hlsl:L22-L78`.
  * **Implementation:** Each eye maintains an independent D3D12 NGX DLSS Super Resolution / Neural Rendering pipeline (`Blitter` + `CsCapture`), running DLSS *inside the bridge* on D3D11/D3D12 shared textures using camera-relative motion vectors generated in `eye_chain.hlsl`. Note `docs/GRAPHICS.md:L20` warns users to disable NVIDIA PCSS shadows (eye flicker) and MSAA changes in VR.
  * **Transferability & Complexity:** **Medium / High.** Bridge-hosted per-eye DLSS requires distributing NVIDIA NGX SDK DLLs (`nvngx_dlss.dll`) and shared DX11/DX12 fences, which is heavy; tuning/splitting game-side upscaler or running clean native/CAS-free TAA is simpler first.

---

### 3.8 Motion Smoothing & Reprojection

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Framegen/Generator.cpp:L24-L140`, `src/Framegen/Framegen.cpp:L108-L118` (`Enabled()` returns `false` when `cvr::afw::Launch()` is true).
  * **Implementation:** Wraps NVIDIA Optical Flow (`nvofapi64.dll`), FidelityFX Frame Interpolation/OF, FSR3 extrapolation, and DLSS-G, gated by a `SceneCut` luma-difference compute shader (`Generator.cpp:L44-L50`). Crucially, disables all synthetic frame-interpolation whenever alternating-eye `AFW`/`OSR` is active (`Framegen.cpp:L111`).
  * **Why it works:** Double-interpolating alternating-eye or low-FPS frames corrupts OpenXR display timing and smears stereo depth.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `docs/GRAPHICS.md:L31-L44`, `code/suite/src/Engine/Ofxr.cs`.
  * **Implementation:** Delegates motion smoothing to an optional external OpenXR API layer (`OFXR-Bridge`), enforcing mutual exclusion with Virtual Desktop SSW and duplicate Neural Rendering passes (`GRAPHICS.md:L40`).
  * **Transferability to STEREIX:** **Critical Warning — Do NOT enable in-game DLSS Frame Generation (`Onimusha config.ini` currently has `FrameGenerationMode=On`!)** because game-internal FG inserts synthetic interpolated frames without updated HMD poses, destroying head-tracking smoothness and depth synchronization. Rely instead on Meta Quest Link / OpenXR ASW/SpaceWarp fed with real `XR_KHR_composition_layer_depth`.

---

### 3.9 First-Person Body & Weapon Presentation

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Hooks/AnimPose.cpp:L85-L140` (`Hooked_AnimPoseApply_Inner`, batch clock, `ShouldSuspendVrikForFinisher`), `src/Anim/CharacterRig.cpp:L149, L371-L670, L1183`, `src/Hooks/BodyYawFollow.cpp:L45-L200`, `src/Anim/Recoil.cpp`.
  * **Implementation:** Hooks the engine's post-animation pose apply; anchors shoulders/clavicles to the **body** (`CharacterRig.cpp:L149, L1183` — anchoring to head broke shoulders/reach); hides head/hair cleanly; maps controllers head-relatively or body-relatively with recoil routed solely to wrists (`Recoil.cpp`). For body yaw (`BodyYawFollow.cpp:L45-L58`), uses a `5°–10°` look deadzone (`CyberpunkVR_BodyYawFollowDeadDeg`) and `300°/s` catch-up turn fed into the game's **native movement controller**, turning mesh, capsule, aim, and movement together, synchronized via lock-free seqlock `AtomicNativePair` (`L71-L155`). Suspends VRIK completely during finishers, takedowns, and cutscenes (`AnimPose.cpp:L85-L94`).
  * **Transferability to STEREIX:** **High (Head-Anchor & Body-Yaw principles).** Controller-driven 2-arm VRIK and physical reloads require weapon-bone retargeting specific to each RE Engine title (High complexity), whereas fixing STEREIX's `ApplyBodyYawFollowRoot` follow rate/settle deadzone + locking the body/head cleanly is **Low–Medium**.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/vr/core/body/body_presentation.h:L4-L25` (`NATIVE`, `HIDDEN_LOCAL`, `CINEMATIC_ACTOR`), `code/vr/core/body/body_pose.h:L14-L47` (`gx_body::neutral` pelvis/spine/clavicle object-space neutralizer), `code/vr/core/render/skin_visibility.h:L6-L22` (`handVertex`), `code/vr/core/weapons/weapon_pose.h:L17-L50`.
  * **Implementation:** Separates camera view classification from render-thread dereferences (`body_presentation.h:L1-L3`); neutralizes animated torso pitch/twist in **object space** (`Pelvis`/`SpineRoot`) plus local resets (`Spine0..3`, clavicles) so animations don't twist the VR torso (`body_pose.h:L31-L46`); strips non-hand skinned triangles strictly (`handVertex` requires 100% of bone weight sum = 255 on allowed hand/forearm bones so torso vertices never bleed into FPP view — `skin_visibility.h:L2-L22`).
  * **Not Identified:** RAGE shader/draw-call skinning hook and ped bone write implementation.
  * **Transferability & Complexity:** Object-space torso neutralization and strict head/neck/upper-collar mesh suppression concepts transfer cleanly (**Medium**).

---

### 3.10 Cutscene & Gameplay Transitions

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Hooks/MenuMode.cpp:L112-L135` (`OnMenuModeHookCallback` + `HoldsRender` lobby check), `src/Hooks/PatchCamera.cpp:L107-L112` (`g_sceneTier`), `include/Stereo/EngineStereo.hpp:L100-L159` (`OnePicture()`, `LoadingShown()`), `src/Hooks/AnimPose.cpp:L85-L94`.
  * **Implementation:** Hooks authoritative engine state (`g_menuModeValue`, `g_sceneTier`, `inkLoadingLayer`) rather than guessing from camera distance or FOV. Transitions to quad/comfort camera and suspends VRIK deterministically per engine state, with immediate restore when state returns to gameplay.
  * **Transferability & Complexity:** **Very High / Medium** for Onimusha via `stereix_re_bridge.dll` querying RE Engine's actual TDB camera-controller/cutscene/timeline managers.

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/vr/core/xr/theatre_policy.h:L22-L60` (`gx_theatre::Director`, `Scene`, `cutscene()`, `wanted()`), `code/bridge/theatre_layer.inl:L36-L89` (`compose_theatre`, `theatre_present`, `theatreAnchor`), `code/bridge/frame_finish.inl:L7, L94-L98`.
  * **Implementation:** Requires explicit `CUTSCENE_DIRECTOR` AND `CutSceneManager` playback AND `!blendingOut` AND valid lens (`5°..120°`), ensuring chase/cockpit/gameplay cameras never falsely trigger Theatre mode (`theatre_policy.h:L43-L49`). Renders the cutscene *using both eyes' IPD-separated filming cameras* onto a **Stereo 3D Theatre quad anchored in tracking space** inside the standard `XrCompositionLayerProjection` layer (`theatre_layer.inl:L2-L3`), so cutscenes retain 3D stereo depth without OpenXR multi-layer rejection bugs. Three theatre failures disable theatre cleanly without crashing (`L28-L34`), and exit back to `WORLD` clears `theatre.active` immediately on the first non-cutscene frame.
  * **Why it works:** Eliminates false-positive triggers (like tight combat lock-on or wall collision zoom) and avoids flat 2D screen lockouts after cutscenes end.
  * **Transferability & Complexity:** **Very High / Medium.**

---

### 3.11 Performance Optimization

* **Project A — `cyberpunk-vr-port-main`:**
  * **Files & Symbols:** `src/Render/FixedVrs.cpp:L167-L197` (`D3D12_SHADING_RATE` peripheral coarse shading), `include/Render/FoveatedDlss.hpp`, `include/Render/MonoCascadePolicy.hpp` (render sun shadow cascades once for both eyes), `src/Render/HiddenAreaShaders.cpp`, `src/Hooks/LodFov.cpp:L155-L258` (overrides LOD calculation FOV so grass/foliage don't pop/degrade under wide VR FOV).
  * **Why it works:** Cuts pixel shading and geometry/shadow duplication cost by 35–50% while maintaining sharp center fovea and native LOD density.
  * **Transferability & Complexity:** `FixedVrs` (Tier 2 DX12 Variable Rate Shading `ID3D12GraphicsCommandList5::RSSetShadingRate`) and `HiddenArea` stencil/mask are generic DX12 (**Medium**); 1-eye OSR gives an immediate ~2× gain over 2-eye rendering (**High impact**).

* **Project B — `GTAVXR-main`:**
  * **Files & Symbols:** `code/vr/core/xr/pacing_policy.h`, `code/vr/core/xr/eye_size_policy.h`, `code/vr/core/render/screen_effects.h:L7-L9`, `docs/GRAPHICS.md:L18-L20`.
  * **Implementation:** Disables heavy screen-space damage/script post-FX (`screen_effects.h`), suppresses PCSS/MSAA hazards, uses a configurable runtime-driven resolution ladder (`eye_size_policy.h`), and pipelines update/render threads (`TWO_FRAMES`).
  * **Transferability & Complexity:** Resolution scaling + post-FX profile tuning are immediately transferable (**Low**).
