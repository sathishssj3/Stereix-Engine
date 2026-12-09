#include "launch_gate.h"
#include "injector_security.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <TlHelp32.h>
#include <Psapi.h>
#include <bcrypt.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace stereix {
namespace injector {
namespace {

std::string NormalizeTokenLower(const std::string& s) {
    std::string out = ToLowerAscii(s);
    for (char& ch : out) {
        if (ch == '\\') ch = '/';
    }
    return out;
}

std::string ExtractPathBasenameLowerAscii(const std::string& s) {
    std::string norm = NormalizeTokenLower(s);
    size_t pos = norm.find_last_of('/');
    return (pos == std::string::npos) ? norm : norm.substr(pos + 1);
}

bool MatchesEntry(const std::string& observed, const std::string& pattern) {
    const std::string obsNorm = NormalizeTokenLower(observed);
    const std::string obsBase = ExtractPathBasenameLowerAscii(observed);
    const std::string patNorm = NormalizeTokenLower(pattern);
    if (patNorm.empty()) return false;
    if (obsBase == patNorm || obsNorm == patNorm) return true;
    // Guard short driver/service tokens (e.g. "vgc", "vgk") from accidental substring matches
    if (patNorm.size() < 6) return false;
    return obsNorm.find(patNorm) != std::string::npos;
}

std::string FindFirstSignalMatch(
    const std::vector<std::string>& observedList,
    const std::vector<std::string>& patterns) {
    for (const auto& obs : observedList) {
        for (const auto& pat : patterns) {
            if (MatchesEntry(obs, pat)) {
                return obs + " (matched: " + pat + ")";
            }
        }
    }
    return {};
}

bool ReadStringArrayRequired(
    const nlohmann::json& obj,
    const char* key,
    std::vector<std::string>& out,
    std::string& errOut) {
    if (!obj.contains(key) || !obj[key].is_array()) {
        errOut = std::string("Missing or non-array policy field: ") + key;
        return false;
    }
    out.clear();
    for (const auto& elem : obj[key]) {
        if (!elem.is_string()) {
            errOut = std::string("Non-string entry in policy array: ") + key;
            return false;
        }
        out.push_back(NormalizeTokenLower(elem.get<std::string>()));
    }
    return true;
}

bool ParseTierRules(
    const nlohmann::json& obj,
    AntiCheatTierRules& out,
    std::string& errOut) {
    if (!obj.is_object()) {
        errOut = "Anti-cheat tier block is not a JSON object";
        return false;
    }
    return ReadStringArrayRequired(obj, "processes", out.processes, errOut) &&
           ReadStringArrayRequired(obj, "services_and_drivers", out.servicesAndDrivers, errOut) &&
           ReadStringArrayRequired(obj, "modules", out.modules, errOut) &&
           ReadStringArrayRequired(obj, "install_markers", out.installMarkers, errOut);
}

bool ValidateHeaderFields(const nlohmann::json& root, uint64_t& outExpiresAt, std::string& errOut) {
    if (!root.is_object()) {
        errOut = "Policy root must be a JSON object";
        return false;
    }
    if (!root.contains("schemaVersion") || !root["schemaVersion"].is_number_unsigned() ||
        root["schemaVersion"].get<uint64_t>() != 1u) {
        errOut = "Unsupported or missing policy schemaVersion (expected 1)";
        return false;
    }
    if (!root.contains("expiresAt") || !root["expiresAt"].is_number_unsigned() ||
        root["expiresAt"].get<uint64_t>() == 0u) {
        errOut = "Missing or invalid policy expiresAt timestamp";
        return false;
    }
    outExpiresAt = root["expiresAt"].get<uint64_t>();
    return true;
}

bool ReadFileBytesAndSha256Upper(
    const std::wstring& filePath,
    std::string& outBytes,
    std::wstring& outSha256Upper,
    std::string& errOut) {
    outBytes.clear();
    outSha256Upper.clear();

    if (filePath.empty() || HasPathTraversal(filePath) || IsReparsePointPath(filePath)) {
        errOut = "Unsafe or reparse-point policy file path rejected";
        return false;
    }
    HANDLE hFile = ::CreateFileW(
        filePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        errOut = "Unable to open policy file: " + WideToUtf8(filePath);
        return false;
    }

    BY_HANDLE_FILE_INFORMATION fileInfo{};
    LARGE_INTEGER sizeLi{};
    if (!::GetFileInformationByHandle(hFile, &fileInfo) ||
        (fileInfo.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
        !::GetFileSizeEx(hFile, &sizeLi) || sizeLi.QuadPart <= 0 || sizeLi.QuadPart > 4 * 1024 * 1024) {
        ::CloseHandle(hFile);
        errOut = "Invalid policy file attributes or size: " + WideToUtf8(filePath);
        return false;
    }

    outBytes.resize(static_cast<size_t>(sizeLi.QuadPart));
    DWORD readBytes = 0;
    if (!::ReadFile(hFile, outBytes.data(), static_cast<DWORD>(outBytes.size()), &readBytes, nullptr) ||
        readBytes != outBytes.size()) {
        ::CloseHandle(hFile);
        outBytes.clear();
        errOut = "Failed reading policy file: " + WideToUtf8(filePath);
        return false;
    }
    ::CloseHandle(hFile);

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        errOut = "BCryptOpenAlgorithmProvider failed for policy SHA-256";
        return false;
    }
    DWORD cbData = 0, cbObj = 0, cbHash = 0;
    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PBYTE>(&cbObj), sizeof(DWORD), &cbData, 0) != 0 ||
        BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PBYTE>(&cbHash), sizeof(DWORD), &cbData, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        errOut = "BCryptGetProperty failed for policy SHA-256";
        return false;
    }
    std::vector<BYTE> objBuf(cbObj);
    std::vector<BYTE> hashBuf(cbHash);
    if (BCryptCreateHash(hAlg, &hHash, objBuf.data(), cbObj, nullptr, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        errOut = "BCryptCreateHash failed";
        return false;
    }
    bool hashed = BCryptHashData(hHash, reinterpret_cast<PUCHAR>(outBytes.data()),
                                 static_cast<ULONG>(outBytes.size()), 0) == 0 &&
                  BCryptFinishHash(hHash, hashBuf.data(), cbHash, 0) == 0;
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    if (!hashed) {
        errOut = "Failed computing SHA-256 digest of policy file";
        return false;
    }

    wchar_t hex[3];
    outSha256Upper.reserve(static_cast<size_t>(cbHash) * 2);
    for (DWORD i = 0; i < cbHash; ++i) {
        swprintf_s(hex, L"%02X", hashBuf[i]);
        outSha256Upper += hex;
    }
    return true;
}

std::string CheckTierSignals(
    const AntiCheatTierRules& rules,
    const LaunchGateInput& input) {
    if (std::string m = FindFirstSignalMatch(input.runningProcesses, rules.processes); !m.empty()) {
        return "process:" + m;
    }
    if (std::string m = FindFirstSignalMatch(input.runningServicesAndDrivers, rules.servicesAndDrivers); !m.empty()) {
        return "service_or_driver:" + m;
    }
    if (std::string m = FindFirstSignalMatch(input.targetLoadedModules, rules.modules); !m.empty()) {
        return "loaded_module:" + m;
    }
    if (std::string m = FindFirstSignalMatch(input.installDirEntries, rules.installMarkers); !m.empty()) {
        return "install_marker:" + m;
    }
    return {};
}

} // namespace

