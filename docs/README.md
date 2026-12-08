# Stereix Engine — Team & Agent Navigation Hub

Quick orientation map for engineers and AI agents working in `Stereix-Engine`.

---

## 1. Monorepo Layout

| Directory | Owns | Build / Run |
| --- | --- | --- |
| `stereix-client/` | C++ DX11/DX12/Vulkan + OpenXR injection DLL (`vrinject.dll`), CLI (`vr-inject-cli.exe`), HLSL shaders, gtest suites (`tests/`), game profiles (`profiles/`), Layer 2 adapters (`adapters/reengine/`) | `cmake -B build -S . -A x64` then `cmake --build build --config Release` (`build.bat`); binaries land in `build/bin/` |
| `stereix-client/launcher/` | Electron + React + TypeScript desktop launcher & injection manager | `cd stereix-client/launcher && npm install`, `npm run typecheck`, `npm run test:ci`, `npm run dev` |
| `stereix-backend/` | Node / Express + Prisma + Redis API & telemetry backend | `cd stereix-backend && npm run dev`, `npm run lint` |
| `stereix-ai-worker/` | AI depth/upscaling worker service | — |
| `stereix-docs/` | Public product site & docs mirror | — |
| `stereix-deployment/` & `stereix-infrastructure/` | Infrastructure & deployment manifests | — |
| `updates/` | Local OTA `manifest.json` & staged assets | Updated via `npm run sync:assets` in `stereix-client/launcher/` |
| `docs/` | Architecture, audits, investigations, testing reports, planning & guides | — |
| `scripts/` | Build/test/deploy/verification automation | See Section 3 below |

*(Gitignored scratch/archive folders: `.local_archive/` holds archived stray root files/dirs; `.agents/skills_archive/` holds unused workspace skills.)*

---

## 2. Documentation Map (`docs/`)

- **Core Engineering (root):**
  - [architecture.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/architecture.md) — system architecture & subsystem boundaries
  - [project_memory.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/project_memory.md) — historical bug resolutions (`BUG-*`/`DEAD-*`/`QUAL-*`) & anti-cheat rules
  - [agent_code_map.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/agent_code_map.md) — symbol/line-range index for `1,000+` line hot files + vendored headers to skip
  - [coupling_budget.txt](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/coupling_budget.txt) — ratchet thresholds enforced by `scripts/check_coupling.ps1`
  - [changelog.md](file:///c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine/docs/changelog.md) — release changelog
- **Subfolders:**
  - `docs/investigations/` — deep-dive root cause analyses (e.g. Onimusha VR fidelity report)
  - `docs/testing/` — validation telemetry & phase reports
  - `docs/guides/` — testing guides, deployment checklists, golden pipeline, compatibility matrix, onboarding
  - `docs/planning/` — backlog, roadmap, MVP scope, refactoring plan, sprint status
  - `docs/audits/` — architecture, security & baseline audits
  - `docs/business/` — strategy, monetization, devlogs & research paper
  - `docs/research/` & `docs/brain_artifacts/` — supporting design notes

---

## 3. Scripts Map (`scripts/`)

- **Active Engineering (`scripts/` root):**
  - `deploy_dev.ps1` — single-command local sync (`vrinject.dll`, `vr-inject-cli.exe`, `stereix_re_bridge.dll`, shaders) + SHA-256 verification
  - `filter_vr_log.ps1` — single-pass compact (`< 60` line) triage summary for multi-MB `vrinject.log` files
  - `check_coupling.ps1` — coupling & test ratchet verifier (`docs/coupling_budget.txt`)
  - `sync_assets.js`, `sign_binaries.ps1`, `upload_to_releases_repo.ps1`, `package_beta.ps1`, `test_e2e_injection.ps1`, `verify_clean_machine.ps1`, `check_run_artifacts.ps1`, `generate_dummy_models.py`
- **Subfolders:**
  - `scripts/release/` — `deploy_landing_page.bat`, `publish_hotfix.bat`, `publish_ota_cloudflare.bat`
  - `scripts/marketing/` — devlog/Reddit/presentation/image helpers
  - `scripts/legacy_refactors/` — historical one-off Python migration scripts

---

## 4. "Where to Fix Bugs Fast" Cheat Sheet

| Symptom | Where to Look First | Verify With |
| --- | --- | --- |
| Camera snaps, pose lag, OpenXR drops, ASW pacing | `stereix-client/src/openxr/openxr_frame_submitter.cpp`, `stereix-client/src/core/frame_coordinator.cpp`, `stereix-client/src/vr/vr_pose_rig.cpp` | `test_openxr_pacing_lifecycle.exe`, `test_vr_pose_rig.exe`, `filter_vr_log.ps1` (`poseAge`, `drop=`) |
| Stereo blur, shimmer, OSR vs reprojection flicker, HUD overlap | `stereix-client/src/rendering/dx12/dx12_graphics_backend.cpp`, `dx12_ui_surface_tracker.cpp`, `stereix-client/shaders/osr_stereo.hlsl`, `stereo_reprojection.hlsl` | `test_dx12_command_state_tracker.exe`, `test_osr_projection_math.exe`, `filter_vr_log.ps1` (`osrExec`, `PRE-UI-RT`) |
| VR controls, Stick/Snap Turn, Layer 2 FPP camera/joints (RE Engine) | `stereix-client/src/hooks/input_manager.cpp`, `stereix-client/adapters/reengine/stereix_re_bridge.cpp` | `test_re_bridge_math.exe`, `test_dx12_resize_and_queue_capture.exe` |
| Menu hands rigging or pointer ray fading | `stereix-client/src/rendering/dx12/dx12_fpp_viewmodel.cpp`, `dx12_graphics_backend.cpp` | `test_phase1_pose_ledger_and_l2_camera.exe` |
| Profile settings / convergence reverted on launch | `stereix-client/launcher/electron/injectionManager.ts`, `stereix-client/profiles/`, `%LOCALAPPDATA%\Programs\launcher\resources\profiles\` | `cd stereix-client/launcher && npm run test:ci` |
| Config fields out of sync with launcher UI | `stereix-client/src/core/config_manager.cpp`, `stereix-client/launcher/src/types/index.ts` | `test_vr_hud_presentation.exe`, `npm run typecheck` |

---

## 5. Planned Modularization Roadmap (Dedicated Cleanup PR After VR Validation)

1. **Split the 3 largest monolith files:**
   - `stereix_re_bridge.cpp` (3,487 lines) -> separate camera/view hook, skeleton/mesh hiding, and body/input modules.
   - `dx12_graphics_backend.cpp` (1,758 lines) -> extract HUD/menu compositor + laser pointer helpers from `SubmitStereoFrame`.
   - `injectionManager.ts` (1,720 lines) -> split process/anti-cheat checks, profile resolution/merge, and OTA hash verification.
2. **Retire legacy vendored dependency directories (`deps/`, `external/`, `onnx_dml/`):** once verified unused by local/CI scripts, remove in one clean commit (`FetchContent` already fetches `onnxruntime` and `directml` under `build/_deps/`).
3. **Move or exclude in-repo SDK headers** (`vulkan_core.h`, `openxr.h`, `openxr_reflection.h`) in favor of FetchContent/SDK include paths so code search and indexers stay fast.
