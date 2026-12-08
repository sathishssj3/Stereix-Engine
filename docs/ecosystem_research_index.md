# STEREIX Engine — Deep Ecosystem Research Index (All 31 Repositories)

**Status:** Authoritative third-party license firewall, architectural teardown, and clean-room integration index accompanying [`docs/production_framework.md`](./production_framework.md) (v0.4).  
**Link Verification Date:** 8 December 2026 (recovered from the STEREIX GitHub Repository Inventory PDF).

> [!IMPORTANT]
> **Strict License Firewall Rule:** STEREIX Engine MUST NEVER copy, fork, or incorporate source code (even modified) from **All-Rights-Reserved** (`UEVR` core) or **GPL-3.0** (`SpecialK`, `OFXR-Bridge`, `UUVR`, `PortXR`, `OpenVR-InputEmulator`, `CyberEngineTweaks`, `WolvenKit`) repositories. Those repositories are strictly **runtime coexistence / conflict-refusal targets** or subjects of **clean-room architectural analysis**. Only **MIT / BSD / Apache-2.0 / zlib** projects may be linked or adapted directly under proper attribution.

---

## 1. Verdict Summary Across All 31 Entries

| Category | Verdict | Count | Repositories / Projects |
| :--- | :--- | :---: | :--- |
| **Already Adopted / Direct Dependency Candidates** | Official SDK, Headers, or Opt-In Side Module (Permissive) | **7** | `OpenXR-SDK-Source`, `MinHook`, `Vulkan-Headers`, `Vulkan-Loader`, `DirectX-Headers`, `JoltPhysics` *(M5 optional)*, `steam-audio` *(M5 optional)* |
| **Permissive Reference Blueprints** | Architectural Study & Pattern Adoption (MIT / BSD) | **12** | `REFramework`, `OpenXR-Toolkit`, `ReShade`, `openxr-explorer`, `BIMOS`, `Detours`, `cyberpunk-vr-port`, `RED4ext`, `RED4ext.SDK`, `redscript`, `cp2077-archive-xl`, `cp2077-tweak-xl` |
| **Restricted: Clean-Room Concept + Conflict/Coexist** | Never Copy Code (All Rights Reserved / GPL-3.0) | **5** | `UEVR` *(core ARR; `include/` MIT)*, `OFXR-Bridge` *(GPL-3.0)*, `SpecialK` *(GPL-3.0; SKIF MIT)*, `UUVR` *(GPL-3.0)*, `PortXR` *(GPL-3.0-only)* |
| **Restricted / Legacy / Exploratory / Dev Tooling** | Historical Study, Out-of-Runtime Tool, or Skip | **7** | `OpenVR-InputEmulator` *(GPL-3.0, skip)*, `Bullet Physics` *(zlib, superseded by Jolt)*, `VR-Physics-Integration` *(skip)*, `CyberEngineTweaks` *(GPL-3.0 + Mod Exception, coexist)*, `WolvenKit` *(GPL-3.0, offline tool)*, `agent-reach` *(MIT, dev workflow only)*, `Google Antigravity Remote Agents` *(dev workflow only)* |

---

## 2. Full 31-Repository Technical & Licensing Inventory

### Group A — VR Runtime, Injection, Rendering & OpenXR (7)