bool LoadPolicyBundleFromJsonStrings(
    const std::string& acJson,
    const std::string& conflictJson,
    const std::string& ksJson,
    PolicyBundle& out,
    std::string& errOut) {
    out = PolicyBundle{};
    try {
        auto ac = nlohmann::json::parse(acJson);
        auto cf = nlohmann::json::parse(conflictJson);
        auto ks = nlohmann::json::parse(ksJson);

        uint64_t expAc = 0, expCf = 0, expKs = 0;
        if (!ValidateHeaderFields(ac, expAc, errOut) ||
            !ValidateHeaderFields(cf, expCf, errOut) ||
            !ValidateHeaderFields(ks, expKs, errOut)) {
            return false;
        }
        out.minExpiresAt = (std::min)({expAc, expCf, expKs});

        if (!ac.contains("tier3_non_overridable") ||
            !ParseTierRules(ac["tier3_non_overridable"], out.tier3, errOut)) {
            if (errOut.empty()) errOut = "Missing tier3_non_overridable block";
            return false;
        }
        if (!ac.contains("tier2_offline_proof_required") ||
            !ParseTierRules(ac["tier2_offline_proof_required"], out.tier2, errOut)) {
            if (errOut.empty()) errOut = "Missing tier2_offline_proof_required block";
            return false;
        }

        if (!ReadStringArrayRequired(cf, "hard_refuse_modules", out.conflicts.hardRefuseModules, errOut) ||
            !ReadStringArrayRequired(cf, "coexist_hookchain_warnings", out.conflicts.coexistHookchainWarnings, errOut) ||
            !ReadStringArrayRequired(cf, "idle_loaders_allowed", out.conflicts.idleLoadersAllowed, errOut) ||
            !ReadStringArrayRequired(cf, "runtime_client_modules", out.conflicts.runtimeClientModules, errOut)) {
            return false;
        }
        if (!cf.contains("coexist_openxr_layers") || !cf["coexist_openxr_layers"].is_object()) {
            errOut = "Missing coexist_openxr_layers object";
            return false;
        }
        const auto& layers = cf["coexist_openxr_layers"];
        if (!ReadStringArrayRequired(layers, "ofxr_bridge", out.conflicts.ofxrBridgeSignals, errOut) ||
            !ReadStringArrayRequired(layers, "openxr_toolkit", out.conflicts.openxrToolkitSignals, errOut)) {
            return false;
        }

        if (!ReadStringArrayRequired(ks, "revokedBuildKeys", out.killSwitch.revokedBuildKeys, errOut) ||
            !ReadStringArrayRequired(ks, "revokedVersions", out.killSwitch.revokedVersions, errOut)) {
            return false;
        }

        out.valid = true;
        return true;
    } catch (const std::exception& ex) {
        out = PolicyBundle{};
        errOut = std::string("Policy JSON parse error: ") + ex.what();
        return false;
    }
}

