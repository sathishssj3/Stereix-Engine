# Stereix Engine — Onimusha FPP Recovery: Stage A Baseline Snapshot Record

> **Status:** `VERIFIED` — `v0.1.150` Baseline Preserved & Working Tree Clean  
> **Date:** 2026-11-29  

---

## 1. Git Baseline Metadata

| Field | Exact Value |
| :--- | :--- |
| **Repository Root** | `c:/Users/sathi/.gemini/antigravity/scratch/Stereix-Engine` |
| **Original `HEAD` (`main`)** | `1e0ee855f8f8e6eff82b78a755e52d29386c1f1f` (`fix(security,engine,launcher): v0.1.122 root-cause security, VR stability & binary hardening`) — **unamended and untouched** |
| **Recovery Branch** | `recovery/onimusha-fpp-stage-a` |
| **Baseline Snapshot Commit SHA** | `4f6e68b134c94d9fcce9795487edb1876ef3b032` (`chore(baseline): preserve v0.1.150 working tree snapshot prior to Stage A`) |
| **Snapshot Diff Summary** | `171` files changed (`21,395` insertions, `1,380` deletions) |
| **Post-Snapshot Working Tree** | Clean (`git status --short` empty; `.git/info/exclude` preserves excluded local files on disk without deleting them) |

## 2. Version Metadata Captured in Snapshot (`4f6e68b1`)

| Component | File | Version |
| :--- | :--- | :--- |
| **C++ Engine (`NEXVR_ENGINE_VERSION`)** | `stereix-client/src/core/version.h` | `0.1.150` |
| **Electron Launcher** | `stereix-client/launcher/package.json` | `0.1.150` |
| **OTA Update Manifest (`engineVersion`)** | `updates/manifest.json` | `0.1.150` |
| **Prior Frozen Baseline Record** | `docs/m0_baseline_v0_1_149.md` | `0.1.149` (preserved verbatim) |
| **Phase 0 Source Audit** | `docs/investigations/onimusha_fpp_audit.md` | `Phase 0` |

---

## 3. Files Included in Snapshot (`4f6e68b1` — `171` files)

- **Core C++ Engine (`stereix-client/src/**`):** Modified + new files across `core/`, `heuristics/`, `hooks/`, `memory_scanner/`, `openxr/`, `rendering/` (including `dx12_command_state_tracker.*`, `dx12_dred_diagnostics.*`, `dx12_fpp_viewmodel.*`, `dx12_gpu_profiler.*`, `dx12_osr_reconstructor.*`, `dx12_ui_surface_tracker.*`, `dx12_upscaler_observer.*`), and `vr/` (`data_space_camera_adapter.*`, `external_adapter_bridge.*`, `hud_layer_controller.*`, `scene_mode_classifier.*`, `vr_pose_rig.*`, `vr_session_orchestrator.*`).
- **Engine Adapter SDK & RE Engine Bridge (`stereix-client/include/`, `stereix-client/adapters/`):** `stereix/engine_adapter_abi.h`, `reengine/stereix_re_bridge.cpp`, `reengine/stereix_re_bridge_math.h`, `reengine/include/reframework/API.{h,hpp}`.
- **Build, Shaders & Profiles:** `stereix-client/CMakeLists.txt`, `cmake/{Shaders,Testing}.cmake`, `stereix-client/shaders/{osr_stereo,stereo_reprojection}.hlsl`, `stereix-client/profiles/{custom_1794136173946_onimushawots.json,schema.json}`.
- **C++ Unit Tests & Testbed (`stereix-client/tests/`):** Updated existing suites plus `test_{data_space_camera_adapter,dx12_command_state_tracker,external_adapter_fpp,hud_layer_controller,osr_projection_math,re_bridge_math,scene_mode_classifier,universal_scanner,vr_pose_rig,vr_session_orchestrator}.cpp` and `testbed/stereix_vr_testbed.cpp`.
- **Launcher (`stereix-client/launcher/`):** `package.json`, `package-lock.json`, `electron-builder.config.js`, `electron/{configManager,injectionManager,utils}.ts`, `src/types/index.ts`, `e2e/regression-static.spec.ts`, `scripts/patch_installed_launcher.mjs`.
- **OTA Distribution (`updates/`):** `updates/manifest.json`, `updates/profiles/*`, `updates/shaders/{osr_stereo,stereo_reprojection}.hlsl`, and `updates/{vr-inject-cli.exe,vrinject.dll}` (already tracked in `1e0ee855` and hash-pinned by `updates/manifest.json`).
- **Cloudflare AI Worker & Site Assets:** `stereix-ai-worker/` (`package.json`, `src/index.ts`, `test/test_local.js`, `tsconfig.json`, `wrangler.toml`), `stereix-docs/landing-page/functions/_middleware.js`, `stereix-docs/landing-page/public/*` (updated favicons/fonts/webmanifest/`index.html`/`404.html`/`sitemap.xml`/`og-preview.*`, and intentional removal of legacy `public/banners/*`).
- **Scripts, Docs & Custom Skills:** `scripts/test_e2e_injection.ps1`, `docs/devlog_01_reddit.md`, `docs/m0_baseline_v0_1_149.md`, `docs/project_memory.md`, `docs/investigations/onimusha_fpp_audit.md`, `AGENTS.md`, `skills-lock.json`, `assets/brand/*` (`1.27 MB`), `.agents/skills/stereix-flat-to-vr/*`, and `.agents/skills/untangle-codebase/*`.

