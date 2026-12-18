# STEREIX Engine — Co-Founder Collaboration, C ABI Boundaries & IP Specification

**Status:** Agreed Co-Founder Framework (**Option B — Plugin/Module Split**)  
**Founder / Core Owner:** Sathish SSJ3 (Mesmeran Lab) — STEREIX Core ([LICENSE](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/LICENSE))  
**Co-Founder Role:** Co-Founder & Standalone Layer 2 Plugin / Ecosystem Architect  

> [!NOTE]
> This engineering & collaboration spec captures our agreed **Option B — Plugin/Module Split** as co-founders building the STEREIX Universal VR Ecosystem together: clear module ownership, clean C ABI boundaries, clean-room/AI safety rules, and shared engineering workflows. Before any commercial launch or incorporation, we will formalize licensing/entity terms in a signed co-founder agreement.

---

## 1. Architectural Ownership & Repository Boundaries

### A. STEREIX Core (100% Owned by Sathish SSJ3 / Mesmeran Lab)
The following subsystems remain the sole intellectual property of STEREIX (`Sathish SSJ3`) under [LICENSE](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/LICENSE):
- **Layer 1 Universal Runtime:** `vrinject.dll`, `vr-inject-cli.exe`, `dxgi_proxy` / `d3d11_proxy`, DX11/DX12/Vulkan rendering & stereo shaders, OpenXR lifecycle & swapchain submission, `VrSessionOrchestrator`, `VrPoseRig`, `MatrixClassifier`, `AutoRigClassifier`, `AutoVrOnnxRuntime`.
- **Existing Layer 2 Adapters & Solvers:** `stereix_re_bridge`, `stereix_unity_bridge`, `stereix_red4_bridge`, and Track B `offline_re_agent` / `OfflineReSignatureDb`.
- **Platform & AI:** `stereix-client/launcher/` (Electron + React), `stereix-backend/`, `stereix-ai-worker/`, `models/*.onnx`, `models/stereix_lora_repair_*`, `profiles/`, and all STEREIX branding/trademarks.

### B. Collaborator Standalone Modules (Collaborator IP — Licensed to STEREIX in Writing)
- New, independent Layer 2 plugin DLLs / modules written cleanly from scratch by the Collaborator (for example, a new engine adapter such as Unreal/other reflected engines, or standalone gameplay/hand-interaction plugin) that talk **only** through the public STEREIX C ABI headers.
- Licensing terms (e.g., rev-share, buyout, or bundled distribution license) for shipping any standalone Collaborator plugin inside STEREIX will be finalized in writing before any public/paid distribution.

### C. Shared Core Fixes & PRs
- Any bugfixes, ABI additions, or direct modifications contributed to STEREIX Core (`stereix-client/src/`, `include/stereix/`, `launcher/`, `scripts/`) belong to STEREIX upon PR review and merge.

---

## 2. Exact C ABI Integration Rules

All Layer 2 plugins must integrate **strictly** through STEREIX's versioned C ABI boundary—never linking internal core libraries or reading internal `vrinject.dll` memory.

### Required Public Headers (Only Allowed Core Imports)
1. **Camera, Scene & Frame ABI (`v1` / `v2`):** [engine_adapter_abi.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/include/stereix/engine_adapter_abi.h)
2. **Hand & Object Interaction ABI (`v1`):** [hand_interaction_abi.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/include/stereix/hand_interaction_abi.h)

### Mandatory Binary & Runtime Invariants
1. **Pure C99 / C++20 POD Structs Only:**
   - No STL containers (`std::string`, `std::vector`), exceptions, RTTI, or COM interface ownership may cross the DLL or shared-memory boundary.
   - Always validate and populate `structSize` and `abiVersion` (or `StereixInterfaceHeader` for ABI v2: `STEREIX_IFACE_ENGINE_ADAPTER_V2 = "stereix.engine_adapter"`, major `2`, minor `0`).
2. **Supported Attachment Paths:**
   - **In-process DLL export:** Export `StereixGetInterface(const char* id, uint32_t major, uint32_t minor, void** out_iface)` returning `IStereixEngineAdapterV2*` (or `v1` `IStereixEngineAdapter*`), **OR**
   - **Shared-memory bridge ([external_adapter_bridge.h](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/stereix-client/src/vr/external_adapter_bridge.h)):** Open/service `Local\StereixLayer2AdapterBridge_v1` (magic `0x53545832` / `'STX2'`) for frame/camera sync and `Local\StereixLayer2HandInteraction_v1` (magic `0x53545848` / `'STXH'`) for hand interaction.