bool LoadPolicyBundleFromDirectory(
    const std::wstring& policyDir,
    const std::wstring& expectedAcSha256,
    const std::wstring& expectedConflictSha256,
    const std::wstring& expectedKsSha256,
    PolicyBundle& out,
    std::string& errOut) {
    out = PolicyBundle{};
    if (policyDir.empty() || HasPathTraversal(policyDir) || IsReparsePointPath(policyDir)) {
        errOut = "Invalid or reparse-point policy directory";
        return false;
    }

    const std::wstring acPath = policyDir + L"\\anticheat_signatures.json";
    const std::wstring cfPath = policyDir + L"\\known_vr_injectors.json";
    const std::wstring ksPath = policyDir + L"\\killswitch.json";

    std::string acBytes, cfBytes, ksBytes;
    std::wstring acHash, cfHash, ksHash;
    if (!ReadFileBytesAndSha256Upper(acPath, acBytes, acHash, errOut) ||
        !ReadFileBytesAndSha256Upper(cfPath, cfBytes, cfHash, errOut) ||
        !ReadFileBytesAndSha256Upper(ksPath, ksBytes, ksHash, errOut)) {
        return false;
    }

    auto digestMatches = [](const std::wstring& actualUpper, const std::wstring& expected) -> bool {
        if (expected.empty()) return true;
        if (actualUpper.size() != expected.size()) return false;
        for (size_t i = 0; i < actualUpper.size(); ++i) {
            if (::towupper(actualUpper[i]) != ::towupper(expected[i])) return false;
        }
        return true;
    };

    if (!digestMatches(acHash, expectedAcSha256) ||
        !digestMatches(cfHash, expectedConflictSha256) ||
        !digestMatches(ksHash, expectedKsSha256)) {
        errOut = "Policy bundle SHA-256 verification failed (fail closed)";
        return false;
    }

    return LoadPolicyBundleFromJsonStrings(acBytes, cfBytes, ksBytes, out, errOut);
}

