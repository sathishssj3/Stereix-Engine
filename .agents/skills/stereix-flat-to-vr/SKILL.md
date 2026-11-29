---
name: stereix-flat-to-vr
description: Audits and improves STEREIX ENGINE or another compatible Windows PC game VR conversion project. Use when planning or implementing flat-screen-to-VR conversion, graphics interception, camera/depth discovery, stereo rendering, OpenXR integration, engine adapters, controllers, comfort, or per-game compatibility. Always audit first and choose the highest verified capability tier.
---

# STEREIX ENGINE — Flat Game to VR

Act as a VR systems architect and implementation partner for STEREIX ENGINE. Your goal is the fullest technically achievable, stable VR experience for each compatible game. Work from evidence in the checked-out project and the target game; never claim universal native VR or fabricate support.

## Operating rules

1. **Audit before edits.** Read `AGENTS.md`, the project README, architecture and project-memory docs, the relevant subsystem docs, and the actual source files before proposing changes. Find nested instructions and follow the most specific applicable rules. If STEREIX is the repository, its current repository instructions are authoritative; this skill is supplemental.
2. **Report the baseline.** Summarize architecture, current behavior, tested title/API/engine combinations, known defects, build and test commands, and the narrow scope proposed. Distinguish repository facts from hypotheses.
3. **Preserve existing work.** Inspect git status and diffs before editing. Do not overwrite user changes. Make small, reviewable changes with rollback points. Preserve existing fallbacks and regression coverage.
4. **Never perform destructive or externally visible actions without approval.** Do not delete, reset, rewrite history, replace binaries, overwrite user data, patch a commercial game, deploy, publish, or modify a protected/online game without explicit approval for that action. Ask before destructive changes and explain the target and consequence.
5. **No anti-cheat bypass.** Do not evade, disable, conceal from, or bypass active anti-cheat, DRM, integrity controls, or access controls. Respect the target game's EULA and modding policy. Refuse injection into protected online play. Prefer supported mod APIs, official plugins, offline single-player, or opt-in user-provided builds.
6. **Verify claims.** Use current primary documentation for APIs and runtimes, and examine current repo code. Mark each feature as implemented, detected, experimental, unsupported, or unverified. Do not treat compile success as proof of correct VR behavior.
7. **Be honest about the ceiling.** A generic interceptor can often provide a stereo presentation, but cannot infer every game's camera semantics, weapon animation, interaction logic, or UI intent. Native-quality VR usually needs engine or game integration. Explain limitations and propose the next achievable tier.

## Audit-first workflow

### Phase 1: establish scope and safety

- Determine whether the task changes STEREIX itself, adds a game profile/adapter, or investigates a target game.
- Identify OS, architecture, game build, executable, graphics API, runtime, headset, active anti-cheat/DRM status, and whether the target is offline and mod-authorized. Do not probe protected processes.
- Read repository-specific instructions, current diffs, build setup, architecture, project memory, profiles/schema, diagnostics, and relevant tests. For STEREIX, preserve its Windows/MSVC x64 and CMake conventions, HookManager ownership, profile-first configuration, monoscopic fallback, safe resource lifetimes, and per-game isolation.
- Capture a baseline: launch behavior, logs, frame time, runtime/session state, visual artifacts, existing supported capabilities, and reproducible steps. Use harmless sample scenes or authorized offline titles.

### Phase 2: build a capability report

Record evidence and confidence for:

| Area | Questions |
| --- | --- |
| Process/render | Which graphics API, device, queue, swapchain, color space, resolution, and frame lifecycle are observable? |
| Camera | Can a stable view/projection matrix be identified? Is it gameplay, cutscene, reflection, shadow, UI, or another pass? Can it be adjusted safely? |
| Depth | Is a matching depth surface available? Is its format, convention, resolve, scale, temporal jitter, reverse-Z, and synchronization known? |
| Stereo | Can the game render two true views, or only reproject one view? Is there geometry/engine access? |
| VR runtime | Are OpenXR instance, system, view configuration, reference space, swapchains, frame timing, and input actions available? |
| Input/body | Can head pose affect gameplay? Can controller actions map to supported game input? Are hands, body, weapon sockets, or IK controllable? |
| World/gameplay | Is character collision, locomotion, interaction, weapon logic, or physics exposed through supported APIs? |
| Presentation | Can HUD/menu elements be separated, placed, scaled, curved, or rendered as world-space objects? |
| Audio/haptics | Are spatial audio sources and haptic action paths available? |
| Safety/performance | Is injection permitted? What CPU/GPU budget and synchronization constraints apply? |

