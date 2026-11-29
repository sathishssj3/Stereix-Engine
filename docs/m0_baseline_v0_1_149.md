# Stereix Engine — Milestone 0 (`M0`) Baseline Freeze & Validation Record (`v0.1.149`)

> **Date:** 2026-11-29  
> **Frozen Version:** `v0.1.149` (git base `1e0ee855` + uncommitted working tree frozen before `M1`)  
> **Hardware / Environment:** Windows 10/11 Build 26300 x64 | NVIDIA GeForce RTX 3050 6GB Laptop GPU (Driver `32.0.16.2124`) + Intel UHD Graphics (`32.0.101.7026`) | SteamVR/OpenXR `v2.18.4` (`steamxr_win64.json`)

---

## 1. Frozen `v0.1.149` Binary Inventory (SHA-256)

No shipping binary, hook, shader, OpenXR manager, or launcher file was modified during `M0`. All `v0.1.149` artifacts remain bit-for-bit identical before and after adding the non-shipping `stereix_vr_testbed` executable:

| Artifact | Size (bytes) | SHA-256 |
|---|---:|---|
| `build/bin/vrinject.dll` | 1,975,712 | `F8DB43E8992563AD29EDD8301FD031A633C6724DBACEE408F9C1D7F36AD1886C` |
| `build/bin/vr-inject-cli.exe` | 182,176 | `6CF349B87EC6F61B5BE4D6CF10E7856356AA48FFD4B55436B14EACB3AC9D2CD8` |
| `build/bin/proxy/dxgi.dll` | 34,208 | `F2DDAC0880C07D3D938C67F5CFF73E291C5AC80F46FB1E2FA17FA40980C016CF` |
| `build/bin/proxy/d3d11.dll` | 35,232 | `8484B9CAEC77ACE5BC4BE0F357552F7EAC31C68D511DFBFFEDAC97444E853036` |
| `build/bin/adapters/reengine/stereix_re_bridge.dll` | 73,120 | `37FA1810FE93C0107B63BD928EE8099B8DF1E24B3F83303FC8CB6A4D1803515D` |
| `build/bin/onnxruntime.dll` | 13,165,088 | `AF7C0811957EC3424F2610DD783AB7C91ACC04D21C4E6CCD8C6E8A3FFAD03187` |
| `build/bin/DirectML.dll` | 14,021,152 | `5AB77CC5DB8E1544D386FD28586598317DA8DCBEF098FB86D8D8A60E739E0E5D` |
| `C:\Games\Onimusha - Way of the Sword\dinput8.dll` | 21,987,328 | `F558DF62CEA896B725509E8697B87F36D9813658F2CBA52C2D15BCA2F6712169` |

---

## 2. OpenXR & Headset Hardware Attachment Audit

* **Active OpenXR Runtime:** `SteamVR/OpenXR` (`v2.18.4`) via `C:\Program Files (x86)\Steam\steamapps\common\SteamVR\steamxr_win64.json`
* **Enumerated Instance Extensions (42 total):** `XR_KHR_composition_layer_depth=1`, `XR_FB_display_refresh_rate=1`, **`XR_FB_foveation=0`**, `XR_EXT_eye_gaze_interaction=1`, `XR_EXT_hand_tracking=1`
* **SteamVR Null Driver vs. Physical Headset Separation:**
  * Active `xrGetSystem`: `HMD='SteamVR/OpenXR : null'`, `RecommendedEye=1812x2016`, `90.0 Hz`, `steamvr.vrsettings` -> `"forcedDriver": "null"`, `"ActualHMDDriver": "null"`.
  * **Physical HMD status:** No physical headset (Quest 3 / Index / PSVR2 / Vive) is attached over USB/DisplayPort/PnP, and `adb` is not installed. **All live OpenXR runs in `M0` reflect SteamVR Null Driver only — real physical HMD testing remains pending.**

---

## 3. Standalone `stereix_vr_testbed` (`M0` Scenarios #1, #2, #3, #4, #6)