LaunchGateDecision EvaluateLaunchGate(
    const PolicyBundle& policy,
    const LaunchGateInput& input) {
    LaunchGateDecision d{};
    if (!policy.valid) {
        d.verdict = LaunchVerdict::RefusePolicyCorrupt;
        d.reason = "Safety policy bundle is missing, invalid, or failed integrity verification (fail closed).";
        return d;
    }

    if (input.nowUnixSeconds > 0 && policy.minExpiresAt > 0 && input.nowUnixSeconds > policy.minExpiresAt) {
        d.policyStaleWarning = true;
        d.warnings.push_back("Offline safety policy bundle has passed its expiresAt timestamp; refresh via update channel.");
    }

    // 1. Kill-switch check
    if (!input.buildKey.empty()) {
        const std::string keyLower = NormalizeTokenLower(input.buildKey);
        for (const auto& revoked : policy.killSwitch.revokedBuildKeys) {
            if (keyLower == revoked) {
                d.verdict = LaunchVerdict::RefuseKillSwitch;
                d.matchedSignal = input.buildKey;
                d.reason = "This game build is blocked by the signed STEREIX kill-switch policy.";
                return d;
            }
        }
    }
    if (!input.engineVersion.empty()) {
        const std::string verLower = NormalizeTokenLower(input.engineVersion);
        for (const auto& revoked : policy.killSwitch.revokedVersions) {
            if (verLower == revoked) {
                d.verdict = LaunchVerdict::RefuseKillSwitch;
                d.matchedSignal = input.engineVersion;
                d.reason = "This STEREIX engine version has been revoked by the kill-switch policy.";
                return d;
            }
        }
    }

    // 2. Per-launch Anti-Cheat Gate (runs EVERY launch before ack/profile bypass checks)
    if (std::string t3Match = CheckTierSignals(policy.tier3, input); !t3Match.empty()) {
        d.verdict = LaunchVerdict::RefuseAntiCheatTier3;
        d.matchedSignal = t3Match;
        d.reason = "Non-overridable Tier 3 Anti-Cheat detected (" + t3Match + "). Injection refused.";
        return d;
    }

    if (std::string t2Match = CheckTierSignals(policy.tier2, input); !t2Match.empty()) {
        if (!input.offlineLaunchProofVerified) {
            d.verdict = LaunchVerdict::RefuseAntiCheatTier2NoOfflineProof;
            d.matchedSignal = t2Match;
            d.reason = "Tier 2 Anti-Cheat detected (" + t2Match + ") without verified offline/AC-disabled launch proof.";
            return d;
        }
        d.warnings.push_back("Tier 2 Anti-Cheat files present (" + t2Match + "), allowed via verified offline launch proof.");
    }

    // 3. Conflicting VR Injector refusal (hard block)
    if (std::string modConflict = FindFirstSignalMatch(input.targetLoadedModules, policy.conflicts.hardRefuseModules);
        !modConflict.empty()) {
        d.verdict = LaunchVerdict::RefuseConflictingInjector;
        d.matchedSignal = modConflict;
        d.reason = "Conflicting VR injector detected in target process (" + modConflict + "). Refusing dual injection.";
        return d;
    }
    if (std::string procConflict = FindFirstSignalMatch(input.runningProcesses, policy.conflicts.hardRefuseModules);
        !procConflict.empty()) {
        d.verdict = LaunchVerdict::RefuseConflictingInjector;
        d.matchedSignal = procConflict;
        d.reason = "Conflicting VR injector process detected (" + procConflict + "). Refusing dual injection.";
        return d;
    }

    // 4. OpenXR Layer & Hookchain Coexistence (graceful yield / warn; never hard-refuse)
    auto checkCoexist = [&](const std::vector<std::string>& sigs) -> std::string {
        if (sigs.empty()) return {};
        if (std::string m = FindFirstSignalMatch(input.activeOpenXrLayers, sigs); !m.empty()) return m;
        if (std::string m = FindFirstSignalMatch(input.targetLoadedModules, sigs); !m.empty()) return m;
        if (std::string m = FindFirstSignalMatch(input.runningProcesses, sigs); !m.empty()) return m;
        return {};
    };
    if (std::string ofxrMatch = checkCoexist(policy.conflicts.ofxrBridgeSignals); !ofxrMatch.empty()) {
        d.suppressInternalAsw = true;
        d.warnings.push_back("OFXR-Bridge layer detected (" + ofxrMatch + "); suppressing internal STEREIX ASW synthesis.");
    }
    if (std::string oxrtMatch = checkCoexist(policy.conflicts.openxrToolkitSignals); !oxrtMatch.empty()) {
        d.suppressInternalVrs = true;
        d.warnings.push_back("OpenXR-Toolkit layer detected (" + oxrtMatch + "); yielding internal VRS foveation control.");
    }
    if (std::string hcMatch = FindFirstSignalMatch(input.targetLoadedModules, policy.conflicts.coexistHookchainWarnings);
        !hcMatch.empty()) {
        d.warnings.push_back("Third-party graphics hookchain active (" + hcMatch + "); monitor hook compatibility in diagnostics.");
    }

    // 5. Native-VR Session Check (Idle openxr_loader.dll / openvr_api.dll NEVER triggers refusal)
    if (input.gameOwnsActiveXrSession) {
        d.verdict = LaunchVerdict::SkipAlreadyNativeVR;
        d.reason = "already VR, skipping injection (game owns an active XR session).";
        return d;
    }
    if (input.isLateAttach) {
        const std::string loaderHit = FindFirstSignalMatch(input.targetLoadedModules, policy.conflicts.idleLoadersAllowed);
        const std::string runtimeHit = FindFirstSignalMatch(input.targetLoadedModules, policy.conflicts.runtimeClientModules);
        if (!loaderHit.empty() && !runtimeHit.empty()) {
            d.verdict = LaunchVerdict::RequireUserPromptLateAttachVR;
            d.matchedSignal = loaderHit + " + " + runtimeHit;
            d.reason = "Target process has both an XR loader and a runtime client DLL loaded on late attach; confirm game is not already running native VR.";
            return d;
        }
    }

    // 6. Untested Single-Player Acknowledgment (only after AC/conflict/native-VR gates pass)
    if (!input.hasVerifiedProfile && !input.userAcknowledgedUntested) {
        d.verdict = LaunchVerdict::RequireUntestedAck;
        d.reason = "No verified profile for this build; single-player user acknowledgment required before injection.";
        return d;
    }

    d.verdict = LaunchVerdict::Allow;
    d.reason = "Launch gate passed.";
    return d;
}

