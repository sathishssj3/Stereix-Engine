# STEREIX Meta Quest 2 VR Validation Matrix

**Target Hardware & Runtime Baseline:**
* **HMD:** Physical Meta Quest 2 via Meta Horizon Link (USB Link / stable 5 GHz Air Link)
* **OpenXR Runtime:** Meta OpenXR (`C:\Program Files\Meta Horizon\Support\oculus-runtime\oculus_openxr_64.json`)
* **Target Refresh Rate:** `72.0 Hz` (`13.89 ms` compositor period)
* **Test PC:** Windows 11 x64, Core i5-13450HX, NVIDIA RTX 3050 6GB Laptop GPU
* **Target Game:** *Onimusha: Way of the Sword* (`v1.0.1.0`) with STEREIX `vrinject.dll` + `stereix_re_bridge.dll`

> [!IMPORTANT]
> **Measurement Prerequisite:** In `v0.1.169`, `FrameTimingManager` (per-frame FPS/variance/drops), `DX12GpuProfiler` (`gpuStereoPassMs`), `VrCpuProfiler` (`cpuFrameMs`), `predictedDisplayTime`, and full per-frame camera/pose matrices exist only in memory (`docs/testing/onimusha_first_person_vr_diagnostic_capture.md` §5.1). **Phase 1 MUST add structured `[PERF-DIAG]` / per-frame ring-summary logging to `%LOCALAPPDATA%\VRInject\vrinject.log`** (and wall-clock correlation via `re2_framework_log.txt` for `[StereixRE]`) before numeric CPU/GPU/drop metrics can be certified. Zero test results may ever be claimed without fresh Quest 2 log capture + mirror video evidence.

---

## 1. Standard Pre-Test Setup & Artifact Collection

1. **Archive prior logs** before launching the game (`vrinject.log`, `re_bridge.log`, `re2_framework_log.txt`, `latest_session.log`).
2. **Verify `config.ini` & `vrinject.json` baseline** (`api: DX12`, `engine: REEngine`, `srgbCorrection` explicit, graphics preset recorded — e.g., Phase 1–2 baseline vs Phase 3–6 clean VR profile with `FrameGenerationMode=Off`, `RayTracing=Off`).
3. **Confirm Quest 2 live connection** in Meta Service log (`IsDetected=1`, `IsReady=1`, refresh `72.0 Hz`) and record exact wall-clock start `T0` + capture Oculus Mirror / OBS side-by-side recording.
4. **Collect all 4 logs immediately on exit** before relaunching.

---

## 2. Repeatable Physical Meta Quest 2 Test Suite (12 Tests)