---

## 4. Files Excluded from Commit (Preserved Intact on Disk via `.git/info/exclude`)

None of these files were deleted; all remain on disk and are excluded only via `.git/info/exclude`:

| Path / Pattern | Size / Scope | Exclusion Reason |
| :--- | :--- | :--- |
| `unslop/` | `61` files (`3.83 MB`) | Contains an embedded third-party `.git/` repository; committing would create an unconfigured gitlink/submodule. |
| `launch-video/`, `saas-launch-reel/`, `marketing/` | `~613 MB` | Generated `.mp4` promo videos, `.wav` audio mixes, and bundled `node_modules` (`chromium-bidi`, `p5`, `playwright-core`) — unnecessary large generated media/dependency artifacts. |
| `scratch_app_vid/` | `13` files (`9.31 MB`) | Extracted JPEG video frames (`frame_00..12.jpg`) — temporary scratch data. |
| `assets/banner_*.html`, `assets/youtube_banner_unslop.html`, `assets/banners/banner_*`, `assets/banners/gta6_*`, `assets/banners/reddit-banner-1200x380.png`, `assets/banners/youtube_banner_2048x1152.png`, `create_*.py`, `test_render.html` | `~48 MB` | Generated large banner HTML/PNG renders and one-off generation scratch files. |
| `stereix-docs/landing-page/render_all_banners.js`, `render_context_banners.js` | `2` files | Contain hardcoded machine-specific local paths (`C:\Users\sathi\Desktop\...`, `Downloads\...`). |
| `.gemini/` | `18` files (`0.30 MB`) | IDE/agent extension prompts; not product source code. |
| `.agents/skills/{3d-animator,animated-chart,apple-launch-film,brag,brand-intake,launch-video,loop-cover,milestone-reveal,model-showdown,motion-*,newsletter-promo,reel-export,reference-to-motion,title-sequence-3d,vox-explainer}/` | `~31 MB` | External third-party skill kits containing `.mp3`/`.ogg`/`.wav` SFX packs, `.ttf` fonts, and `.pdf` assets (`skills-lock.json` tracks their registry metadata cleanly). |
| `scripts/{ask_nvidia_nim.mjs,devlog_writer.js,generate_sdk_pptx.py,marketing_engine.js,post_reddit.py,reddit_autopublish.js,reddit_poster.js}` | `7` helper scripts | Non-engine social/presentation helpers (verified free of hardcoded API keys/secrets; kept out of engine/recovery baseline commit to avoid mixing unrelated automation). |
| Already `.gitignore`d paths (`build/`, `models/`, `*.log`, `.env`, `.dev.vars`, `waitlist-subscribers.*`, `node_modules/`, etc.) | Build / local runtime / secrets | Excluded by `.gitignore`; confirmed clean via secret scan prior to snapshot creation. |

---

## 5. Rollback Instructions

- **Restore exact pre-Stage-A `v0.1.150` baseline (`4f6e68b1`):**
  ```powershell
  git checkout recovery/onimusha-fpp-stage-a
  git reset --hard 4f6e68b134c94d9fcce9795487edb1876ef3b032
  ```
- **Revert Stage A commits only (while keeping history):**
  ```powershell
  git revert <stage_a_commit_sha>..HEAD
  ```
- **Return to untouched upstream `v0.1.122` (`main`):**
  ```powershell
  git checkout main
  ```