std::vector<std::string> CollectRunningProcessesLower() {
    std::vector<std::string> procs;
    HANDLE hSnap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) return procs;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (::Process32FirstW(hSnap, &pe)) {
        do {
            procs.push_back(NormalizeTokenLower(WideToUtf8(pe.szExeFile)));
        } while (::Process32NextW(hSnap, &pe));
    }
    ::CloseHandle(hSnap);
    return procs;
}

std::vector<std::string> CollectRunningServicesAndDriversLower() {
    std::vector<std::string> names;
    SC_HANDLE hScm = ::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    if (!hScm) return names;

    DWORD bytesNeeded = 0, servicesReturned = 0, resumeHandle = 0;
    ::EnumServicesStatusExW(
        hScm,
        SC_ENUM_PROCESS_INFO,
        SERVICE_WIN32 | SERVICE_DRIVER,
        SERVICE_ACTIVE,
        nullptr,
        0,
        &bytesNeeded,
        &servicesReturned,
        &resumeHandle,
        nullptr);

    if (bytesNeeded > 0 && bytesNeeded <= 16 * 1024 * 1024) {
        std::vector<BYTE> buf(bytesNeeded);
        if (::EnumServicesStatusExW(
                hScm,
                SC_ENUM_PROCESS_INFO,
                SERVICE_WIN32 | SERVICE_DRIVER,
                SERVICE_ACTIVE,
                buf.data(),
                bytesNeeded,
                &bytesNeeded,
                &servicesReturned,
                &resumeHandle,
                nullptr)) {
            const auto* entries = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
            names.reserve(servicesReturned);
            for (DWORD i = 0; i < servicesReturned; ++i) {
                if (entries[i].lpServiceName) {
                    names.push_back(NormalizeTokenLower(WideToUtf8(entries[i].lpServiceName)));
                }
            }
        }
    }
    ::CloseServiceHandle(hScm);
    return names;
}