| ID | Test Name | Setup & In-Game Scene | Exact Operator Action | Primary Telemetry Channels | Quantitative Pass / Fail Criteria |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **T01** | **Stationary headset test** | Outdoor shrine/street scene with near post (`~1 m`), midground NPC/building (`~5 m`), sky (`far`) | Rest Quest 2 motionless or hold head completely still looking straight ahead for `15 s`; hands neutral | `[STEREO-DIAG]`, `[OXR-DIAG]`, `[PERF-DIAG]`, `[FPP-DIAG]`, mirror capture | **PASS:** Stereo valid `100%`, Depth valid `100%`, Cam valid `100%`, OSR active `100%`; zero flicker/shimmer in stationary pixels; `0` OpenXR warnings; `FPS >= 70` (or locked 36/72 ASW); `bodyYaw residual <= 5°`. |
| **T02** | **Slow head rotation** | Same outdoor scene, gameplay control active | Smoothly sweep head Left `45°` -> Right `45°` -> Up `30°` -> Down `30°` at `~15–20°/s` for `15 s` | `[BODY-YAW-DIAG]`, `[OXR-DIAG]`, `[HUD-MGR-DIAG]`, `[PERF-DIAG]` | **PASS:** Cam/Stereo/Depth valid `100%`; `0` `[CAM-LOCK-EVICT]`; zero background-swim or world rubber-banding; HUD moves smoothly past deadzone without snapping; `\|bodyYaw residual\| <= 15°`. |
| **T03** | **Medium head rotation** | Open area with vertical pillars & trees | Turn head briskly `±60°` at `~45–60°/s` continuously for `15 s` | `[PERF-DIAG]`, `[STEREO-DIAG]`, `[BODY-YAW-DIAG]`, OSR debug/mirror | **PASS:** `0` dropped frames from pose mismatch; `0` OpenXR `xrEndFrame` errors; vertical edges remain straight without ATW tear or double image; `\|bodyYaw residual\| <= 20°` settling to `< 8°` within `0.3 s`. |
| **T04** | **Fast head rotation** | Open courtyard near combat/buildings | Snap head quickly `±90°` at `~120–180°/s` (5 repetitions over `15 s`) | `[PERF-DIAG]` (p95/p99, dropped frames), `[BODY-YAW-DIAG]`, `[STEREO-DIAG]` | **PASS:** Stereo & Cam remain valid `100%`; zero headless-neck/collar flash; `\|bodyYaw residual\|` recovers `< 15°` within `<= 250 ms`; `p99 frame <= 20 ms` (or `<= 27.8 ms` if locked ASW); `0` black border tearing beyond lens edge. |
| **T05** | **Walking & turning** | Village path with tight alley corners & walls | Walk forward `10 s`, strafe around corner, brush near wall (`< 0.8 m`), do smooth & snap right-stick turns for `20 s` | `[CAM-MODE-DIAG]`, `[SKIP-DIAG]`, `[STEREO-DIAG]`, `[BODY-YAW-DIAG]` | **PASS:** `0` false switches to 3rd person or Theatre (`closeup_cutscene_camera` must NOT trigger near walls); locomotion direction matches head-led body facing (`< 15°`); zero anchor lag behind body; `>= 99%` stereo/depth validity. |
| **T06** | **Near/far object inspection** | Stand `0.35 m–0.5 m` from wooden barrel/door/NPC with `20 m+` vista behind | Lean toward barrel (`0.4 m`), pan gaze from barrel edge to distant roof/sky for `15 s` | `[OXR-DIAG]`, `[CAM-DIAG]` (`near`/`far`/IPD), mirror L vs R eye capture | **PASS:** Clear measurable binocular parallax between `0.4 m` foreground and `20 m` background; no "cardboard diorama / tiny world" `2×` zoom; `nearPlane <= 0.08 m` avoids clipping barrel; foreground outline does NOT double-ghost onto distant wall. |
| **T07** | **Enemy & weapon inspection** | Active enemy encounter (1–3 enemies) | Trigger enemy lock-on, draw katana, block/parry, perform 5 slashes, approach enemy within `1.0 m` for `20 s` | `[CAM-MODE-DIAG]`, `[STEREO-DIAG]`, `[HUD-MGR-DIAG]`, `[PERF-DIAG]` | **PASS:** Enemy lock-on NEVER ejects FPP into cutscene/3rd person; fast katana swings show zero double/ghosted blade from OSR `StillThere`; combat HUD stays legible without duplicates; `FPS >= 68` avg (or locked 36/72 ASW). |
| **T08** | **Hand/body visibility** | Neutral gameplay stance + sword drawn | Look straight down (`-70°`), look left/right over shoulders, spin `180°`, observe arms/gauntlets/katana for `15 s` | `[MESH-DIAG]`, `[POS-DIAG]`, `[BODY-YAW-DIAG]`, mirror capture | **PASS:** Head/hair/neck/hollow collar completely hidden (`0` inside-head geometry clips); upper torso follows camera cleanly; katana grip & gauntlets remain properly framed inside lower-front view rather than cut at tip only. |
| **T09** | **Grass & object-edge inspection** | Rainy village grass patch, wooden fence slats, enemy silhouettes, rain particles | Stand `1 m` from dense grass & fence; sway head slowly side-to-side `±25 cm` for `15 s` | `[DEPTH-DIAG]` (res/format), `[STEREO-DIAG]`, side-by-side lossless screenshot | **PASS:** Grass blades, fence slats, and blade edges render crisply without dark CAS ringing, blocky `854x480` staircase crawls, or smearing into sky; both eyes agree on specular/foliage motion without cross-eye blur. |
| **T10** | **Gameplay-to-cutscene transition** | Approach dialogue/story trigger during active gameplay | Play normally until cutscene / scripted event starts; observe entry transition (`10–15 s`) | `[CAM-MODE-DIAG]`, `[MENU-QUAD]`, `[FPV]`, `[PERF-DIAG]` | **PASS:** Transitions deterministically on engine cutscene signal (`<= 2 frames` delay); presents clean Stereo 3D Theatre / cutscene view without headset trapped inside character head; `0` crashes or DXGI device hangs. |
| **T11** | **Cutscene-to-gameplay restoration** | Continue immediately from `T10` until player regains control | Wait for cutscene end, immediately walk and turn head for `15 s`; test both short dialogue & full movie cutscene | `[CAM-MODE-DIAG]`, `[FPV]`, `[STEREO-DIAG]`, `[MENU-QUAD]` | **PASS:** Exits Theatre cleanly within `<= 0.5 s` of control return; immediately restores full **6DOF stereo OSR FPP** (NEVER trapped in flat-screen `latchedLost=1` or stuck in 3rd-person); body & hands re-align smoothly. |
| **T12** | **Extended gameplay stability** | Continuous play across shrine + village + combat + multiple menus/cutscenes | Play `15–20 min` continuously (`> 60,000` frames at 72 Hz) | `[PERF-DIAG]`, `[DX12DredDiagnostics]`, `[STEREO-DIAG]`, `[CAM-LOCK-EVICT]` | **PASS:** Mean `FPS >= 68` (native 72 Hz target) or steady `36.0` (ASW); frame-time variance SD `< 2.5 ms`; dropped frames `< 1.0%`; VRAM growth plateau `< 85%` DXGI dedicated budget (no minute-19 drop to `17.5 FPS`); `0` DXGI errors/device removals; Stereo & Cam valid `>= 99%` during gameplay. |
| **T13** | **VR Menu Pointer & Input** *(Bonus verification for RC-9)* | Open in-game Pause Menu + STEREIX In-Headset Overlay (`L3+R3`) | Point right Touch controller left/right/up/down and click menu options | `VrPoseRig`, `[MENU-QUAD]`, mirror capture | **PASS:** Laser beam visually originates directly from right Quest 2 controller tip (never from behind back); impact dot aligns with cursor hover within `<= 1.5°`; trigger clicks reliably without sticking. |