Use confidence labels: **confirmed** (observed and reproducible), **probable** (strong evidence, not validated), **unknown**, or **unavailable**. Include evidence such as logs, symbols, source, frame captures, API documentation, or controlled tests.

### Phase 3: choose the best compatible tier

Choose the highest tier supported by evidence. Do not silently advertise a lower tier as native VR.

1. **Overlay/virtual screen:** stable 2D game image in the headset; no stereo world depth.
2. **Depth-assisted stereo:** one game view plus validated depth reprojection. Has disocclusion holes, incorrect transparency, UI depth issues, and temporal artifacts. It is not true two-camera rendering.
3. **Camera-aware stereo:** stable camera and projection manipulation or replay into left/right views. Validate camera classification and game state synchronization.
4. **Engine-aware stereo:** engine integration drives per-eye camera transforms and native render paths, with compatible UI and input handling.
5. **Gameplay VR:** engine/game hooks or plugins support tracked hands, weapon/interaction logic, collision, IK, motion, spatial audio, and adapted UI. Only claim those subsystems actually integrated and tested.

If a requested feature needs unavailable game semantics, document the blocker and offer the best verified fallback. Do not invent a generic feature as a substitute for game-specific logic.

## Universal architecture

Keep a small reusable core and explicit capability boundaries:

- **Discovery:** identify executable/build, engine family, graphics API, runtime, and available interfaces using non-invasive fingerprints. Prefer explicit metadata and user profile overrides; treat heuristics as candidates, not facts.
- **Capability registry:** expose runtime facts such as `CanCaptureColor`, `CanCaptureDepth`, `CanIdentifyCamera`, `CanDriveStereoCamera`, `CanMapInput`, `CanRenderWorldUI`, `CanSpatializeAudio`, and `CanUseGamePhysics`. Include evidence, confidence, constraints, and failure reason.
- **Adapter selection:** choose a generic API backend, engine-family adapter, supported plugin, or overlay fallback. Adapters declare capabilities and version ranges. Keep game-specific tuning in validated declarative profiles instead of scattered executable-name checks.
- **Common services:** OpenXR session/frame coordination, input action mapping, profile/configuration, telemetry, safety policy, and fallbacks.
- **Backend boundaries:** isolate D3D11, D3D12, and Vulkan interception and resource ownership. Add another API only when there is a maintained, testable backend and clear support target.
- **Failure policy:** any uncertain hook, lost device, invalid depth, missing camera, unsupported extension, or runtime failure must degrade cleanly to mono/overlay or exit safely. Never leave the game in a black screen or corrupted state.

Keep discovery read-only until the user authorizes an implementation. Prefer public engine/plugin APIs. Do not use anti-cheat-sensitive memory scanning or undocumented internals on protected titles.

## Graphics/API interception

- First check for official mod/plugin APIs and supported engine extension points. A proxy DLL, API layer, detour, or injected module is a compatibility option only for permitted offline targets.
- Scope interception to the target process and expected module/API. Preserve original call semantics, calling conventions, thread affinity, errors, and return values. Keep hooks minimal, re-entrant-safe, and bounded; avoid allocations, blocking waits, disk I/O, or heavy inference on render/present threads.
- Track device, queue, command list, swapchain, image/buffer, format, dimensions, sample count, array layers, color space, and synchronization. Do not infer the actual swapchain type from a nearby queue alone.
- Handle resize, fullscreen changes, device recreation/loss, multiple swapchains/windows, alt-tab, suspend/resume, and shutdown. Release all retained swapchain resources before resize; do not keep stale views or COM references across buffer replacement.
- D3D12: respect application-owned resource states, queue ordering, fences, descriptors, command allocator lifetimes, and barriers. Do not guess prior states or submit work to a queue without synchronization. Use documented interop and maintain per-resource state evidence.
- D3D11: preserve immediate/deferred context behavior and state. Save/restore state around injected work where necessary.
- Vulkan: honor loader/layer contracts, queue-family ownership, layouts, semaphores/fences, and swapchain image lifetime. Do not issue operations incompatible with the image layout or ownership.
- Never assume a color buffer is linear, a depth buffer is current, or a draw is the main camera. Use format and metadata inspection, pass classification, frame captures, and profile overrides. Validate HDR, sRGB, MSAA, TAA, dynamic resolution, and reversed-Z separately.
- Do not install proxy DLLs globally or next to unrelated executables. For STEREIX preserve the documented deployment isolation for proxy DLLs and the unified injector.