3. **Truthful Capabilities & Non-Crashing Probe:**
   - `ProbeCapabilities` MUST be read-only, SEH/null-guarded, and must never mutate game executable `.text` bytes or crash the host on mismatch.
   - Only advertise bits in `StereixAdapterCapabilityBits` / `StereixHandInteractionCapBits` that are genuinely verified at runtime.
4. **Pose Ledger Pairing & Authoritative Scene Hints:**
   - Echo `framePoseId` -> `renderedPoseId` whenever a 6DOF HMD camera pose is applied (`cameraWriteApplied = 1`). Return `0` when not HMD-driven.
   - Report truthful `StereixAdapterSceneHint` (`GAMEPLAY`, `MAIN_MENU`, `PAUSE_OR_SETTINGS`, `LOADING`, `CUTSCENE_DIALOGUE`) so menus and cutscenes switch safely without fighting user input.
   - Never claim fake object grabs (`confirmedObjectId` stays `0` unless the game engine verified the target hold).
5. **Mandatory Clean Restoration & Circuit Breaker:**
   - `RestoreOriginalState` (camera/HUD/bones) and `ResetSafeState` (held objects/hands) MUST restore the flat game cleanly on disable, tracking loss, menu transition, or shutdown.
   - Core protects sessions with a 3-fault `AdapterCircuitBreaker`; repeated invalid/crashing updates auto-trip to safe Layer 1 fallback.
6. **Zero Coupling into Layer 1 Core:**
   - Layer 1 Core (`vrinject.dll`) never imports game offsets or external mod SDK headers. Standalone plugins live in their own binary (`stereix_<module>_bridge.dll`) with zero direct coupling back into `NexVRCore`.

---

## 3. Licensing, Clean-Room, Security & AI Privacy Rules

1. **AI Assistance (ChatGPT / Coding Assistants):**
   - Written permission is granted for Collaborator to use ChatGPT privately for analysis and development on STEREIX collaboration tasks **strictly provided**:
     - Model-training / data-retention ("Improve the model for everyone") is turned **OFF** (or a zero-data-retention Team/Enterprise/API account is used).
     - No Authenticode certificates, Ed25519 keys, API tokens, `.env` files, or third-party credentials are ever pasted.
2. **Strict Clean-Room License Firewall:**
   - All new code must be original clean-room implementation.
   - Only permissive **MIT / Apache-2.0 / BSD** open patterns may be referenced with attribution tracked in `THIRD_PARTY_LICENSES.md`.
   - **Strictly forbidden:** copying code from GPL (`GPL-2.0` / `GPL-3.0`), `LGPL`, or closed/All-Rights-Reserved VR mods (`UEVR` core, `VRIK`, `UUVR`, `HIGGS`, `PLANCK`, etc.).
3. **Anti-Cheat & Security Compliance:**
   - Never bypass, patch, or interfere with active kernel anti-cheat (EAC, BattlEye, Vanguard). Supported titles only.
4. **Confidentiality & Non-Distribution:**
   - All source code, private builds, binaries, and telemetry remain confidential between the parties. Neither party may publish, sell, sublicense, or redistribute STEREIX source or combined builds without mutual written approval.

---

## 4. Co-Founder Roles, Responsibilities & Workflow

| Area | Sathish SSJ3 (Founder / Layer 1 Core) | Co-Founder (Layer 2 Plugins & Ecosystem) |
| :--- | :--- | :--- |
| **Ownership** | Existing core engine, ABI definitions, launcher, AI/cloud stack, brand | New standalone plugin DLLs/modules built from scratch over STEREIX C ABI |
| **Code Access** | Full repo admin + `main` merge review | Full visibility to STEREIX C ABI + shared dev branches / standalone plugin workspace |
| **Testing & Gates** | Owns `ctest` (`112+` suites), `check_coupling.ps1`, Quest 2 release sign-off | Ships unit tests (`gtest`) + clean `ProbeCapabilities` / `RestoreOriginalState` tests for each new plugin |
| **Integration** | Reviews ABI conformance & merges shared Core PRs cleanly | Designs/builds new Layer 2 modules via `engine_adapter_abi.h` & `hand_interaction_abi.h`; proposes ABI/core PRs when new capabilities are needed |

### First Co-Founder Development Steps
1. Pick which standalone engine/ecosystem pillar you're leading first (e.g., **Unreal Engine 4/5 Layer 2 adapter**, **M5.4 6DOF Spatial Audio module**, or **universal hand/VR interaction plugins**).
2. Share our repo access / ABI SDK (`stereix-client/include/stereix/`) + [CONTRIBUTING.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/CONTRIBUTING.md) so you can build & test locally against `vrinject.dll`.
3. When we're ready for public beta or monetization, formalize how STEREIX Core and your standalone modules bundle/license together (or assign into a joint company entity if we decide to unify IP later).