---

## 3. Mandatory Telemetry Metrics Checksheet (Every Test Sign-Off Must Record All 10)

Every validation run for Phases 1–6 is **incomplete** unless it logs and reports all 10 metrics below from the captured bundle:

1. **Average & Minimum FPS** (computed from `[PERF-DIAG]` frame delta histograms, NOT hardcoded `[STATUS]` string)
2. **CPU Frame Time (`cpuFrameMs`)** (mean, p95, max — isolating RE bridge + `FrameCoordinator` overhead)
3. **GPU Frame Time (`gpuStereoPassMs` & total DX12 frame GPU ms)** (mean, p95, max)
4. **Frame-Time Variance** (standard deviation in `ms`, p95–p50 spread, `>13.89 ms` deadline miss rate)
5. **OpenXR / Runtime Dropped Frames** (`RecordFrameDropped()` + runtime `predictedDisplayPeriod` skips — distinct from DSV `resolveNotReadableDrops`)
6. **Stereo Validity %** (`finalStereo=1` and `osrExec=1` % across active gameplay frames)
7. **Camera Validity %** (`camValid=1` % and `[CAM-LOCK-EVICT]` count — must be `100%` / `0` with Layer 2 active)
8. **OpenXR Submission Warnings** (`xrWaitFrame`, `xrBeginFrame`, `xrLocateViews`, `xrEndFrame`, `XrCompositionLayerDepthInfoKHR` error/fallback counts)
9. **Depth Validity % & Resource Health** (`depthValid=1` %, barrier tracked state known %, `DENY_SHADER_RESOURCE` drops, aliasing events)
10. **Head/Body Alignment Metrics** (`[BODY-YAW-DIAG]` mean/max `|residual|` °, recovery time ms after `90°`/`180°` turn, `spineTwist` saturation count)