std::vector<std::string> CollectProcessModulesLower(unsigned long pid) {
    std::vector<std::string> mods;
    if (pid <= 4) return mods;
    HANDLE hSnap = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (hSnap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        if (::Module32FirstW(hSnap, &me)) {
            do {
                if (me.szExePath[0] != L'\0') {
                    mods.push_back(NormalizeTokenLower(WideToUtf8(me.szExePath)));
                } else {
                    mods.push_back(NormalizeTokenLower(WideToUtf8(me.szModule)));
                }
            } while (::Module32NextW(hSnap, &me));
        }
        ::CloseHandle(hSnap);
        return mods;
    }

    HANDLE hProc = ::OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (hProc) {
        HMODULE hMods[1024];
        DWORD needed = 0;
        if (::EnumProcessModules(hProc, hMods, sizeof(hMods), &needed)) {
            const DWORD count = (std::min)(needed / static_cast<DWORD>(sizeof(HMODULE)), 1024ul);
            wchar_t pathBuf[MAX_PATH] = {};
            for (DWORD i = 0; i < count; ++i) {
                if (::GetModuleFileNameExW(hProc, hMods[i], pathBuf, MAX_PATH)) {
                    mods.push_back(NormalizeTokenLower(WideToUtf8(pathBuf)));
                }
            }
        }
        ::CloseHandle(hProc);
    }
    return mods;
}

std::vector<std::string> CollectInstallDirEntriesLower(const std::wstring& installRoot) {
    std::vector<std::string> entries;
    if (installRoot.empty() || HasPathTraversal(installRoot) || IsReparsePointPath(installRoot)) {
        return entries;
    }
    std::error_code ec;
    const std::filesystem::path root(installRoot);
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
        return entries;
    }

    auto scanDir = [&](const std::filesystem::path& dir, int depth) {
        for (const auto& entry : std::filesystem::directory_iterator(
                 dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            entries.push_back(NormalizeTokenLower(WideToUtf8(entry.path().filename().wstring())));
            if (depth == 0 && entry.is_directory(ec)) {
                const std::string sub = entries.back();
                // Inspect one level inside known subdirectories such as EasyAntiCheat/ or BattlEye/
                if (sub == "easyanticheat" || sub == "easyanticheat_eos" || sub == "battleye" || sub == "binaries") {
                    for (const auto& nested : std::filesystem::directory_iterator(
                             entry.path(), std::filesystem::directory_options::skip_permission_denied, ec)) {
                        if (ec) break;
                        entries.push_back(NormalizeTokenLower(WideToUtf8(nested.path().filename().wstring())));
                    }
                }
            }
        }
    };

    scanDir(root, 0);
    return entries;
}

std::vector<std::string> CollectActiveOpenXrImplicitLayersLower() {
    std::vector<std::string> layers;
    HKEY hKey = nullptr;
    if (::RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit",
            0,
            KEY_READ,
            &hKey) != ERROR_SUCCESS) {
        return layers;
    }

    DWORD idx = 0;
    wchar_t valName[1024] = {};
    DWORD valNameLen = 0;
    DWORD type = 0;
    DWORD disabledFlag = 1;
    DWORD dataLen = 0;
    while (true) {
        valNameLen = static_cast<DWORD>(std::size(valName));
        dataLen = sizeof(disabledFlag);
        disabledFlag = 1;
        LSTATUS st = ::RegEnumValueW(
            hKey, idx++, valName, &valNameLen, nullptr, &type,
            reinterpret_cast<LPBYTE>(&disabledFlag), &dataLen);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st == ERROR_SUCCESS && type == REG_DWORD && disabledFlag == 0) {
            layers.push_back(NormalizeTokenLower(WideToUtf8(std::wstring(valName, valNameLen))));
        }
    }
    ::CloseHandle(hKey);
    return layers;
}

} // namespace injector
} // namespace stereix
