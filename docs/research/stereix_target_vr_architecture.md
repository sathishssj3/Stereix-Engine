# STEREIX Target VR Architecture

**Design Goal:** Transform STEREIX from a fragile single-view depth-warped injector into a coherent, pose-locked, 72 Hz 6DOF VR runtime on Meta Quest 2 (RTX 3050 6GB baseline) without breaking Layer 1 universal game compatibility (DX11/DX12/Vulkan) or violating `docs/project_memory.md` stability invariants.

---

## 1. Reality & Game-Capability Tiers (No One-Size-Fits-All Myth)

Not every PC game exposes identical hooks. STEREIX must cleanly separate **universal engine-agnostic guarantees** from **Layer 2 engine-adapter capabilities**:

| Capability | Tier A: Universal Layer 1 (`vrinject.dll` only) | Tier B: RE Engine Layer 2 (`stereix_re_bridge.dll`, *Onimusha*) | Tier C: Native FPP / VRIK Title (Future Layer 2) |
| :--- | :--- | :--- | :--- |
| **OpenXR Pacing & Pose Ledger** | Required (full support) | Required (full support) | Required |
| **Depth Layer Submission (`XR_KHR_composition_layer_depth`)** | Required when depth SRV valid | Always active | Always active |
| **Camera Authority** | Hardened `CameraDeltaTracker` + heuristic `CompatibilityScorer` | **Authoritative `via.Camera` View+Proj** (bypasses RAM scanner) | Authoritative engine camera |
| **Stereo Synthesis** | Hardened `stereo_reprojection.hlsl` (no 2× zoom, bilateral depth) | **1-Eye-Per-Frame Alternating-Eye OSR** (L on even, R on odd -> real 2-eye parallax + opposite-eye history) | Alternating-Eye OSR or Dual-View |
| **Cutscene / Menu Detection** | UI surface alpha/cursor + `CompatibilityScorer` | **Authoritative RE Engine cutscene/timeline state** -> Stereo 3D Theatre | Native director/tier hooks |
| **Body & Weapon Presentation** | None (original camera/3rd person) | Eye-bridge anchor + head/neck/collar suppression + fixed body-yaw follow (optional katana/hand framing) | Full VRIK arms + weapon grips |

---

## 2. Target Pipeline Architecture & Data Flow

```mermaid
flowchart TD
    OXR_Wait["1. OpenXR Begin Cycle<br/>xrWaitFrame -> xrBeginFrame -> xrLocateViews + LocateHandPoses"] --> PoseLedger["2. Pose Ledger<br/>Assign monotonic poseId & stamp<br/>XrPosef[2], XrFovf[2], HandPose[2], eyeIndex (L/R)"]
    PoseLedger --> BridgeWrite["3. Layer 2 Bridge (SharedMem)<br/>Reads exact poseId & eyeIndex<br/>Engine-authoritative CutsceneState?"]
    BridgeWrite -->|Gameplay FPP| HookCam["via.Camera::get_ViewMatrix<br/>Write Head + EyeOffset[eyeIndex] + exact EyeWindow FOV"]
    BridgeWrite -->|Cutscene| TheatreCam["Stereo 3D Theatre Camera<br/>Left/Right IPD filming pose, no HMD lock-out"]
    HookCam --> GameRender["4. Game DX12 Render (1 Eye/Frame)<br/>No In-Game FrameGen, No RT Reflections<br/>Color (1080p) + Depth (100% or Jittered)"]
    TheatreCam --> GameRender
    GameRender --> Present["5. Present Hook (EffectiveSyncInterval=0)<br/>Bind rendered poseId + Barrier-tracked Color/Depth/UI"]
    Present --> DecideMode{"Authoritative State?"}
    DecideMode -->|Cutscene / Menu| TheatreDraw["Render Stereo 3D Curved Cinema Quad<br/>+ Live Tracking-Space Hand Laser"]
    DecideMode -->|FPP Gameplay| OSR["6. Clean-Room 4-Pass OSR Compute<br/>Clear/NearD -> 2x2 Splat (jitter-sub) -> Resolve (StillThere) -> 384px Mirror Inpaint"]
    OSR --> CopyOXR["7. Copy Eyes + Depth Swapchains<br/>Attach XrCompositionLayerDepthInfoKHR (exact nearZ/farZ)"]
    TheatreDraw --> CopyOXR
    CopyOXR --> EndFrame["8. xrEndFrame with EXACT Pose<br/>from Step 2 matching rendered pixels -> Quest 2 ATW/PTW"]
```

---

## 3. Core Component Designs