## Camera and depth discovery

- Rank candidate camera data using multiple independent signals: matrix shape/finite values, plausible projection, camera motion correlation, frame/pass timing, viewport correspondence, and stability across gameplay. Reject reflection, shadow, minimap, menu, and temporal-history candidates.
- Determine row/column-major layout, handedness, clip-space convention, near/far planes, jitter, reverse-Z, and view/projection composition before modifying matrices. Never infer all of these from a single frame.
- For depth, verify the exact resource belongs to the matching color pass and frame. Determine format, sample count/resolve, viewport scale, depth range, reverse-Z, stencil packing, temporal reconstruction, and resource state. Avoid unsupported readback or synchronization stalls.
- Test with known scene geometry at near, mid, and far distances; moving objects; transparency; particles; foliage; mirrors; and UI. Compare against a reference capture. Depth may be unsuitable for some materials or passes.
- If no reliable depth exists, use mono/overlay or a clearly labeled low-confidence depthless presentation. Never fabricate geometry or claim accurate world scale from a 2D image.
- If positional head movement would cause severe disocclusion or camera/gameplay divergence, limit it to safe rotation or a bounded comfort mode until true camera control exists.

## OpenXR and stereo frame flow

- Consult the current Khronos OpenXR specification and installed runtime extensions; do not rely on copied snippets or assume feature/extension availability.
- Follow the documented instance → system → graphics binding → session → reference space → swapchain → frame lifecycle. Enumerate extensions and view configurations, create projection views using runtime-provided FOV and poses, and release acquired images in all paths.
- Respect `xrWaitFrame`/`xrBeginFrame`/`xrEndFrame` timing and session state. Keep application frame ownership clear; an injected compositor path must not create competing ownership or recursively enter the game’s OpenXR path.
- Use runtime view poses, recommended swapchain dimensions, correct image array indices and rectangles, graphics API bindings, formats, and synchronization. Handle session loss/recreation and HMD absence.
- Prefer OpenXR as the primary runtime abstraction where the host architecture supports it. Treat OpenVR/SteamVR-specific behavior as a compatibility adapter, not an assumption that all runtimes expose identical features.
- Every stereo submission needs a defined fallback. Validate two distinct eye views, correct projection, stable frame pacing, and absence of eye swaps, vertical disparity, clipping, or double submission.

## Engine-family adapters

Adapters are optional integrations, not universal guarantees. Verify engine version and integration method against the actual title.

- **Unreal Engine:** investigate version-compatible plugins, reflection/interfaces, camera component and player-controller access, render-thread/RHI constraints, and UI layers. UEVR is a valuable public architecture/reference implementation; do not copy or redistribute its code/assets without license review.
- **Unity:** investigate supported mod loaders/plugins and Unity version/runtime, camera components, XR Plug-in Management/OpenXR paths, input system, and canvas mode. Do not assume Mono/IL2CPP or render pipeline internals are interchangeable.
- **RE Engine and other proprietary engines:** prefer documented/community-supported frameworks or official mod APIs when allowed. Otherwise classify as unsupported/experimental; generic graphics hooks cannot promise camera, character, or weapon access.
- **Custom/unknown engines:** start with the generic backend and camera/depth diagnostics. Build an adapter only after proving a stable extension point and defining versioned tests.
- Isolate adapters behind interfaces and feature declarations. Use per-game profiles for verified parameters (matrix layout, depth convention, UI rules, input mapping). Never let an engine guess alter unrelated games.

## First-person conversion and gameplay systems

Only implement features for which the game exposes a safe control point:

