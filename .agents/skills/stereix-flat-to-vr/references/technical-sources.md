# Technical sources and project notes

Prefer current primary documentation and source code over tutorials or forum posts. Check the exact API/runtime/engine versions used by the project before implementation; API behavior and extensions change.

## Antigravity skill packaging

- [Google Antigravity Agent Skills](https://antigravity.google/docs/skills) — folder bundle with required `SKILL.md`, YAML `name` and `description`, progressive loading, and workspace/global discovery. Current default workspace path is `.agents/skills/<skill-folder>/`; global path is `~/.gemini/config/skills/<skill-folder>/`.
- [Google Antigravity migration guide](https://antigravity.google/docs/migration/workflows-to-skills) — modular references/assets are supported alongside the manifest.

## VR and graphics APIs

- [Khronos OpenXR Registry](https://registry.khronos.org/OpenXR/) — current specification, API references, loader design, extensions, SDK and conformance resources. Use the OpenXR 1.1 specification plus only extensions actually supported by the target runtime.
- [Khronos OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) — loader, headers, sample application, and tests.
- [Microsoft Direct3D 12 resource barriers](https://learn.microsoft.com/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) — application-managed resource state, synchronization, and barrier costs. Essential when adding D3D12 work to an existing game's queues.
- [Microsoft D3D12 interop guidance](https://learn.microsoft.com/windows/win32/direct3d12/direct3d-12-with-direct3d-11--direct-2d-and-gdi) — documented interop patterns and synchronization considerations.
- [Valve OpenVR SDK](https://github.com/ValveSoftware/openvr) and [API documentation](https://github.com/ValveSoftware/openvr/wiki/API-Documentation) — a runtime/API adapter reference; do not assume equivalence with OpenXR.

## Engine-specific research starting points

- [UEVR source](https://github.com/praydog/UEVR) and [UEVR documentation](https://docs.uevr.io/) — useful Unreal integration and conversion architecture reference. Review license and current version before reusing any code.
- [REFramework source](https://github.com/praydog/REFramework) — community framework reference for RE Engine modding. Check its current license, supported versions, and target-game rules before use.
- [Unity XR Plug-in Management documentation](https://docs.unity3d.com/Manual/com.unity.xr.management.html) — official Unity XR configuration documentation; target games may use different Unity versions or render pipelines.

## STEREIX repository conventions observed during authoring

The accessible STEREIX repository documents a Windows/MSVC x64 C++ engine with CMake, MinHook, D3D11/D3D12/Vulkan interception, OpenXR, and a separate Electron/React launcher. Its agent instructions say to read root and subsystem docs, preserve HookManager ownership and safe swapchain lifetimes, keep per-game behavior profile-based, isolate proxy DLL deployment, retain monoscopic fallback, respect its performance budget, and never bypass active anti-cheat. These are audit leads, not a substitute for reading the target checkout's current `AGENTS.md`, architecture, project memory, source, and test instructions.

## Provenance and licensing

Public availability does not grant permission to copy or redistribute code, binaries, assets, or game data. Review each dependency's current license and notices, record provenance, and obtain legal review when distribution obligations are unclear. Use repository source as a design reference unless reuse is confirmed compatible.