### 3.1 Authoritative Camera Hierarchy & Removal of Layer 1 Interference
* **Invariant:** When Layer 2 adapter (`IsExternalPluginConnected()`) reports `hasCameraPose == true` (`STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP` or `THEATER_2D`), `FrameCoordinator` MUST take `ViewMatrix`, `ProjectionMatrix`, `NearPlane`, `FarPlane`, and `GameTanHalfFov` directly from Layer 2 ABI (`StereixAdapterFrameOutput`) and **suspend `PageScanner` + `CameraDeltaTracker`**.
* **Why:** Eliminates the 31 `[CAM-LOCK-EVICT]` events, fake `90°` projection fallbacks, `camValid=0` dropouts (73.9% of transitions), and `m_stereoLostLatched` traps permanently.

### 3.2 Pose-Locked Frame Ledger (OpenXR Synchronization Redesign)
* Modeled conceptually on Project A's `ImagePoseLedger` (`include/Camera/ImagePoseLedger.hpp`) and Project B's cached `rendered[2]` (`code/bridge/session.h`):
  1. At the start of XR frame `K`, acquire `predictedDisplayTime`, `XrView views[2]`, and controller `aimPose`/`gripPose` **once**, assigning a monotonic `poseId`.
  2. Immediately publish `{poseId, eyeIndex = K & 1, headPose, eyePose[2], eyeFov[2], hands[2]}` to `VrPoseRig` **before** `Present` finishes and **before** `SubmitStereoFrame` / `CompositeVrLaserPointer` reads it.
  3. Propagate `poseId` into `StereixAdapterFrameInput` and read back `renderedPoseId` from `StereixAdapterFrameOutput` alongside the game's backbuffer.
  4. Pass the `poseId`'s original `XrPosef[2]` and `XrFovf[2]` to `xrEndFrame`—never mismatching `UpdateMotion`'s pose with a newer `Present`-time pose.
  5. **Menu Pointer Beam Fix:** Both `calHeadPose` and `hands[1].aimPose` come from the *same* `poseId` in head/stage space computed **before** `SubmitStereoFrame`. If right-hand tracking momentarily drops, freeze the last valid forward aim or fade out the emitter rather than spawning a laser from `{0.24, -0.34, -0.22}` behind the view.

### 3.3 True Stereo via Alternating-Eye OSR + `XR_KHR_composition_layer_depth`
* **Why Alternating-Eye OSR (Tier A) over Single-View Warp & Dual-View:**
  * Dual-view native rendering of Onimusha DX12 blows RTX 3050 6GB's `13.89 ms` budget.
  * Single-view 2.5D warp (`stereo_reprojection.hlsl`) lacks real parallax, opposite-eye history, and occludes thin geometry.
  * **1-Eye-Per-Frame OSR** draws the full scene **once per frame** from the actual Left eye (`frame % 2 == 0`) or Right eye (`frame % 2 == 1`) with real IPD horizontal offset in `via.Camera::get_ViewMatrix`.
* **Clean-Room 4-Pass OSR Contract (MIT-attributed principles from Project A `Osr.cpp`, zero code copied from GTAVXR):**
  1. `Clear`: Compute `NearD` (minimum Z / max reverse-Z over 4×4 texel neighborhood) to detect near foreground edges cleanly.
  2. `Splat`: Forward-splat both the current drawn eye and the opposite eye's previous frame (`HistoryDepth`) with **2×2 conservative footprints** and **TAA/DLSS jitter subtraction**, using `InterlockedMax` (reverse-Z) / `InterlockedMin` (std-Z).
  3. `Resolve`: Trace splatted depth candidates back into the current eye (`3%` relative depth tolerance, rejecting samples within `0.75 px` of `NearD` edges to avoid floating hand/katana outlines), then fall back to the opposite eye's previous frame **gated by `StillThere()`** (`z_drawn` agreement + `>= 1.0 m` near safety filter so moving hands/weapons never ghost).
  4. `Inpaint`: Mirror-fill remaining holes up to `384 px` (stepped strides) from the **farther** bounding pixel so foreground blades/hands never smear outward.
* **Depth Swapchain Submission:** Allocate per-eye `XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_BIT` swapchains (`D32_FLOAT`), copy/resolve depth (or OSR-reconstructed `OutDepth` for the synthesized eye), and chain `XrCompositionLayerDepthInfoKHR` with exact `nearZ` / `farZ` into `XrCompositionLayerProjectionView::next`.
* **TAA / Upscaler History Integrity under AER/OSR:** Because alternating Left/Right eye matrices jump by IPD (`~6.4 cm`) every frame, in-game TAA or DLSS motion rejection can ghost across eyes if motion vectors don't encode camera jump or if history blends across eyes. Target options (to validate in Phase 3): (a) disable TAA/DLSS (`FXAA` or off + full resolution / spatial FSR1) if RE Engine allows, or (b) evaluate RE Engine camera-cut / history-reset flag or per-eye DLSS/upscaler Streamline viewport splitting (Project A `EngineStereoDlss.cpp` pattern).

