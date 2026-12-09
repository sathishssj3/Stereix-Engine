# Stereix Engine — Agent Instructions

Monorepo: root CMake builds the C++ engine from `stereix-client/` (injection DLL, CLI, Layer 2 adapters, gtest suites); Electron/React launcher is in `stereix-client/launcher/`; Node/TS backend is in `stereix-backend/`. Windows-only, MSVC x64.

## Must read first

- `docs/README.md` — team & agent navigation hub (monorepo layout, docs/scripts map, and symptom -> file cheat sheet).
- `docs/project_memory.md` — audit resolutions (`BUG-*`/`DEAD-*`/`QUAL-*`) that edits must preserve.
- `docs/agent_code_map.md` — hot-file symbol/line index + vendored headers to skip (read BEFORE opening `1,000+` line files).
- `docs/architecture.md`, `README.md` — system design (`RuntimeState`, capability registry, async diagnostics).
- `.codegraph/` exists: prefer `codegraph explore "<symbol or question>"` over raw grep when tracing symbols.

## Layout

- Engine sources: `stereix-client/src/` (core, hooks, rendering, openxr, vr, ai, ...), `stereix-client/adapters/`; tests: `stereix-client/tests/`; shaders: `stereix-client/shaders/`; profiles: `stereix-client/profiles/`.
- Build dir is always root `build/`; all binaries land in `build/bin/`.

## Building & Deploying the C++ engine

- Configure/build (`build.bat` locates VsDevCmd via vswhere): `cmake -B build -S . -A x64` then `cmake --build build --config Release` (needs MSVC VS 2022+, Vulkan SDK, DXC `-DDXC_EXECUTABLE=<path>`, network on first configure for `FetchContent`).
- Single output dir `build/bin/` keeps `vrinject.dll` beside `vr-inject-cli.exe`; `vr-inject-cli.exe` validates `vrinject.dll` via `build/expected_hash.h` (always rebuild both together).
- Proxy DLLs live in `build/bin/proxy/` (never beside tests — avoids `0xC000007B`).
- Shaders (`stereix-client/shaders/*.hlsl`, entry `CSMain`) compile via fxc/dxc/glslc into `build/bin/vrinject_shaders/` and mirror to `build/bin/shaders/`.
- Source globs (`CONFIGURE_DEPENDS`) auto-pick up new `.cpp` files in existing subdirs.
- **One-command local deploy + SHA-256 verify:** `powershell -ExecutionPolicy Bypass -File scripts/deploy_dev.ps1` (supports `-ArchiveTag <tag>`, `-ClearLiveLog`, `-SkipGameDir`).

## Tests & Coupling Ratchets

- C++ gtests: `ctest --test-dir build -C Release --output-on-failure` or `build/bin/test_<name>.exe`. ONNX/custom-main targets live in `stereix-client/cmake/Testing.cmake`; others auto-register from `tests/test_*.cpp` (excluding 0-byte stubs, `test_openxr_dx12_swapchain`, `test_stereo_visual`).
- Launcher: `npm run test:static`, `npm run typecheck`, `npm run test:ci`, `npm test` (`cd stereix-client/launcher`).
- Coupling check: `powershell -ExecutionPolicy Bypass -File scripts/check_coupling.ps1` (budgets in `docs/coupling_budget.txt` — never delete tests to satisfy ratchets).

## Launcher & Backend

- Launcher packaging (`npm run pack`): reads `stereix-client/build/bin/` (locally run `mklink /J stereix-client\build build`). `regression-static.spec.ts` validates native assets; `npm run sync:assets` updates `updates/manifest.json` hashes; `sign:binaries`, `sync:installed`.
- Backend (`stereix-backend/`): Express + Prisma + Redis (`npm run docker:up`, `npm install`, `npm run db:push`, `npm run dev`, `npm run lint`).

## Engineering Invariants

- Sync `stereix-client/src/core/config_manager.cpp` fields with launcher settings (BUG-06).
- `HookManager` owns MinHook (BUG-01/02); shared hook globals use `std::atomic`; `DllMain` is a shim only (DEAD-05).
- Never hold swapchain buffer ComPtrs/views across `ResizeBuffers` (BUG-13); use `vkCmdCopyImage`, never `vkCmdBlitImage` (BUG-12); probe swapchain buffer type (BUG-10); every `SubmitStereoFrame` needs monoscopic fallback.
- Never hardcode gamma math in shaders — feed `srgbCorrection` via constant buffer (BUG-17/21, default `false`).
- Use unified injector `src/injector/main.cpp` (QUAL-01); zero hardcoded game names outside profiles/compat data (QUAL-04).
- Dev assets (`build/bin/`) beat `%APPDATA%\Stereix-Dev\updates\` / `NexVR-Dev` OTA cache (BUG-19/20); shaders ship in `updates/manifest.json`.
- `.onnx` models are gitignored; never bypass active anti-cheat (Tier 1/2/3 in `docs/project_memory.md`). Signing uses `SIGN_CERT_PATH`/`SIGN_CERT_PASS`.
- Perf budget: `11.1 ms` frame (`< 1.5 ms` sync AI on render thread).
- **Version bump rule:** bump `stereix-client/launcher/package.json` and `updates/manifest.json` together before releasing and run `npm run sync:assets`.
- CI: `.github/workflows/release.yml` (Debug+Release, CodeQL Release, non-fatal cppcheck, fatal coupling ratchets).

## Token-Efficient & `agy-fast` Workflow

- **Use `agy-fast` first:** Call `agy-fast_fast` MCP tools (`batch_search`, `quick_outline`, `read_slices`, `apply_edits`, `run_checks`) when bound; otherwise run `node "C:\Users\sathi\.gemini\config\plugins\agy-fast\dist\mcp-server.mjs" --cli <search|outline|slice|check|edit>` for batched work and parallel ranged `read_file` (`<= 200` lines) for known slices.
- **Consult `docs/agent_code_map.md` first:** Jump directly to exact line ranges; never read `vulkan_core.h`, `openxr*.h`, or multi-MB raw logs.
- **Triage logs compactly:** Run `powershell -ExecutionPolicy Bypass -File scripts/filter_vr_log.ps1` instead of printing raw `vrinject.log` lines.
- **Targeted iteration:** Rebuild/run only affected targets (`cmake --build build --config Release --target vrinject vr-inject-cli test_<name>`); reserve full `ctest`, `npm run sync:assets`, `npm run test:ci`, `graphify update .`, and `check_coupling.ps1` for final sign-off.
- **Concise output:** Keep status updates tight; ask one brief question (`ask_question`) when user intent is ambiguous.