| # | Repository | URL | Verified License | Core Architecture & Key Technical Mechanisms | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **1** | **UEVR** | `praydog/UEVR` | **All Rights Reserved** *(core)*; **MIT** *(public `include/` API headers & examples)* | Standalone C# injector + C++ core supporting **Native Stereo**, **Synchronized Sequential** (both eyes in 1 tick with simulation time frozen), and **AFR**; exposes a stable C-style plugin ABI (`include/`). | **Conflict-Refuse + Clean-Room Pattern.** Refuse `UEVRBackend.dll` in `policy/known_vr_injectors.json` (M1.5); never build a competing Unreal adapter or copy core source. Implement STEREIX-native `STEREIX_CAP_SYNC_SEQUENTIAL` tick-freeze + C ABI v2 in M4.4/M6.1. |
| **2** | **REFramework** | `praydog/REFramework` | **MIT** | `dinput8.dll` proxy + C++ core + TypeDefinition reflection DB + native C-API plugin loader + Lua (`sol2`). | **Active Layer 2 Host (RE Engine).** Wrap `stereix_re_bridge.dll` inside STEREIX's C ABI v2 + 3-fault session circuit breaker (M4.4); promote to T1 Sync Sequential / T0 Native Stereo in M6.1. |
| **3** | **OFXR-Bridge** | `tig3rmast3r/OFXR-Bridge` | **GPL-3.0** *(aggregates LGPL-3 / GPL-3 OptiScaler + vendor SDKs)* | OpenXR API layer + tray app (`OFXRBridgeTray.exe`) intercepting swapchains/depth/motion vectors to synthesize intermediate frames (NVIDIA OFA, FSR 3.1, DLSS-G, RIFE/OSR) while leaving HMD rotational timewarp active. | **NEVER copy code. Layer Coexistence (M1.5 / M4.3).** Detect active `OFXR-Bridge` layer and auto-suppress STEREIX internal ASW/frame synthesis (zero double-warping!). Natively submit `XR_KHR_composition_layer_depth` + `XR_FB_space_warp` in Presenter (M4.3). |
| **4** | **OpenXR-SDK-Source** | `KhronosGroup/OpenXR-SDK-Source` | **Apache-2.0** | Official Khronos OpenXR dynamic loader, API-layer dispatch chain, validation/utility layers, `hello_xr` reference lifecycle. | **Already Adopted (`FetchContent`).** Keep pinned; use official loader/layer model for game-owned native-VR session detection & extension probing (M1.5, M2.5, M4.3). |
| **5** | **OpenVR Input Emulator** | `matzman666/OpenVR-InputEmulator` | **GPL-3.0** | Legacy SteamVR server-side driver (`driver_vrinputemulator`) + shared-memory IPC client + VR dashboard overlay for pose offsets and input remapping. | **Skip / Clean-Room Concept Only.** OpenVR is legacy and GPL-3.0. Implement STEREIX-native `PoseOffsetRig` inside `VrPoseRig` using pure OpenXR `XrPosef` + quaternions (M5.1). |
| **6** | **ReShade** | `crosire/reshade` | **BSD-3-Clause** *(select headers dual MIT)* | Header-only C++ Add-on API (`reshade.hpp`) across DX9/10/11/12/GL/Vulkan; shadow resource/command-list state tracking; **Generic Depth** heuristics (copy-before-clear, draw-call count, clear count, aspect ratio). | **High-Value Pattern Study (M4.4).** Adopt clean-room **copy-before-clear + draw-call-weighted depth heuristics** and DX12/VK shadow state tracking in Layer 1 Depth Discovery. |
| **7** | **Special K** | `SpecialKO/SpecialK` | **GPL-3.0** *(core DLL)*; **MIT** *(SKIF frontend)* | Dual injection (proxy DLL + Win32 global hookchain); **DXGI Flip Model** upgrade (`FLIP_DISCARD`) + `DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT` front-of-frame wait (`MaxFrameLatency = 1..2`); precision `Present` pacing. | **NEVER copy core code (GPL-3.0). Clean-Room Pacing Study + Hookchain Warning.** Build clean-room `DxgiLatencyPacer` via documented Microsoft DXGI 1.3 APIs (M4.1); detect loaded `SpecialK64.dll` in diagnostics to warn of hookchain overlap (M1.5). |

---

### Group B — Physics & VR Interaction (4)

| # | Repository | URL | Verified License | Core Architecture & Key Technical Mechanisms | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **8** | **Jolt Physics** | `jrouwe/JoltPhysics` | **MIT** | Modern multi-core C++ rigid-body physics & collision engine with built-in job system and fast Continuous Collision Detection (CCD). | **Adopt as Optional M5.3 Worker Side-Module.** Strictly beats Bullet on multi-core 90–120 Hz VR latency. Only active when an adapter supplies collision proxies for Mode B/C (never runs on render thread). |
| **9** | **Bullet Physics** | `bulletphysics/bullet3` | **zlib** | Mature real-time rigid/soft-body physics & collision SDK. | **Skip (Superseded by JoltPhysics).** Jolt's modern C++ job system provides better scaling and lower VR frame-time variance. |
| **10** | **VR Physics Integration** | `igor-lirussi/VR-Physics-Integration` | Exploratory demo *(verify upstream terms before any reuse)* | Particle physics VR demo for soft/deformable bodies (cloth, liquids, ropes). | **Skip / Out of Scope.** Soft-body particle simulation breaks the `11.1 ms` budget and is not needed for flat-to-VR conversion. |
| **11** | **BIMOS** | `KadenZombie8/BIMOS` | **MIT** | Unity physics-driven VR controller (*BONEWORKS*-style): velocity/spring-damper physical hands, hand-to-object constraints, full-body IK, sockets/attachers. | **High-Value Pattern Study (M5.3).** Adopt **velocity/spring-damper kinematic hand proxy** and **socket/attacher** math in `HandObjectInteractionController` + Mode B/C weapon rigs so hands never clip or explode physics. |