### 3.4 Engine-Authoritative Cutscenes & Stereo 3D Theatre
* Remove reliance on `camToHeadDist < 0.65m` (`closeup_cutscene_camera`) and naive `origFov < 33°` locking gameplay into 3rd-person during wall collisions or narrow combat zooms.
* Resolve Onimusha's true cutscene/event flags (`TimelineEventManager`, `MovieManager`, `CameraManager` active controller type hash, player control-locked flags) inside `stereix_re_bridge.cpp`.
* During genuine cutscenes: keep `finalStereo` healthy (or switch to a dedicated **Stereo 3D Floating Theatre** window fixed in tracking space with gentle eye separation rather than flat mono `cinema=1`), and never latch `m_stereoLostLatched` across transitions so exit back to gameplay restores 6DOF FPP in **1 frame**.

### 3.5 Body Alignment & Head/Neck/Weapon Framing
* Fix `ComputeBodyYawFollowStep` arguments (`followRateHz = 9.0–12.0f`, `maxTurnRadPerSec = 5.2f` / `~300°/s`, `triggerDeg = 8.0f`, `settleDeg = 2.0f < triggerDeg`), matching Project A `BodyYawFollow.cpp`.
* Apply body yaw *after* RE Engine's behavior/locomotion pass or feed virtual analog turn / facing quaternion consistently so `UpdateBehavior` does not reset it every frame.
* Anchor eye bridge cleanly at `EyeMidpoint` with smaller forward bias (`+0.03–0.05m` instead of `+0.09–0.155m`) + tighter 6DOF lean bounds (`±0.12m` XZ) and hide upper torso/collar/neck geometry when inside near-clip zone so fast turns never reveal a hollow headless body.

### 3.6 Quest 2 72 Hz Budget & Frame Pacing (RTX 3050 6GB Target)
* **Budget:** `13.89 ms` total frame time at 72 Hz (or stable `36 Hz -> 72 Hz` via Quest 2 ASW 2.0 / SpaceWarp *fed with `XrCompositionLayerDepthInfoKHR`* if GPU peaks exceed 13.89 ms in heavy combat).
* **Settings Baseline:** Disable in-game `FrameGenerationMode` and `RayTracingReflection`/`Transparent` in Onimusha's VR graphics profile; set resolution scale ladder (`0.75×` to `0.85×` of `1824x1872` -> `~1368x1404`–`1552x1592` per eye) rather than upscaling a `854x480` image into `1824x1872`.
* **Eliminate Sync Overhead:** Replace 32 individual `CopyTextureRegion` UI readbacks per frame with a single 32×1 compute/copy gather (or run once every 4–8 frames), fix the `16 ms` wait stall in `OpenXRFrameSubmitter::ConsumePacedFrameState`, and log per-frame CPU/GPU/OpenXR timing stats to `vrinject.log`.

---

## 4. Preserve vs. Redesign Matrix

| Keep & Preserve (Sound Foundations) | Redesign / Replace |
| :--- | :--- |
| `HookManager` unified MinHook lifecycle (`BUG-01/02`) | `FrameCoordinator` camera authority (stop Layer 1 overriding Layer 2) |
| `DX12BarrierBridge`, `Dx12DescriptorTracker`, `DX12DredDiagnostics` (0 device removals in 44k frames) | `OpenXRFrameSubmitter` pose pairing + add `XrCompositionLayerDepthInfoKHR` + remove 16ms stall |
| `OpenXRRuntimeManager` & `OpenXRSwapchainManager` format negotiation (`BUG-12/15`) | `stereo_reprojection.hlsl` FOV stretch (`ComputeEffectiveGameTan`) + post-warp CAS |
| `XInputGetCapabilities` virtual VR Touch gamepad (`InputHook`) | `DX12OsrReconstructor` + `osr_stereo.hlsl` -> real Alternating-Eye 4-pass OSR |
| `DX12UiSurfaceBridge` + `VrHudPresentation` + 3D Laser shader primitives | `FrameCoordinator` `SubmitStereoFrame` vs `PoseRig::PublishFrame` ordering (fix laser & pose lag) |
| `ConfigManager` per-game profile isolation + `srgbCorrection: false` universal default (`BUG-18/21`) | `stereix_re_bridge` body-yaw parameters/timing, forward offset, and geometric cutscene heuristics |
| `DX12GpuProfiler` & `FrameTimingManager` (already compute metrics in memory) | Wire their metrics to compact disk telemetry in `vrinject.log` |
