# STEREIX Engine — Production Architecture & Implementation Plan (v0.4)

**Status:** Authoritative production architecture, security specification, and phased delivery plan (supersedes earlier v1/v2/v3 drafts as well as legacy roadmap files in `docs/planning/` and `docs/brain_artifacts/`).  
**Companion Documents:**
- [`docs/ecosystem_research_index.md`](./ecosystem_research_index.md) — 31-repository technical/licensing audit, **License Firewall**, and clean-room integration index
- [`docs/guides/VALIDATION_CRITERIA.md`](./guides/VALIDATION_CRITERIA.md) — 30-day real-headset **GO / ITERATE / KILL** validation gate thresholds
- [`docs/project_memory.md`](./project_memory.md) — permanent audit invariants (`BUG-*`, `DEAD-*`, `QUAL-*`)
- [`docs/coupling_budget.txt`](./coupling_budget.txt) — architectural coupling ratchets enforced by `scripts/check_coupling.ps1`

> [!NOTE]
> **Notation:** `✅ Verified in repo` · `🔍 Exists — inspect internals at slice kickoff` · `🆕 New in v0.4`.

---

## 0. Verified Phase 0 Baseline (2026-12-08 Audit)

| Area | Verified State | Evidence / Exact Location |
| :--- | :--- | :--- |
| **Full Release Build** | ✅ **117** `.vcxproj` targets built, **0** errors, **0** compiler/linker warnings, **78 `MSB8028` warnings** (shared intermediate dirs) | `cmake --build build --config Release` |
| **Full CTest Suite** | ✅ **100/100 Passed**, **0 Failed**, **0 Not Run** (`79.15 s`); `test_openxr_dx12_swapchain` & `test_stereo_visual` standalone `main()` harnesses excluded in `Testing.cmake` | `ctest --test-dir build -C Release --output-on-failure` |
| **Coupling Ratchets** | ✅ `FrameCoordinator 49/50` · `Singletons 23/39` · `Hardcoded game names 0/1` · `Registered CTest targets 100/75` | `scripts/check_coupling.ps1` |
| **Workspace Secrets & Hygiene** | ✅ `scripts/ota_signing_key.pem`, `.env`, `.dev.vars`, `waitlist-subscribers.{csv,json}` are untracked & `.gitignore`d, **but sit in an AI-agent workspace -> treat as potentially exposed & rotate**; 3 duplicate ONNX/DirectML dirs (`deps/`, `external/`, `onnx_dml/`); 2 tracked binaries (`updates/vr-inject-cli.exe`, `updates/vrinject.dll`) | Phase 0 Security Audit |
| **Elevated CLI Bypass Surface** | ✅ Release build still parses `--dll`, `--allow-unverified-hotfix`, and `--job-file` JSON equivalents (`"dllPath"`, `"allowUnverifiedHotfix"`); `ValidateAuthToken` checks syntax/entropy only; `IsAllowedCallerImagePath` matches `electron.exe`/`node.exe`/`stereix engine.exe` by **basename from any directory** | [`stereix-client/src/injector/main.cpp`](../stereix-client/src/injector/main.cpp), [`injector_security.h`](../stereix-client/src/injector/injector_security.h) |
| **Anti-Cheat Scan Gap** | ✅ Current injector only scans a 9-item global process list (containing a dead `beservice.dll` entry that can never match `TH32CS_SNAPPROCESS` executables) and misses target files, AC drivers/services, and per-launch re-eval guarantees | [`main.cpp#L734-L762`](../stereix-client/src/injector/main.cpp#L734-L762) |
| **OTA Update Gaps** | ✅ Ed25519 signature check exists, but lacks persisted `highestVersion` anti-rollback, `expiresAt` anti-freeze, `keys.json` root key delegation, and atomic swap/rollback | [`updateManager.ts`](../stereix-client/launcher/electron/updateManager.ts) |
| **GPU Validation Layers** | ⏸️ **Not yet verified in Release run** — must be validated in Debug + WARP/SwiftShader CI before GO | Phase 0 Report |

---

## 1. Seven Core Production Principles

1. **Never Break the Game (Fail Safe):** Any fault (hook error, adapter fault, VRAM spike, tracking loss, DXGI device removed) degrades cleanly down the stereo ladder (`T0/T1 -> T2 -> T3 -> T4 Mono`), never to a black screen or crashed process. Every `SubmitStereoFrame` path MUST support `T4 Mono`.
2. **Evidence Over Claims:** Every supported game, adapter capability, and stereo tier maps to real-headset evidence keyed to `(mainExeSha256 + mainExeFileSize)`. Report **4 separate counts** (`Verified T0/T1`, `Verified T2`, `Verified T3`, `Untested`) — never one combined number.
3. **Least Privilege & Zero Game Mutation:** Admin runs only when strictly required and exits immediately; never overwrite or patch base game archives (following `ArchiveXL`/`TweakXL` runtime-virtualization discipline).
4. **Six Strict Versioned Contracts:** All cross-process and cross-layer boundaries use additive versioned schemas/ABIs that are validated in CI and fuzzed.
5. **Reuse Before Rewrite:** Extend proven existing modules (`PacingThreadLoop`, `adaptive_quality_controller`, `asw_manager`, `runtime_health`, `HookManager`, 4-module hand stack) instead of adding duplicate subsystems. Keep `FrameCoordinator` coupling degree `<= 50`.
6. **Strict License Firewall:** Only **MIT / BSD / Apache-2.0 / zlib** code may link into STEREIX (`OpenXR-SDK-Source`, `MinHook`, `DirectX-Headers`, `Vulkan-Headers`, optional `JoltPhysics`, optional `steam-audio`). **Zero code** may ever be copied or modified from **All-Rights-Reserved** (`UEVR` core) or **GPL-3.0** (`SpecialK`, `OFXR-Bridge`, `UUVR`, `PortXR`, `OpenVR-InputEmulator`, `CyberEngineTweaks`, `WolvenKit`) projects. Use clean-room specifications + runtime coexistence/refusal only (see [`docs/ecosystem_research_index.md`](./ecosystem_research_index.md)).
7. **Security & Reliability Decide Sequencing:** Hold the 30-day validation clock until **M0–M4** close security, crash triage, stage telemetry, and DX12 stereo stability.

---

## 2. Clean 3-Layer Feature Responsibility Split

| Common to All Games & GPUs (Layer 1 — Zero Game Names) | Per Engine Family (Layer 2 — Build Once Per Engine) | Per Game Build (Layer 3 — Signed/Validated JSON Only) |
| :--- | :--- | :--- |
| DX11/DX12/Vulkan hooks, `DxgiLatencyPacer`, ReShade-grade depth heuristics | True per-eye geometry rendering (`T0` Native Stereo / `T1` Synchronized Sequential / `T2` AER) | Build identity (`mainExeSha256` + `mainExeFileSize`) |
| `T3` OSR stereo + `T4` Mono fallback + DX12 Tier-2 VRS FFR | 6DOF camera read/write & zero-bob FPP attachment | Depth conventions, matrix layout, HUD/cutscene rules |
| Two-clock OpenXR presenter (`XR_KHR_composition_layer_depth` + `XR_FB_space_warp`) | Head/hair skeleton & mesh hiding | Required in-game settings (`TAA=Off`, `MotionBlur=Off`) |
| UI/HUD surface isolation, pause/cinema mode, laser pointers, 5-tab settings UI | HUD isolation/restoration & cutscene hints | Weapon/grip offsets, motion-combat bindings |
| 4-module hand stack + opt-in **Motion-Combat Mode A** (gestures -> input actions) + `PoseOffsetRig` | Confirmed object grab/use & **Combat Mode B/C** (gun socket/muzzle, physics blade proxy) | Truthful per-flag status (`verified` / `experimental` / `unsupported`) |
| Per-launch anti-cheat/conflict gate, MMF flight recorder, 2-strike Safe Mode, enum telemetry | Optional spatial audio listener sync (`steam-audio`) | Attached real-headset evidence record paths |

---

## 3. Production System Architecture

### 3.1 Process & Trust Boundaries (3 Processes, Unprivileged Supervisor)

```mermaid
flowchart TD
    subgraph USER["Unprivileged User Space (Electron Launcher)"]
        UI["Launcher UI + Profile Library + OpenXR Probe"]
        SUP["Session Supervisor: Atomic Marker, Exit Triage, Strikes, Safe Mode"]
        OTA["TUF-Lite Updater: keys.json, Anti-Rollback, Atomic Swap"]
    end

    subgraph ELEV["Privileged Broker (vr-inject-cli.exe — Minimal Surface, Exits Immediately)"]
        GATE["Every-Launch Gate: Kill-Switch -> Anti-Cheat -> Conflict/Layer Check -> Native-VR -> Ack"]
        PIN["Hard-Pinned Sibling vrinject.dll SHA-256 Only (Zero Release Overrides)"]
    end

    subgraph GAME["Target Game Process"]
        L1["Layer 1 Universal Core (vrinject.dll): Two-Clock Engine + Quality/VRS + Depth/HUD"]
        L2["Layer 2 Adapter DLL (Optional, C ABI v2 + 3-Fault Circuit Breaker)"]
        SIDE["Decoupled Side Modules: Hands + BIMOS Proxy | Opt. JoltPhysics | Opt. Steam Audio"]
        MMF["Flight Recorder (Memory-Mapped Breadcrumb File)"]
    end

    UI -->|"ACL Named Pipe (User SID DACL + 256-bit Nonce + Authenticode Caller Check)"| GATE
    GATE --> PIN
    PIN -->|"Inject verified sibling DLL only"| L1
    L1 <-->|"C ABI v2 (POD only)"| L2
    L1 --- SIDE
    L1 --> MMF
    SUP -->|"Watch Game PID + Read Breadcrumb on Exit"| MMF
```

**Key Architectural Improvements in v0.4:**
- **Supervisor inside Unprivileged Launcher:** Moving crash detection and Safe Mode tracking into the already-resident Electron launcher shrinks the elevated broker (`vr-inject-cli.exe`) to a short-lived single-shot validator + injector that exits immediately.
- **Elevation-on-Demand (`M1.7` Spike):** Standard non-elevated single-player games do not require UAC elevation if `vrinject.dll` resolves its support DLLs (`onnxruntime.dll`, `DirectML.dll`) from its own verified directory via `AddDllDirectory` + delay-load rather than copying into `Program Files`. Admin runs only when injecting elevated titles or deploying proxy DLLs.
- **MMF Flight Recorder (`🆕`):** `vrinject.dll` updates a fixed-size memory-mapped struct (last stage, GPU device-removed `HRESULT`, active feature bitmask, `framePoseId`). Because the OS retains the mapping when a game hard-crashes or TDRs, the Supervisor knows the exact crash stage without parsing multi-MB logs.
- **Embedded OpenXR Capability Probe (`openxr-explorer` MIT pattern, `🆕`):** Queries active OpenXR runtime name, version, and extensions (`XR_KHR_composition_layer_depth`, `XR_EXT_hand_tracking`, `XR_FB_space_warp`, foveation) into Diagnostics Bundles and Evidence Records.

---

### 3.2 Every-Launch Safety, Anti-Cheat & Coexistence Gate

```mermaid
stateDiagram-v2
    [*] --> Fingerprint
    Fingerprint --> KillSwitch: "buildKey = sha256 + size"
    KillSwitch --> Refused: "revoked or corrupt/tampered policy"
    KillSwitch --> AntiCheat: "policy valid"
    AntiCheat --> Refused: "positive AC signal (Tier 2/3)"
    AntiCheat --> ConflictAndLayers: "clean on this launch"
    ConflictAndLayers --> Refused: "dual VR injector loaded"
    ConflictAndLayers --> NativeVR: "safe (log active OpenXR layers)"
    NativeVR --> SkipAlreadyVR: "game owns XR session"
    NativeVR --> ProfileCheck: "no game XR session"
    ProfileCheck --> AckPrompt: "Untested buildKey"
    ProfileCheck --> SafeModeCheck: "Profiled buildKey"
    AckPrompt --> SafeModeCheck: "user ack stored for buildKey"
    SafeModeCheck --> Inject
    Inject --> [*]
    Refused --> [*]
    SkipAlreadyVR --> [*]
```

| Gate Stage | Mandatory Mechanism & Closing of Phase 0 Audit Gaps |
| :--- | :--- |
| **1. Signed Offline Kill-Switch** | Reads `stereix-client/policy/killswitch.json` verified against a **pinned Ed25519 public key** (delegated via `keys.json`) and valid `expiresAt` ceiling. If the policy file is missing or slightly stale offline, keep the last verified copy with a warning badge; if the file is **corrupted, malformed, or fails signature verification -> fail closed** for the blocked check and refuse injection with an explicit user error. |
| **2. Per-Launch Anti-Cheat Gate (Default-Deny)** | **MANDATORY INVARIANT: Anti-cheat scanning MUST re-run on EVERY launch — even for previously acknowledged `Untested` titles or verified profiles** (a game patch can add anti-cheat at any time). Inspects three signals: **(a)** game install directory (`EasyAntiCheat/`, `BattlEye/`, known AC `.sys`/bootstrapper binaries), **(b)** active Windows AC services & kernel drivers (`EasyAntiCheat`, `BEService`, `vgk`, `RICOCHET`), **(c)** target process modules & imports *(replacing the broken global `beservice.dll` process-name check)*. **Tier 3** (kernel/multiplayer-enforced AC such as Vanguard/RICOCHET/online-only EAC/BE) = **non-overridable block**. **Tier 2** (hybrid titles with genuine offline mode) = **blocked by default** unless machine-verifiable offline proof passes (verified offline launch args + AC driver/service confirmed inactive + network/multiplayer module absent). |
| **3. Data-Driven Conflict Refusal & Layer Coexistence** | Reads signed `stereix-client/policy/known_vr_injectors.json` both **pre-injection** (CLI module scan) and **post-load** (`vrinject.dll`): **Hard-Refuse** conflicting VR injectors (`UEVRBackend.dll`, `UUVR` / BepInEx VR plugins, `PortXR`). **Coexist-Aware** for OpenXR API layers (`OFXR-Bridge`, `OpenXR-Toolkit`) and overlay/hook toolkits (`SpecialK`, `ReShade`, `CyberEngineTweaks`): detect presence, automatically disable overlapping STEREIX frame synthesis / VRS foveation so zero double-warping or crash happens, and surface a clear note in Diagnostics. |
| **4. Game-Owned Native-VR Detection** | **NEVER refuse solely because `openxr_loader.dll` or `openvr_api.dll` exists on disk or in the process** (many flat/optional-VR games ship them unused). Instead: when injecting at startup, place lightweight hooks on the **game's own loader module** (`xrCreateSession` / `VR_InitInternal`) — completely isolated from STEREIX's statically linked OpenXR loader so STEREIX never false-triggers on itself — and cleanly exit with `"already VR, skipping injection"` if the game creates its own session. When attaching late to an already-running process where both loader + runtime client DLLs are loaded without our startup hook, prompt the user rather than colliding silently. |
| **5. Untested Acknowledgment & Safe Mode** | If zero positive AC signals exist and no verified profile matches `(mainExeSha256, mainExeFileSize)`, classify as **`Untested`** and require a **one-time explicit user acknowledgment** per `buildKey` (*"Single-player only, no anti-cheat detected"* — still re-running Stage 2 on every launch). Apply Safe Mode overrides (`T3/T4` only, AI/L2/Hands/Combat/VRS/Audio off) whenever 2 strikes are recorded. |

---

### 3.3 Two-Clock In-Game Rendering Pipeline (`DxgiLatencyPacer` + VRS + ReShade Depth)

```mermaid
flowchart LR
    subgraph C1["Clock 1: Game Render Thread (Never Blocks on HMD VSync)"]
        PACE["DxgiLatencyPacer (Clean-Room Flip Model + Waitable Swapchain Start-of-Frame Wait)"]
        HOOK["Thin DX11/DX12/VK Present Hook (MinHook)"]
        DEPTH["Generic Depth Discovery (ReShade BSD-3 Copy-Before-Clear + Draw-Call Heuristics)"]
        UI["UI / HUD Surface Isolator"]
        MB["Lock-Free Latest-Frame Mailbox (Immutable FrameSnapshot)"]
        PACE --> HOOK --> DEPTH --> UI --> MB
    end

    subgraph C2["Clock 2: OpenXR Presenter Thread (xrWaitFrame Loop)"]
        PICK["Pull Newest Snapshot + Monotonic framePoseId"]
        TIER["StereoStrategy (T0 Native | T1 Sync Seq | T2 AER | T3 OSR | T4 Mono)"]
        VRS["DX12 Tier-2 VRS Fixed Foveated Rendering (OpenXR-Toolkit MIT Pattern)"]
        WARP["Pose Warp (Suppressed if Runtime ASW or OFXR-Bridge Active)"]
        SUB["Submit Projection + XR_KHR_composition_layer_depth + XR_FB_space_warp"]
        PICK --> TIER --> VRS --> WARP --> SUB
    end

    MB --> PICK
    QC["Closed-Loop Quality Controller (p95 Frame Time + DXGI VRAM Guard)"] --> TIER
    QC --> VRS
```

- **Reuse Existing Pacing Thread:** Evolve `PacingThreadLoop` (`openxr_frame_submitter.cpp#L90`) and `ConsumePacedFrameState` (`#L127`) into Clock 2 rather than spawning another thread.
- **Clean-Room Latency Pacing (`DxgiLatencyPacer`, `🆕`):** Upgrade legacy Blt swapchains to `DXGI_SWAP_EFFECT_FLIP_DISCARD`, enable `DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT`, set `SetMaximumFrameLatency(1..2)`, and move the queue wait to frame start (`WaitForSingleObjectEx`) so controller/head poses sample immediately before scene draw (`0` stale queued frames).
- **Zero Double-Warping (`asw_manager`):** Suppress STEREIX ASW synthesis automatically whenever Oculus ASW, SteamVR Motion Smoothing, VDXR SSW, or `OFXR-Bridge` is active.

---

### 3.4 Stereo Tier Ladder (`T0–T4`) & VRS-First Quality Controller

| Tier | Stereo Mode | Requirements | Known Visual / Perf Trade-Off |
| :---: | :--- | :--- | :--- |
| **T0** | **Native Stereo** (simultaneous dual-eye) | Verified Layer 2 Adapter | Engine culling or shadow-cascade quirks |
| **T1** | **Synchronized Sequential** (both eyes in 1 engine tick, simulation frozen between eyes) | Verified Layer 2 Adapter (`STEREIX_CAP_SYNC_SEQUENTIAL`) | ~2x scene GPU cost, TAA/MotionBlur off required; **ghost-free true geometry** |
| **T2** | **AER** (Alternate-Eye Rendering) | Layer 2 Adapter or Trusted Camera | Halved per-eye rate, motion ghosting, TAA/DLSS temporal mismatch |
| **T3** | **Depth Reprojection / OSR** | Universal Layer 1 (Copy-Before-Clear Depth + Anti-Halo Shader) | Edge halos & disocclusion fill (mitigated, not true geometry) |
| **T4** | **Mono / Virtual Cinema** | Universal Layer 1 | Zero stereo depth; **guaranteed crash-safe fallback** |

**Closed-Loop Quality Controller Policy (`adaptive_quality_controller`, starting numbers — tune on hardware):**
1. **Initial Tier:** Highest verified profile tier matching GPU DXGI VRAM class (`< 6 GiB` Tight / `< 10 GiB` Mid / `>= 10 GiB` High).
2. **VRS-First Step-Down** when `p95 > 90%` budget (`11.1 ms` @ 90 Hz / `13.9 ms` @ 72 Hz) over `120 frames` OR DXGI VRAM budget trips:
   - *Step 1:* Enable/tighten **DX12 Tier-2 VRS Fixed Foveated Rendering** (`OpenXR-Toolkit` MIT pattern, yielding ~15–30% GPU margin on 6 GB cards while keeping stereo fidelity intact).
   - *Step 2:* Trim render resolution scale down to profile minimum floor.
   - *Step 3:* Drop 1 stereo tier (`T0/T1 -> T2 -> T3 -> T4 Mono`). Force 8-bit formats / low-VRAM OSR on hard VRAM ceiling.
3. **Step-Up Hysteresis:** Only promote back after `10 s` continuously below `70%` budget with `5 s` minimum dwell per state.

---

### 3.5 Module Map — Reuse vs. New (Coupling `FrameCoordinator <= 50`)

> [!IMPORTANT]
> Two repo constraints govern new files:
> 1. Root [`.gitignore#L165`](../.gitignore#L165) ignores all `data/` directories — signed policy JSONs MUST live in **`stereix-client/policy/`**, never `data/`.
> 2. CMake `CONFIGURE_DEPENDS` globs only auto-pick up `.cpp` files in **existing** source directories (`src/core`, `src/injector`, `src/vr`, `src/rendering`, `src/openxr`, `src/ui`). Keep new `.cpp` files inside existing subdirectories unless explicitly updating `CMakeLists.txt`.

| Subsystem | Repo Target Path | Strategy |
| :--- | :--- | :--- |
| Pure Launch Gate | `stereix-client/src/injector/launch_gate.{h,cpp}` | `🆕` Extract pure testable logic from `main.cpp` |
| Signed Policy Files | `stereix-client/policy/*.json` | `🆕` Outside `.gitignore`'d `data/` |
| Launcher Supervisor, Strikes & Safe Mode | `stereix-client/launcher/electron/supervisor.ts`, `safeModeStore.ts` | `🆕` Unprivileged resident watchdog |
| Build Fingerprint Cache | `stereix-client/launcher/electron/buildFingerprint.ts` | `🆕` Cached `(path, size, mtime) -> sha256:size` |
| MMF Flight Recorder | `stereix-client/src/core/flight_recorder.{h,cpp}` | `🆕` Crash-surviving stage breadcrumb |
| Stage Telemetry | `stereix-client/src/core/stage_telemetry.{h,cpp}` | `🆕` Reuses 🔍 `runtime_health` & `diagnostic_context` |
| TUF-Lite OTA v2 | `stereix-client/launcher/electron/updateManager.ts`, `scripts/sync_assets.js` | `✅` Extend existing verifier & manifest pipeline |
| Presenter, Mailbox & OpenXR Layers | `stereix-client/src/openxr/openxr_frame_submitter.cpp`, `src/vr/asw_manager.*` | `🔍` Evolve `PacingThreadLoop` (`FrameCoordinator <= 50`) |
| Latency Pacer & Quality/VRS Controller | `stereix-client/src/rendering/dxgi_latency_pacer.{h,cpp}`, `adaptive_quality_controller.h` | `🆕` + extend `adaptive_quality_controller` |
| ReShade-Grade Depth Heuristics | `stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp` + VK tracker | `✅` Extend depth discovery with copy-before-clear |
| C ABI v2 + v1 Shim + Circuit Breaker | `stereix-client/include/stereix/engine_adapter_abi.h`, `stereix_re_bridge.cpp` | `✅` Additive `v2` header + `v1` shim + 3-fault breaker |
| Hand Stack + `BIMOS` Proxy + Opt. `JoltPhysics` | `stereix-client/src/vr/hand_*`, `motion_combat_recognizer.{h,cpp}`, opt. Jolt worker | `✅` 4 hand modules done; add Mode A + `BIMOS`/`Jolt` |
| Spatial Audio Side Module (`steam-audio`) | `stereix-client/src/vr/spatial_audio_bridge.{h,cpp}` *(optional target)* | `🆕` Isolated audio thread synced to `VrPoseRig` |
| UI Surface Tracker, Input Swallow & Settings | `stereix-client/src/rendering/dx12/dx12_ui_surface_tracker.cpp`, `src/ui/` | `✅` Diagnostics tab first (`M4.5`); tabs 1–4 in `M5.1` |

---

## 4. The Six Versioned Contracts (Zero Drift Across Boundaries)

1. **Unified Additive C ABI v2 + `v1` Migration Bridge (`engine_adapter_abi.h`, `hand_interaction_abi.h`, `weapon_combat_abi.h`, `hud_telemetry_abi.h`):**
   - Existing `v1` adapters use `uint32_t abiVersion = 1u` (`engine_adapter_abi.h`, `hand_interaction_abi.h`) and remain supported behind a thin **in-process `v1 -> v2` shim** so `stereix_re_bridge` never breaks during migration.
   - All `v2` interface structs begin with `{ uint32_t struct_size; uint32_t abi_major; uint32_t abi_minor; }` and are queried via `get_interface(const char* id, uint32_t major, uint32_t minor, void** out)`.
   - **Plain C POD only:** zero C++ exceptions across DLL boundaries, zero cross-DLL `new`/`delete` heap ownership, documented thread affinity per function.
   - **Version Refusal & 3-Fault Circuit Breaker:** Any major-version mismatch rejects the adapter cleanly and degrades to Layer 1. Every adapter call is wrapped in an exception/fault guard; **3 faults in a session trip the circuit breaker**, disabling the adapter cleanly and falling back to Layer 1 (`T3/T4`).
2. **Evidence-Backed Profile Schema v2 (`stereix-client/profiles/*.json`):**
   - Keyed to `builds: [{ mainExeSha256, mainExeFileSize, status }]`. Any game patch alters the hash/size and automatically marks prior tuning `unverified` until re-validated.
   - Feature flags declare `verified | experimental | unsupported`, `requiredSettings` (`TAA=Off`, `MotionBlur=Off`), known issues, and attached `evidence[]` records (`game`, `buildKey`, `adapter`, `gpu`, `runtime`, `headset`, `p95Ms`, `vramMiB`, `usedRealHeadset`). CI rejects any profile claiming a higher tier than its attached evidence justifies.
3. **Signed Policy Bundle (`stereix-client/policy/*.json`):**
   - `anticheat_signatures.json`, `known_vr_injectors.json` (hard-refused injectors + coexist OpenXR layers/hookchains), `killswitch.json`. All carry `schemaVersion`, `expiresAt`, and Ed25519 signature under the delegated policy key.
4. **Atomic Session Marker & Crash Strike Store (`supervisor.ts`, `safeModeStore.ts`):**
   - Written atomically (write temp file -> `FlushFileBuffers` -> atomic rename) *before* injection: `{ buildKey, pid, processCreateTimeUtc, activeFeatures[], startedAtUtc, breadcrumbShmName }`. Binding **`pid + processCreateTimeUtc`** prevents Windows PID-reuse collisions.
   - **Exit Classification Rules:** Cleared cleanly on DLL detach / exit `0`. If leftover on unexpected exit, Supervisor reads the OS exit code (`GetExitCodeProcess`), MMF Flight Recorder last stage, and WER/local crash dumps:
     - **Counts as Strike:** Unhandled crash `NTSTATUS` (`0xC0000005` Access Violation, `0xC0000409` Stack Buffer Overrun / FailFast, `0xC0000374` Heap Corruption, `0xE06D7363` unhandled C++ exception, `0xC000001D`) OR minidump created matching `pid + processCreateTimeUtc` (including post-hook init failures).
     - **Does NOT Count as Strike:** Normal exit `0`, Task Manager / `TerminateProcess` manual hang-kill (`exit code 1` or `0x40010004` without minidump/crash breadcrumb), or OS shutdown.
   - **Strike Scoping, Safe Mode & Reset/Decay:** Strikes are stored per **`(buildKey, feature)`**. On the **2nd strike**, **Safe Mode** activates automatically for that `(buildKey)` (`T3/T4` only, AI/L2/Hands/Combat/VRS/Audio disabled) with a clear launcher explanation banner and manual *"Reset Strikes & Re-enable"* button. Strikes **auto-reset** when `buildKey` changes (game updated) OR after **3 consecutive clean sessions**; corrupt strike-store files reset cleanly to empty and log an audit warning.
5. **Opt-In Enum-Only Stage Telemetry (`stage_telemetry.{h,cpp}`):**
   - Disabled by default; explicit toggle splits **local diagnostics only** vs **opt-in remote stage upload**.
   - Payload is strictly an allowlist of **fixed enums + integer buckets + `buildKey`** (`stage`, `failureStage`, `exitClass`, `stereoTier`, `vrsMode`, `adapterState`, `gpuVendor`, `vramClass`, `openxrRuntime`, `buildKey`). **Zero free-text string fields exist in the schema**, making leaks of file paths, usernames, CLI arguments, or game memory structurally impossible and enforced by negative serialization/redaction tests.
6. **TUF-Lite OTA Manifest v2 & Root Key Delegation (`updates/manifest.json` + `updates/keys.json`):**
   - Offline hardware-token **Root key** signs `keys.json` (authorizing dated CI Targets / Policy keys with rotation support without shipping a new Electron binary).
   - `manifest.json` carries `{ schemaVersion: 2, engineVersion, keyId, issuedAt, expiresAt, files: [{ path, sha256, size }], signature }`.

---

## 5. Security, Signing & Supply-Chain Hardening

| Control Area | Exact Production Implementation |
| :--- | :--- |
| **Elevated CLI Release Lockdown** | Replace `#ifndef NDEBUG` hints with a default-OFF CMake option **`STEREIX_ENABLE_DEV_INJECT_OVERRIDES=OFF`** that triggers a **fatal CMake configure error** if enabled for `Release`, `RelWithDebInfo`, or `MinSizeRel`. When OFF, compile out `--dll`, `--allow-unverified-hotfix`, `--copy-src`, `--copy-dst`, AND their `--job-file` JSON properties (`"dllPath"`, `"allowUnverifiedHotfix"`, `"copySrc"`, `"copyDst"`). Release `vr-inject-cli.exe` resolves **only** its sibling `vrinject.dll` in the same directory and verifies its SHA-256 against compiled-in `EXPECTED_DLL_HASH`. Enforce with negative CTests + CI binary string scan verifying zero override flags remain in Release `.exe`. |
| **Authenticated IPC & Caller Trust** | Replace syntax-only `ValidateAuthToken` + basename-only `IsAllowedCallerImagePath` with an **ACL-restricted Windows Named Pipe** (DACL granting the current user SID + elevated token only) carrying a **per-launch 256-bit CSPRNG challenge nonce**, plus **full canonical path + Authenticode publisher signature check** on the caller executable in Release (`node.exe`/`electron.exe` basename allowance restricted to Debug/dev builds only). |
| **TUF-Lite Anti-Rollback & Atomic Swap** | `updateManager.ts` persists `{ highestTrustedVersion, lastVerifiedTimestamp }` outside the install dir, rejects any downgrade or expired `expiresAt` manifest, stages paired `vrinject.dll` + `vr-inject-cli.exe` + shaders into `staging/<ver>/`, verifies all SHA-256 + byte lengths, renames into `versions/<ver>/`, flips `current` pointer atomically, and retains `N-1` for automatic rollback on launch failure. |
| **Authenticode Code Signing** | Acquire a commercial CA **Organization Validation (OV) Authenticode certificate** (India is excluded from Microsoft Artifact Signing public trust, EV no longer skips SmartScreen reputation immediately, and post-March-2026 certs cap at 460 days). Sign + RFC-3161 timestamp every shipped binary, preserve subject identity across renewals, and submit proactive AV false-positive clears. |
| **Supply Chain & Secret Rotation** | Pin `microsoft/DirectX-Headers` (MIT); collapse the 3 duplicate ONNX/DirectML folders (`deps/`, `external/`, `onnx_dml/`) into **one** pinned source; keep `MinHook` (BSD-2) under `HookManager`; generate CycloneDX SBOM per release; run `gitleaks` on every PR. **Owner prerequisite:** rotate `scripts/ota_signing_key.pem`, `.env`, and `.dev.vars` tokens immediately, relocate PII (`waitlist-subscribers.*`) outside the workspace, and run offline `gitleaks` across git history (`856cf369`, `36b3815b`, `re_` hits). |

---

## 6. Performance Budgets, Onboarding SOP, CI Lanes & SLOs

### 6.1 Real-Time Budgets & Service-Level Objectives
- **Frame Budgets:** `<= 11.1 ms` (90 Hz) / `<= 13.9 ms` (72 Hz) · Presenter CPU `<= 2 ms` · Sync AI `< 1.5 ms` · Missed frames `< 1%` over 30 min · VRAM growth `<= 2%` over 30 min · First game frame to stereo `<= 10 s`.
- **Release SLOs (Canary / Stable):** Crash-free `>= 97% / >= 99%` · Stereo engaged `>= 85% / >= 95%` · Confirmed black screens `0 / 0` · Clean exit & unhook `>= 99% / >= 99.5%`.
- **Canary Rollback Triggers:** Crash-free drops `> 2%`, any confirmed black screen, Safe Mode activations `>= 2x` baseline, or kill-switch triggered -> automatic revert to `N-1`.

### 6.2 Per-Game 6-Step Onboarding SOP (Zero Core C++ Edits)
1. **Per-Launch Safety Gate:** Verify clean anti-cheat/conflict status (never bypass Tier 2/3 AC).
2. **Read-Only Discovery Capture:** Record API, Reverse-Z, copy-before-clear depth target, UI surfaces, OpenXR probe output, and `(mainExeSha256, mainExeFileSize)`.
3. **Profile v2 Authoring:** Populate schema-validated JSON (`stereix-client/profiles/<id>_<slug>.json`) with required settings (`TAA=Off`, etc.) & honest feature flags (`verified` / `experimental` / `unsupported`).
4. **Evidence Capture on Real Headset:** Record frame cadence, VRAM, tier, GPU, runtime, headset (`usedRealHeadset: true`).
5. **CI Evidence Tier Computation:** CI computes the supported T-tier from attached evidence records and rejects overclaimed profiles. Report **4 separate metrics** (`Verified T0/T1`, `Verified T2`, `Verified T3`, `Untested`).
6. **Staged Canary (`>= 48 h`) -> Stable Rollout** via the fast data channel.

### 6.3 Four CI Lanes & Engineering Workflow
- **Workflow Rules:** One slice = one branch = one PR; Conventional Commits; zero force-push; **negative tests written first** for security/safety slices; **mandatory security diff review** for `injector/`, `policy/`, `updateManager.ts`, and signing scripts.
- **Definition of Done:** `0` build errors, `0` warnings (including `MSB8028`), `100%` CTest pass (`0` Not Run), `scripts/check_coupling.ps1` green, `BUG-06` config parity verified, Safe Mode off-switch + fallback tested, `graphify update .` run.
- **4 Automated CI Lanes:**
  1. **PR Fast (`<= 15 min`):** Release build (`0` warnings), full CTest, coupling ratchet, launcher `typecheck` + `test:static`, `gitleaks`, Profile/Policy schema validation, **License Firewall scanner** (blocks GPL/ARR headers/deps).
  2. **Main Full (`<= 40 min`):** Debug + Release builds, CodeQL, `cppcheck`, `test:ci`, **Release CLI forbidden-string scan** (`--dll`, `--allow-unverified-hotfix`).
  3. **Nightly (`<= 90 min`):** D3D12 Debug Layer + GPU-Based Validation (GBV) on **WARP**, Vulkan Validation Layers on **SwiftShader**, LibFuzzer/fuzzers (Profile v2 JSON, OTA manifest v2, IPC structs, C ABI loader), OpenXR harness.
  4. **Release Tag:** OV Authenticode sign + RFC-3161 timestamp, CycloneDX SBOM, `manifest.json` v2 signing, paired `vrinject.dll` + `vr-inject-cli.exe` hash verification, staged Canary -> Stable deploy.

---

## 7. Phased Implementation Plan (`M0 -> M6`)

**Effort Scale:** `S` ≈ 1 day · `M` ≈ 2–4 days · `L` ≈ 1–2 weeks.  
**Parallel Tracks:** After `M0`, **M1** (C++ Broker), **M2** (TS Supervisor/Evidence), **M3** (TS OTA), and **M4** (C++/HLSL Stereo Core) touch disjoint subsystems and can progress in parallel toward the **30-Day Validation Gate**.

### M0 — Secure Baseline & Build Hygiene *(Hold 30-Day Validation Clock)*

| ID | Slice | Main Files | Proof / Exit Test | Size |
| :--- | :--- | :--- | :--- | :---: |
| **0.1** | **Owner Security Ops (Manual Prerequisite)** | Outside repo + `.env`, `.dev.vars`, `scripts/ota_signing_key.pem`, `waitlist-subscribers.*` | Rotate all `.env`/`.dev.vars` tokens; generate new offline Ed25519 OTA Root/Release keys; relocate secrets & PII outside workspace; run offline `gitleaks` on full history (`856cf369`, `36b3815b`, `re_` hits) | S |
| **0.2** | **Docs Baseline Sync** | `docs/production_framework.md`, `docs/ecosystem_research_index.md` | All 8 Phase 0 security requirements + 31-repo research & License Firewall codified; `git status` clean of unintended edits | S |
| **0.3** | **Zero-Warning Clean Build, `DirectX-Headers` & `.gitignore`** | `stereix-client/CMakeLists.txt`, `.gitignore` | Fix all `78` `MSB8028` intermediate-dir warnings; pin `microsoft/DirectX-Headers` (MIT); add `*.jks`, `*.kdbx`, `id_rsa*`, `id_ed25519*`, `*.secret*`, `*.credentials*` -> `0` build warnings + `100/100` CTest | S |
| **0.4** | **PR Fast CI + Secret & License Firewall** | `.github/workflows/release.yml` (or split `pr-fast.yml`) | Automated `gitleaks`, License Firewall scanner, schema check, `0`-warning Release build + CTest green on PR | S |
| **0.5** | **Collapse 3 ONNX/DirectML Copies** *(Isolated PR)* | `stereix-client/CMakeLists.txt`, `deps/`, `external/`, `onnx_dml/`, `updates/` | Consolidate into 1 pinned ONNX/DirectML source; never delete duplicates until full Release build + `100/100` CTest pass; migrate tracked `updates/` binaries to artifact pipeline if appropriate | M |

### M1 — Trusted Launch, Anti-Cheat & Coexistence Gate *(Mandatory Security Diff Review)*

| ID | Slice | Main Files | Proof / Exit Test | Size |
| :--- | :--- | :--- | :--- | :---: |
| **1.1** | Extract pure testable launch gate | `stereix-client/src/injector/launch_gate.{h,cpp}`, `main.cpp` | Refactor with zero behavior drift; existing `test_injector_security_checks` passes | S |
| **1.2** | **Compile-Time Release CLI Lockdown** | `CMakeLists.txt`, `main.cpp`, `injector_security.h` | Default-OFF `STEREIX_ENABLE_DEV_INJECT_OVERRIDES=OFF` (hard CMake error in Release/RelWithDebInfo/MinSizeRel); strip `--dll`, `--allow-unverified-hotfix`, `--copy-src/dst`, and `--job-file` overrides; **negative CTest + binary string scan pass** | M |
| **1.3** | **Signed Policy Loader (`policy/`)** | `stereix-client/policy/*.json`, `launch_gate.{h,cpp}` | Ed25519 signature + `expiresAt` validation; fail-closed negative tests for corrupt/tampered/bad-sig policy | M |
| **1.4** | **Every-Launch Multi-Signal Anti-Cheat Gate** | `launch_gate.{h,cpp}`, `injectionManager.ts`, UI ack modal | Re-runs every launch regardless of prior ack/profile; checks dir + services/drivers + loaded modules; enforces Tier 2 offline proof & Tier 3 block + per-`buildKey` Untested ack UI | M |
| **1.5** | **Conflict Refusal, Layer Coexistence & Native-VR** | `policy/known_vr_injectors.json`, `launch_gate`, `vrinject` startup hooks | Hard-refuses `UEVRBackend.dll`, `UUVR`, `PortXR`; detects & yields overlapping warps for `OFXR-Bridge`, `OpenXR-Toolkit`, `SpecialK`, `ReShade`, `CET`; skips active game XR session while **allowing idle `openxr_loader.dll`/`openvr_api.dll`** | M |
| **1.6** | **ACL Named Pipe IPC & Authenticode Caller Check** | `src/injector/`, `launcher/electron/` | User-SID DACL named pipe + 256-bit nonce + Release canonical path & Authenticode signature verification; negative spoofed-caller tests pass | M |
| **1.7** | **Spike: Elevation-on-Demand** | `src/injector/`, `vrinject` DLL delay-load / `AddDllDirectory` | Same-user non-admin injection spike avoiding elevated CLI when unnecessary; documented Go/No-Go decision note | S |

### M2 — Build Evidence, OpenXR Probe & 2-Strike Crash Safety

| ID | Slice | Main Files | Proof / Exit Test | Size |
| :--- | :--- | :--- | :--- | :---: |
| **2.1** | Cached Build Fingerprinter | `launcher/electron/buildFingerprint.ts` | Caches `(path, size, mtime) -> sha256:size`; unit tests cover cache hit & invalidation on file update | S |
| **2.2** | MMF Flight Recorder Breadcrumb | `stereix-client/src/core/flight_recorder.{h,cpp}` | Crash/kill test recovers exact last pipeline stage & active features from memory-mapped file | M |
| **2.3** | **Launcher Supervisor & 2-Strike Safe Mode** | `launcher/electron/supervisor.ts`, `safeModeStore.ts`, UI | Atomic `{buildKey, pid, createTime}` marker; differentiates crash `NTSTATUS`/minidump from Task Manager kill (`exit 1`); 2 strikes trigger Safe Mode (`T3/T4` only) with banner, manual reset, & auto-reset on patch or 3 clean runs | M |
| **2.4** | **Opt-In Enum-Only Stage Telemetry** | `src/core/stage_telemetry.{h,cpp}`, `config_manager.cpp` (`BUG-06`) | Disabled by default; enum-only allowlist JSON; negative redaction unit test proves zero PII/paths/args/memory possible | M |
| **2.5** | **Diagnostics Bundle + OpenXR Capability Probe** | `launcher/electron/`, `scripts/filter_vr_log.ps1` | Embeds lightweight `openxr-explorer`-pattern runtime/extension probe + redacted log + MMF breadcrumb | S |

### M3 — TUF-Lite OTA Updates *(Mandatory Security Diff Review)*

| ID | Slice | Main Files | Proof / Exit Test | Size |
| :--- | :--- | :--- | :--- | :---: |
| **3.1** | Root Key Delegation (`keys.json`) + Manifest v2 | `scripts/sync_assets.js`, `updates/keys.json`, `updates/manifest.json` | Offline Root signs `keys.json`; Release key signs manifest v2 (`expiresAt`, file sizes + SHA-256) | M |
| **3.2** | Persisted Anti-Rollback & Anti-Freeze Guards | `launcher/electron/updateManager.ts` | Rejects version downgrades (`< highestVersion`) and expired manifests while preserving current install | M |
| **3.3** | Staged Atomic Swap, `N-1` Rollback & Paired Bundle | `updateManager.ts` | Stages `staging/<ver>`, verifies all hashes, swaps atomically, ships `vrinject.dll` + `vr-inject-cli.exe` + shaders together, supports 1-click `N-1` rollback | M |
| **3.4** | Negative Tamper Test Suite | `stereix-client/launcher/e2e/` & unit tests | All fail closed: bad signature, unknown `keyId`, version rollback, expired manifest, partial/truncated asset, mismatched pair | S |

### M4 — Reliable Two-Clock DX12 Stereo, VRS & ReShade Depth

| ID | Slice | Main Files | Proof / Exit Test | Size |
| :--- | :--- | :--- | :--- | :---: |
| **4.1** | Two-Clock Presenter + `DxgiLatencyPacer` | `openxr_frame_submitter.cpp`, `frame_coordinator.cpp`, `rendering/dxgi_latency_pacer.{h,cpp}` | Evolve `PacingThreadLoop` with lock-free latest-frame mailbox & monotonic `framePoseId`; Flip-Model Waitable Swapchain start-of-frame wait (`MaxFrameLatency=1..2`); `FrameCoordinator <= 50` | L |
| **4.2** | Quality Controller + **DX12 Tier-2 VRS FFR** | `adaptive_quality_controller.h`, `dx12_graphics_backend.cpp` | VRS-first step-down (`> 90%` over 120 frames / DXGI VRAM ceiling) + hysteresis (`< 70%` 10 s, 5 s dwell); RTX 3050 6 GB benchmarks & unit tests | M |
| **4.3** | Native Depth + SpaceWarp Layers & Anti-Double-Warp | `openxr_frame_submitter.cpp`, `asw_manager.*` | Submits `XR_KHR_composition_layer_depth` + `XR_FB_space_warp`; suppresses STEREIX ASW when runtime ASW or `OFXR-Bridge` active | M |
| **4.4** | **ReShade Depth Heuristics + C ABI v2 & 3-Fault Breaker** | `dx12_graphics_backend.cpp`, `engine_adapter_abi.h`, adapter loader, `stereix_re_bridge.cpp` | Copy-before-clear + draw-call-weighted depth discovery; `v2` (`struct_size`, `abi_major`, `abi_minor`, `get_interface`, `STEREIX_CAP_SYNC_SEQUENTIAL`) + `v1` shim + 3-fault session circuit breaker tests | M |
| **4.5** | **Read-Only In-VR Diagnostics Tab** | `dx12_ui_surface_tracker.cpp`, `src/ui/` | In-headset readout (`OpenXR-Toolkit` metrics): CPU/GPU ms, p95, VRAM tier, Stereo Tier, VRS state, ASW state, OpenXR runtime, `buildKey` | M |
| **4.6** | **30-Min Soak Harness, Nightly GPU Validation & Fuzzers** | `tests/`, `.github/workflows/` | 30-min soak (`<= 2%` VRAM growth, `0` leaks, `0` black screens on RTX 3050 + Quest 2 + AMD tester); Debug D3D12 GBV on WARP & VK validation on SwiftShader clean; LibFuzzer targets for JSON/OTA/IPC/ABI | M |

### 30-Day Real-Headset Validation Gate ([`docs/guides/VALIDATION_CRITERIA.md`](./guides/VALIDATION_CRITERIA.md))
- Conduct real-headset sessions across profiled and untested single-player titles using M0–M4 telemetry and Safe Mode protections. Report **4 separate evidence counts**. Render **`GO`**, **`ITERATE`**, or **`KILL`** decision.

### M5 — Experience Packs *(Post-GO)*

| ID | Slice | Scope & Clean-Room Origin | Size |
| :--- | :--- | :--- | :---: |
| **5.1** | Full 5-Tab In-VR Settings UI + `PoseOffsetRig` + Clean-Room Menu Input Swallow | Tabs 1–4 (Visuals/Comfort, Camera/FPP, Hands/Weapons, HUD/Menus), pause/cinema flow saved per `buildKey`; `OpenVR-InputEmulator`-concept `PoseOffsetRig` in `VrPoseRig`; CET-concept `WndProc`/`XInput` menu input swallow | L |
| **5.2** | Universal Motion-Combat Mode A | `motion_combat_recognizer.{h,cpp}` + `weapon_combat_abi.h`: sword swing/block/parry, gun aim/two-hand/reload -> verified input actions, false-swing walk rejection, tracking-loss abort, controller fallback; verified on `Onimusha: Way of the Sword` | M |
| **5.3** | Kinematic `BIMOS` Hand Proxy + Optional `JoltPhysics` Worker (Mode B/C) | `BIMOS` (MIT) spring-damper hand constraints & weapon sockets + optional `JoltPhysics` (MIT) background CCD worker for adapter-confirmed gun muzzles / physics melee only | L |
| **5.4** | Optional Head-Tracked Spatial Audio (`ValveSoftware/steam-audio`) | Apache-2.0 `steam-audio` isolated audio thread syncing `VrPoseRig` HMD orientation to Ambisonics / HRTF binaural audio (or Layer 2 audio listener pose) | M |

### M6 — Multi-Engine Scale & API Parity *(Post-GO)*

| ID | Slice | Scope & Clean-Room Origin | Size |
| :--- | :--- | :--- | :---: |
| **6.1** | RE Engine Adapter Promotion | Promote `stereix_re_bridge` to verified **T1 Synchronized Sequential** (via `STEREIX_CAP_SYNC_SEQUENTIAL` tick-freeze) / **T0 Native Stereo** + adapter-confirmed Mode B/C combat | L |
| **6.2** | Clean-Room Unity Adapter (Mono / IL2CPP) | Native C++ Layer 2 DLL using documented Unity Mono/IL2CPP C APIs feeding C ABI v2 + World-Space Canvas UI isolation *(coexists/refuses GPL `UUVR`)* | L |
| **6.3** | Optional REDengine 4 Adapter (`RED4ext` MIT Blueprint) | Native `RED4ext`-hosted C ABI v2 adapter inspired by `cyberpunk-vr-port` (MIT) without modifying game archives | M |
| **6.4** | DX11 & Vulkan HUD/Hand Parity + Optional Godot GDExtension | Port isolated UI surface + stereo hand rig cleanly to DX11 & Vulkan (`vkCmdCopyImage`, `BUG-12`, Vulkan Validation clean); optional MIT GDExtension Godot adapter | L |
| **6.5** | Automated CI Profile Evidence Verifier | Enforce `Profile v2` schema + verify every claimed stereo/feature tier matches attached real-headset evidence records | S |

---

## 8. Deliberately Cut or Deferred Decisions

| Item | Decision | Reason |
| :--- | :--- | :--- |
| Competing Unreal Engine 4/5 Adapter | **Cut** | `praydog/UEVR` covers UE 4.8–5.4 with an All-Rights-Reserved core; STEREIX refuses `UEVRBackend.dll` cleanly instead of duplicating effort or risking license infringement. |
| Full 4-Role TUF Signing Ceremony | **TUF-Lite now** | Offline Root -> `keys.json` + signed `manifest.json` + `expiresAt` + persisted `highestVersion` + atomic swap provides equivalent rollback/freeze defense for a solo maintainer. |
| OpenVR Legacy Driver Hooks (`InputEmulator`) | **Cut** | STEREIX is OpenXR-native; all 6DOF pose offsets & motion cancellation live natively in `VrPoseRig`. |
| Bullet Physics & Soft-Body Particle Physics | **Cut** | Superseded by `JoltPhysics` (MIT); soft-body particle sims break `11.1 ms` VR frame budgets. |
| Settings Tabs 1–4 & Audio/Jolt Before GO | **Deferred to M5** | Read-only Diagnostics (`M4.5`) feeds the 30-day validation gate without delaying DX12 stereo stability. |
| Custom STEREIX Frame Synthesis over Runtime ASW / `OFXR-Bridge` | **Blocked** | Double-warping degrades visual quality and adds motion-to-photon latency. |

---

## 9. Risk Register & Owner Decisions Needed

### Active Risks
1. **Exposed Workspace Secrets (High):** Old `.env`, `.dev.vars`, or `scripts/ota_signing_key.pem` may have been indexed/cached in AI agent state -> mitigate immediately via **M0.1**.
2. **Anti-Cheat False Negatives (Critical):** Game patch adds AC to a previously `Untested` game -> mitigated by **mandatory per-launch AC re-eval**, Tier 2 offline proof, signed kill-switch fail-closed behavior, and default-deny on multiplayer.
3. **`FrameCoordinator` at `49/50` Coupling Ceiling (Medium):** Adding new subsystem dependencies breaks `check_coupling.ps1` -> all new modules attach via pure C ABI interfaces or Presenter/Overlay side modules, never direct `FrameCoordinator` includes.
4. **Late-Attach Native VR Detection (Medium):** Late attach misses `xrCreateSession` -> detect loaded loader + runtime client DLLs and confirm with user before injecting.
5. **No Local AMD GPU / Second Runtime (Medium):** AMD/VDXR bugs slip past RTX 3050 + Quest 2 testing -> nightly WARP/SwiftShader validation + dedicated AMD Canary tester pre-M4 sign-off.
6. **SmartScreen Reputation Warnings (Low-Medium):** Early unsigned/new OV installs warn users -> acquire OV cert early, preserve subject name across renewals, pre-submit binaries to AV vendors.

### Five Owner Decisions Needed Before Implementation Kickoff
1. **M1.7 Elevation-on-Demand Spike:** Approve testing non-admin same-user injection?
2. **OTA Root Key Storage:** Hardware token (YubiKey / HSM) or offline encrypted USB?
3. **OV Authenticode Certificate Timing:** Acquire now (before Canary) or at `M3`?
4. **Hardware Validation Matrix:** Who covers the AMD GPU + second OpenXR runtime run for `M4.6`?
5. **M5 Scope Confirmation:** Confirm keeping `JoltPhysics` (MIT) and `steam-audio` (Apache-2.0) in `M5` so `M0–M4` stay fast toward the 30-day gate?