---

### Group C — Cyberpunk VR & REDengine 4 Modding Ecosystem (8)

| # | Repository | URL | Verified License | Core Architecture & Key Technical Mechanisms | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **12** | **Cyberpunk VR Port** | `dariulone/cyberpunk-vr-port` | **MIT** | C++/Lua/Redscript `RED4ext` plugin providing native dual-eye stereo, OpenXR tracking, full-body avatar IK, and physics hands for Cyberpunk 2077. | **M6.3 Blueprint (REDengine 4 Adapter).** Clean proof of how a Layer 2 REDengine 4 adapter integrates via `RED4ext` + OpenXR without mutating game archives. |
| **13** | **RED4ext** | `WopsS/RED4ext` | **MIT** | Native C++ script/plugin extender for REDengine 4 (`version.dll` proxy) using pattern scanning to survive game patches and exposing a versioned C++ plugin ABI. | **M6.3 Adapter Host Candidate (REDengine 4).** Mirrors STEREIX's REFramework bridge model for REDengine titles. |
| **14** | **RED4ext.SDK** | `WopsS/RED4ext.SDK` | **MIT** | SDK headers defining REDengine 4 RTTI types, hooks, and plugin interfaces. | **M6.3 Build Dependency** if REDengine 4 Layer 2 adapter is implemented. |
| **15** | **CyberEngineTweaks** | `maximegmd/CyberEngineTweaks` | **GPL-3.0 + Mod Exception** | C++ + LuaJIT scripting framework, ImGui overlay, input swallowing when console/menu is open, RTTI hooks. | **NEVER copy GPL core. Coexist + Clean-Room Input Swallow Pattern.** Coexist safely if CET is loaded (M1.5); mirror strict Win32 `WndProc` + `XInput` menu input swallow in M5.1. |
| **16** | **redscript** | `jac3km4/redscript` | **MIT** | Rust compiler/decompiler generating REDengine 4 `.reds` bytecode scripts. | **M6.3 Optional Companion** for REDengine HUD/gameplay hook profiles. |
| **17** | **CP2077 Archive XL** | `psiberx/cp2077-archive-xl` | **MIT** | Runtime resource virtualization preventing base `.archive` overwrites and mod collisions. | **Core Design Principle Adopted:** STEREIX **never modifies or overwrites base game archives/files** — runtime hooks and overlays only. |
| **18** | **CP2077 Tweak XL** | `psiberx/cp2077-tweak-xl` | **MIT** | Declarative YAML/JSON runtime patching of internal game tuning databases. | **Core Design Principle Adopted:** Aligns with STEREIX's declarative `Profile v2` JSON system. |
| **19** | **WolvenKit** | `WolvenKit/WolvenKit` | **GPL-3.0** | Offline C#/.NET asset editor for REDengine `.archive`/`.mesh`/`.rig` containers. | **Offline Authoring Tool Only** (zero runtime dependency or code reuse). |

---

### Group D — Developer Tooling & Spatial Audio (2)

| # | Repository | URL | Verified License | Core Architecture & Key Technical Mechanisms | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **20** | **Agent Reach** | `Panniantong/agent-reach` | **MIT** | Python CLI tool giving AI agents web/GitHub/Reddit research retrieval. | **Dev / Research Workflow Only** (never in STEREIX runtime or shipped packages). |
| **21** | **Steam Audio** | `ValveSoftware/steam-audio` | **Apache-2.0** | Native C/C++ spatial audio SDK: HRTF binaural rendering, Ambisonics head-rotation, acoustic occlusion/reflections. | **Adopt as Optional M5.4 Decoupled Audio Pillar.** Syncs HMD orientation (`VrPoseRig`) to Ambisonics/HRTF output on an isolated audio thread (zero render-thread budget impact). |