* **Release run (`--osr-iters 150 --xr-frames 90`) & D3D12 Debug Layer run (`--d3d12-debug --osr-iters 30 --xr-frames 30`):** Both passed **5 / 5** scenarios (`S1=PASS S2=PASS S3=PASS S4=PASS S6=PASS`, exit `0`).
* **`[Measured Baseline]` GPU / CPU Benchmarks on RTX 3050 6GB Laptop GPU:**
  * `DX12OsrReconstructor` compute pass (`1280x720`, 4 passes × 2 eyes, 150 iterations): `mean = 0.500 ms` (`min = 0.500 ms`, `p95 = 0.501 ms`, `max = 0.501 ms`).
  * DX12 record + queue execute + fence wait (`1280x720`): `mean = 0.875 ms` (`p95 = 1.723 ms`); under D3D12 Debug Layer (`30` iterations): GPU `mean = 0.500 ms`, submit+wait `mean = 1.142 ms` (`p95 = 1.929 ms`), `0` device removals.
  * Ground-truth stereo parallax (`1.2 m` foreground pillar vs `60 m` background): `L_x = 657.000 px`, `R_x = 622.500 px`, `Δx(L - R) = +34.500 px`.
  * DX12 scratch resize storm (8 cycles up to `1812x2016`): `PASS`, `DeviceRemoved = 0x0`.
  * SteamVR Null Driver `OpenXRFrameSubmitter` (`90/90` DX12 frames acquired & ended): `mean = 14.161 ms`, `p95 = 16.044 ms` CPU pacing loop, `DeviceRemoved = 0x0`.
  * `DepthValidator` audit vs `1920x1080` swapchain: `1920x1080 = PASS`, `960x540 = PASS`, `768x768 = REJ(square_shadow_map)`, **`428x240 = ACCEPT_LOW_RES`** (confirms why `M1` needs the stricter 9-gate DRS/resolution floor).

---

## 4. Live Game Validation Audit (*Onimusha: Way of the Sword*, `02:34:06 – 02:35:38`)

* **What Worked (SteamVR Null Driver):**
  * `dinput8.dll` (REFramework) kept internal VR dormant (`[VR] Stereix Engine bridge detected; keeping internal REFramework VR runtime dormant`).
  * `stereix_re_bridge.dll` loaded, created `Local\StereixLayer2AdapterBridge_v1`, and connected (`hostHeartbeat=510`, `caps=0x000001A7`).
  * `VrSessionOrchestrator` registered `StereixREEngineBridge` and auto-selected `EyeLevelFirstPerson`.
  * `OpenXR` session reached `FOCUSED` (`90.0 FPS` reported by `frame_coordinator.cpp`, up through Frame `1800+`).
* **Known Failures Observed in Live Session:**
  1. **TDB Resolution Silent Failure (`stereix_re_bridge.cpp`):** `re_bridge.log` stopped after `Stereix host connected (hostHeartbeat=510)` — `TryResolveSdk()` returned early because one or more of `app.CameraManager` / `app.cInGameCameraOperator` / `app.GameCameraController` / `ace.cCameraParam` / `app.mcCam_CameraCollision` did not match *OnimushaWotS.exe*'s TDB schema, while `re2_framework_log.txt` recorded `Failed to get type info: unknown exception`. Third-person camera override (`cameraWriteApplied`) never engaged (`gameProj=(m00=0.000,m11=0.000)`).
  2. **DX12 GPU Hang (`0x887A0006`):** At `02:35:02.203`, `Dx12LifecycleManager` hit `DXGI_ERROR_DEVICE_REMOVED` (`GetDeviceRemovedReason(): 0x887A0006`), `REFramework` logged `Present failed: -7785fffb` (`0x887A0005`), and `REFramework` repeatedly attempted `[PointerHook]` rehooks against DX12/Streamline alongside `vrinject.dll` MinHook detours.
  3. **Sub-Threshold Depth Selection & Scan Stalls:** `DepthLockManager` scored `428x240` (`fmt=20`, `~22.3%` of `1920x1080`) and `[STEREO-DIAG]` alternated `osrExec=0` / `depthValid=0 NotTracked`; `PageScanner` sweeps took `3,945–4,425 ms` and later aborted after `18,172 ms > 10,000 ms` budget.
  4. **Config Drift & Missing GPU Profiler Telemetry:** `C:\Games\Onimusha - Way of the Sword\vrinject.json` still held `"engine": "Generic"` even though `EngineDetector` identified `Capcom RE Engine`; `DX12GpuProfiler` per-frame GPU timing was not surfaced in `vrinject.log`.
