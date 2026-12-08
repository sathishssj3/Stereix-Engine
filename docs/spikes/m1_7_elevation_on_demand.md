# Engineering Spike M1.7 — Elevation-on-Demand Injection Analysis

**Status:** Spike Complete — **GO** (Ready for M2/M1.7 toggle once Owner Decision #1 is approved)  
**Verified Against:** `build/bin/vrinject.dll` (`dumpbin /DEPENDENTS`, 2026-12-08) & `stereix::injector::ProbeElevationRequirement`

---

## 1. Question Answered
Can STEREIX inject `vrinject.dll` into standard single-player Windows PC games **without UAC elevation**, reserving UAC prompts strictly for cases that genuinely require Administrator rights?

---

## 2. Verified Import Dependency Audit (`build/bin/vrinject.dll`)

`dumpbin /DEPENDENTS build\bin\vrinject.dll` confirms that out of 27 DLL imports, **26** are standard Windows inbox / VC++ runtime DLLs (`d3d11.dll`, `d3d12.dll`, `dxgi.dll`, `D3DCOMPILER_47.dll`, `vulkan-1.dll`, `SHELL32.dll`, `ole32.dll`, `MFPlat.DLL`, `MFReadWrite.dll`, `ADVAPI32.dll`, `KERNEL32.dll`, `USER32.dll`, `MSVCP140.dll`, `IMM32.dll`, `VCRUNTIME140*.dll`, `api-ms-win-crt-*.dll`).

The **ONLY non-system static import** requiring proximity/search-path resolution is:
- **`onnxruntime.dll`** *(which in turn optionally loads `DirectML.dll`)*

Currently, `injectionManager.ts` + `vr-inject-cli.exe` copy `vrinject.dll`, `onnxruntime.dll`, and `DirectML.dll` into the game's binary directory (`targetExeDir`), which triggers UAC whenever the game sits inside `C:\Program Files\...`, `C:\Program Files (x86)\...`, or `C:\XboxGames\...`.

---

## 3. Live Non-Admin Integrity Probe (`ipc_channel.cpp`)

`ProbeElevationRequirement(DWORD targetPid)` checks:
1. Current process vs target process token integrity RID (`SECURITY_MANDATORY_MEDIUM_RID` vs `HIGH_RID`), and
2. Whether least-privilege `OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ)` succeeds without UAC.

For same-user, Medium-integrity desktop games (Steam, Epic, standalone user-folder installs), Windows grants full handle access from an unprivileged Medium-integrity launcher process.

---

## 4. Safe Non-Admin Injection Design (Zero Game-Folder Mutation)

1. Mark `onnxruntime.dll` as `/DELAYLOAD:onnxruntime.dll` on `vrinject.dll` (linking `delayimp.lib`).
2. Before any ONNX/DirectML symbol runs (after `DllMain` Loader Lock exits, inside `RuntimeState` worker thread), call:
   - `AddDllDirectory(vrinjectSelfDir)` + `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS)`, OR `LoadLibraryExW(selfDir + L"\\onnxruntime.dll", nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)`.
3. Because `vr-inject-cli.exe` passes the verified `vrinject.dll` path directly to `LoadLibraryW`, **nothing needs to be copied into a read-only `Program Files` game directory for standard live injection!**
4. Cache `(mainExe)` writeability & `ProbeElevationRequirement(targetPid)` result:
   - **Non-elevated fast path (Zero UAC):** Game is Medium-integrity same user AND not using proxy DLL deployment (`dxgi.dll`/`d3d11.dll`).
   - **Elevated fallback path (UAC `-Verb RunAs`):** Triggered ONLY when:
     - `ProbeElevationRequirement(targetPid).canInjectWithoutElevation == false` (game runs elevated / Administrator), OR
     - Game profile explicitly requires proxy DLL installation into a protected ACL directory (`Program Files`, `XboxGames`).

---

## 5. Recommendation

- **Verdict: GO.** Implementing `/DELAYLOAD:onnxruntime.dll` + `ProbeElevationRequirement` eliminates UAC prompts for the vast majority of Steam/user-installed single-player titles while shrinking the elevated attack surface further and removing unnecessary file writes to game folders (aligned with our *"zero game mutation"* principle).
- **Precondition before enabling by default:** Confirm Windows Defender / SmartScreen tolerance for `LoadLibraryW` across `%LOCALAPPDATA%\Programs\... -> Game` on signed builds and update `SEC-01` tests after Owner Decision #1 approval.