---

### Group E — Historically Mentioned Unrecovered Projects (3)

> [!NOTE]
> The historical PDF listed these three project names without recovered repository URLs. The GitHub candidates below for `UUVR` and `PortXR` were identified during external research and remain **unconfirmed historical identity matches** until verified against original chat history, but both resolve to public GPL-3.0 repositories and are therefore treated strictly under the License Firewall.

| # | Project Name | Candidate Match & Status | License | Core Architecture | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **22** | **UUVR** | Likely `Raicuparta/uuvr` *(unconfirmed historical match)* | **GPL-3.0** | Universal Unity VR mod via BepInEx (`winhttp.dll`/`version.dll`), supporting Mono & IL2CPP (`Il2CppInterop`), Harmony `Camera` hooks, OpenXR stereo `RenderTexture`s, and World-Space Canvas UI. | **NEVER copy GPL code. Conflict-Refuse + Clean-Room Study.** Refuse UUVR/BepInEx VR plugins in `policy/known_vr_injectors.json` (M1.5). Build 100% original native C++ **Unity Layer 2 Adapter** using Mono/IL2CPP C APIs + World-Space Canvas isolation in M6.2. |
| **23** | **PortXR** | Likely `EncidXVII/PortXR` *(unconfirmed historical match)* | **GPL-3.0-only** | Multi-engine (Unity/Unreal/Godot) flat-to-VR 6DOF / virtual screen OpenXR loader + D3D11/12 render-target hooks. | **NEVER copy GPL code. Conflict-Refuse + Optional GDExtension Pattern.** Refuse PortXR DLLs in `policy/known_vr_injectors.json` (M1.5); use MIT GDExtension C API if adding Godot support in M6.4. |
| **24** | **Google Antigravity Remote Agents** | Tooling / workflow ref *(no repository URL recovered)* | N/A | Remote agent orchestration connected to GitHub repo. | **Dev / CI Automation Concept Only** (not a runtime component). |

---

### Group F — Additional Engineering Research Repositories (7)

| # | Repository | URL | Verified License | Core Architecture & Key Technical Mechanisms | STEREIX v0.4 Verdict & Target |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **25** | **MinHook** | `TsudaKageyu/minhook` | **BSD-2-Clause** | Minimalistic C x86/x64 trampoline hooking (HDE disassembler). | **Already Adopted** (owned exclusively by `HookManager`, `BUG-01/02`). Keep as primary hooking engine. |
| **26** | **Microsoft Detours** | `microsoft/Detours` | **MIT** | Transactional multi-hook interception supporting x86/x64/ARM64. | **Standby Alternative.** Retain MinHook today; adopt Detours only if atomic multi-hook transactions or ARM64 targets are required. |
| **27** | **Vulkan-Headers** | `KhronosGroup/Vulkan-Headers` | **Apache-2.0** | Official Khronos Vulkan API headers & XML registry. | **Already Used** (Vulkan SDK `1.4.350.0`). |
| **28** | **Vulkan-Loader** | `KhronosGroup/Vulkan-Loader` | **Apache-2.0** | Official Vulkan ICD loader & layer dispatch chain. | **Reference for M6.4 Vulkan Parity** (hardening swapchain lifecycle & `vkCmdCopyImage`, `BUG-12`). |
| **29** | **DirectX-Headers** | `microsoft/DirectX-Headers` | **MIT** | Standalone official DirectX 12 headers decoupled from host Windows SDK versions. | **Adopt in M0.3.** Eliminates VS/Windows SDK version skew across local builds and CI runners, and unlocks clean DX12 Tier-2 VRS APIs. |
| **30** | **OpenXR Toolkit** | `mbucchia/OpenXR-Toolkit` | **MIT** *(archived late 2023; source open)* | OpenXR API layer providing **DX12 Tier-2 VRS Fixed & Eye-Tracked Foveated Rendering** and an **in-headset CPU/GPU frame-time & reprojection diagnostic overlay**. | **High-Value Adoption (M4.2 & M4.5).** Port VRS Fixed Foveated Rendering into `adaptive_quality_controller` (+15–30% GPU margin on 4–6 GB GPUs before stereo tier drop) + CPU/GPU bottleneck & reprojection readout into Read-Only In-VR Diagnostics Tab. |
| **31** | **OpenXR Explorer** | `maluoi/openxr-explorer` | **MIT** | Cross-platform C++ CLI/GUI probing active OpenXR runtime, system properties, and supported extensions (`xrEnumerateInstanceExtensionProperties`). | **Adopt Pattern (M2.5 / M4.5).** Embed a lightweight OpenXR capability probe into Launcher Diagnostics Bundle & Evidence Records so every test logs exact runtime, version, and extensions. |