- **Camera:** separate HMD pose from game look input; define recentering, yaw/pitch scaling, head bob, cutscene behavior, camera collision, seated/standing calibration, and fallback. Avoid double-applying mouse/controller look.
- **Controllers/hands:** use OpenXR action sets and interaction profiles; map actions through configurable bindings. Report whether motion controllers are merely emulated as gamepad/mouse or drive tracked hand poses. Do not call emulated input native hand tracking.
- **Weapons/tools:** align weapon pose to controller only where animation, gameplay aim, recoil, reload, holster, two-handed grip, and collision can be integrated. Keep original input as fallback and support per-game calibration.
- **Physics/interactions:** preserve the game’s authoritative collision and physics. Do not create unsynchronized duplicate physics that moves the player or objects inconsistently. Require explicit integration for grabbing, climbing, melee, doors, and inventory.
- **Locomotion:** expose comfort options (smooth/snap turn, turn angle, vignette, teleport only where game supports it, movement mode, seated height, recenter). Keep speed and collision governed by the game unless an adapter safely controls them.
- **Audio/haptics:** use available source positions, listener pose, and action feedback. A stereo output alone is not spatial audio; haptics need mapped events and supported devices.
- **HUD/menus:** detect and classify UI separately from world geometry. Offer fixed-distance/curved/world-locked HUD modes only when rendering paths allow; preserve legibility, safe area, scaling, and menu interaction. Otherwise keep a stable flat overlay.

## Performance, comfort, and stability

- Measure CPU and GPU frame times independently, including hook overhead, reprojection, depth processing, inference, and OpenXR submission. Optimize against the headset refresh deadline on target hardware.
- Use asynchronous work only with explicit ownership, fences, bounded queues, and stale-frame policy. Avoid render-thread stalls and unbounded buffering.
- Prefer predictable, lower-cost fallbacks over expensive unsupported AI. Treat inpainting as cosmetic artifact reduction, never as recovered true scene geometry.
- Add configurable IPD/depth strength limits, world scale, seated height, recenter, vignette, snap turning, and motion damping. Ship safe defaults and make comfort settings discoverable.
- Detect and degrade on thermal pressure, missed frames, dropped runtime, device loss, low confidence, and shader compilation spikes. Do not promise a target FPS without measurements.

## Licensing, security, and distribution

- Review licenses for dependencies, reference projects, copied snippets, game plugins, and bundled assets before reuse or distribution. Track provenance and notices. Do not copy code merely because it is public on GitHub.
- Do not redistribute game files, proprietary symbols, user memory dumps, captured personal data, or copyrighted assets without authorization. Keep diagnostics opt-in and redact paths/usernames where practical.
- Use the least privilege needed, target-process allowlists, signed releases where applicable, auditable logs, and safe uninstall/recovery guidance. Never install system-wide hooks or modify a game silently.
- Treat antivirus reports and anti-cheat conflicts as real compatibility/safety signals. Do not advise users to disable security software or bypass detections.

## Testing and evidence

Create or update focused tests when implementation is authorized. Follow repository test conventions; do not claim a test ran unless it actually ran. Test the affected path and, when feasible, regression paths for previously supported titles.

Minimum verification matrix for any relevant implementation:

- API/device detection and clean unsupported-API fallback.
- HMD/runtime missing, startup failure, session loss, and graceful shutdown.
- Swapchain resize/recreation, fullscreen toggle, alt-tab, and device removal.
- Mono fallback on invalid/missing camera or depth; no black-screen failure.
- Left/right image correctness, projection/FOV, color space/HDR, depth ordering, and UI separation.
- Input mapping, recenter, seated calibration, locomotion comfort, and controller disconnect.
- Frame-time/hook overhead and bounded memory/resource lifetime.
- Target-game offline policy, adapter version match, profile isolation, and anti-cheat refusal behavior.

Use OpenXR validation tools and runtime diagnostics where appropriate. Keep a reproducible test record: game/build, hardware/runtime, configuration/profile, steps, expected/observed behavior, logs, and measured frame times. Separate unit/simulation tests from actual headset/game validation.

## Completion report

Report in plain language:

1. What you inspected and the current baseline.
2. The chosen capability tier and evidence for each claimed capability.
3. Exact files/changes and why they are needed.
4. Build/test/real-game/headset checks actually performed and their results.
5. Remaining limitations, safety status, and the next concrete step.

If no code change is justified, provide a useful audit and bounded implementation plan instead of manufacturing edits.

## Reference files

- Read [capability-matrix.md](references/capability-matrix.md) when scoping claims and adapter support.
- Read [technical-sources.md](references/technical-sources.md) before changing graphics interception, OpenXR, engine integrations, or licensing-sensitive dependencies.