---

## 3. Clean-Room Specification Map (All 8 Restricted Repositories -> Original STEREIX Components)

| Restricted Source (No Code Copied) | Core Architectural Concept Extracted | 100% Original STEREIX Implementation | Target Milestone |
| :--- | :--- | :--- | :--- |
| **`praydog/UEVR`** *(All Rights Reserved)* | Synchronized Sequential dual-pass rendering with simulation tick frozen ($\Delta t = 0$) + stable C-ABI plugin boundary | Add `STEREIX_CAP_SYNC_SEQUENTIAL` + `BeginSyncTick`/`RenderEyePass`/`EndSyncTick` to `engine_adapter_abi.h` (v2) + native RE Engine implementation; keep `UEVRBackend.dll` in `policy/known_vr_injectors.json` | M1.5, M4.4, M6.1 |
| **`SpecialKO/SpecialK`** *(GPL-3.0)* | DXGI Flip-Model upgrade (`FLIP_DISCARD`) + waitable swapchain (`DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT`, latency `1..2`) waited at frame start to eliminate 2–3 frame input queue lag | Build `DxgiLatencyPacer` from scratch using documented Microsoft Windows SDK DXGI 1.3 interfaces (`IDXGIFactory2`, `IDXGISwapChain2`); warn in diagnostics when SpecialK proxy DLLs overlap | M1.5, M4.1 |
| **`tig3rmast3r/OFXR-Bridge`** *(GPL-3.0)* | Depth + motion-vector guided frame synthesis alongside HMD rotational timewarp, avoiding double-warp conflicts | Submit Khronos standard `XR_KHR_composition_layer_depth` + `XR_FB_space_warp` directly in `openxr_frame_submitter.cpp`; auto-suppress STEREIX synthesis if `OFXR-Bridge` or runtime ASW is active | M1.5, M4.3 |
| **`Raicuparta/uuvr`** *(GPL-3.0)* | Unity Mono/IL2CPP main-camera stereo pass splitting + Screen-Space to World-Space Canvas UI isolation | Build original C++ Layer 2 **Unity Native Adapter** via Unity's documented C Mono/IL2CPP APIs feeding STEREIX C ABI v2 + UI Surface Tracker; refuse UUVR/BepInEx VR conflict | M1.5, M6.2 |
| **`EncidXVII/PortXR`** *(GPL-3.0-only)* | Multi-engine OpenXR viewport routing & D3D11/12 render-target UI isolation | Use ReShade BSD-3 render-target heuristics in Layer 1 + optional MIT **GDExtension** Godot adapter (C ABI v2); refuse `PortXR` DLL conflict | M1.5, M4.4, M6.4 |
| **`matzman666/OpenVR-InputEmulator`** *(GPL-3.0)* | 6DOF pose offsets & reference-tracker motion cancellation | Implement `PoseOffsetRig` pure OpenXR `XrPosef` + quaternion stage inside `VrPoseRig` (seated/standing offset, grip offsets, optional reference tracker cancellation) | M5.1 |
| **`maximegmd/CyberEngineTweaks`** *(GPL-3.0 + Mod Exception)* | Strict overlay input swallow gating + non-destructive engine tweaking | Build clean-room Win32 `WndProc` + `XInput` swallow lock with failsafe timeout while STEREIX In-VR Settings UI is open; coexist safely if CET is installed | M1.5, M5.1 |
| **`WolvenKit/WolvenKit`** *(GPL-3.0)* | Offline rig/socket identification distilled into declarative data rather than hardcoded engine hacks | Use STEREIX read-only discovery capture -> declarative `Profile v2` JSON (`buildKey` locked) + optional MIT `RED4ext`/`RED4ext.SDK` Layer 2 adapter | M2.1, M6.3 |
