#include <gtest/gtest.h>
#include "injector/launch_gate.h"
#include "injector/injector_security.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace stereix::injector;

namespace {

std::filesystem::path GetSelfDir() {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(std::wstring(buf, len)).parent_path();
}

std::string ReadFileAscii(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

PolicyBundle LoadBinPolicyOrFail() {
    PolicyBundle policy{};
    std::string err;
    const std::wstring policyDir = (GetSelfDir() / "policy").wstring();
    const bool ok = LoadPolicyBundleFromDirectory(policyDir, L"", L"", L"", policy, err);
    EXPECT_TRUE(ok) << err;
    return policy;
}

int RunProcessAndGetExitCode(const std::wstring& cmdLine) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmdLine;
    if (!::CreateProcessW(
            nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return -1;
    }
    ::WaitForSingleObject(pi.hProcess, 15000);
    DWORD exitCode = 999;
    ::GetExitCodeProcess(pi.hProcess, &exitCode);
    ::CloseHandle(pi.hProcess);
    ::CloseHandle(pi.hThread);
    return static_cast<int>(exitCode);
}

bool ContainsAsciiOrUtf16(const std::string& bytes, const std::string& needleAscii) {
    if (bytes.find(needleAscii) != std::string::npos) {
        return true;
    }
    std::string utf16;
    utf16.reserve(needleAscii.size() * 2);
    for (char c : needleAscii) {
        utf16.push_back(c);
        utf16.push_back('\0');
    }
    return bytes.find(utf16) != std::string::npos;
}

} // namespace

TEST(LaunchGateTest, PolicyRejectsCorruptJsonAndTamperedSha256FailClosed) {
    PolicyBundle policy{};
    std::string err;
    EXPECT_FALSE(LoadPolicyBundleFromJsonStrings("{not json", "{}", "{}", policy, err));
    EXPECT_FALSE(policy.valid);

    LaunchGateInput input{};
    input.userAcknowledgedUntested = true;
    input.hasVerifiedProfile = true;
    LaunchGateDecision d = EvaluateLaunchGate(policy, input);
    EXPECT_EQ(d.verdict, LaunchVerdict::RefusePolicyCorrupt);

    // Tamper-hash check against real policy dir fails closed on wrong expected SHA-256
    const std::wstring policyDir = (GetSelfDir() / "policy").wstring();
    EXPECT_FALSE(LoadPolicyBundleFromDirectory(
        policyDir,
        L"0000000000000000000000000000000000000000000000000000000000000000",
        L"", L"", policy, err));
    EXPECT_FALSE(policy.valid);
}

TEST(LaunchGateTest, Tier3AntiCheatBlockedEvenWithAckAndProfileAndOfflineFlag) {
    const PolicyBundle policy = LoadBinPolicyOrFail();

    LaunchGateInput input{};
    input.hasVerifiedProfile = true;
    input.userAcknowledgedUntested = true;
    input.offlineLaunchProofVerified = true;
    input.runningProcesses = {"explorer.exe", "vgc.exe"};

    LaunchGateDecision d = EvaluateLaunchGate(policy, input);
    EXPECT_EQ(d.verdict, LaunchVerdict::RefuseAntiCheatTier3);

    // Also verify service/driver and loaded module Tier 3 signals
    input.runningProcesses = {"explorer.exe"};
    input.runningServicesAndDrivers = {"vgk"};
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RefuseAntiCheatTier3);

    input.runningServicesAndDrivers.clear();
    input.targetLoadedModules = {"c:\\game\\faceit_ac.dll"};
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RefuseAntiCheatTier3);
}

TEST(LaunchGateTest, AntiCheatIsReEvaluatedEvenWhenUntestedAckWasPreviouslyGranted) {
    const PolicyBundle policy = LoadBinPolicyOrFail();

    LaunchGateInput input{};
    input.userAcknowledgedUntested = true;
    input.offlineLaunchProofVerified = false;
    input.installDirEntries = {"game.exe", "easyanticheat"};

    // Prior user acknowledgment MUST NOT bypass anti-cheat re-evaluation!
    LaunchGateDecision d = EvaluateLaunchGate(policy, input);
    EXPECT_EQ(d.verdict, LaunchVerdict::RefuseAntiCheatTier2NoOfflineProof);

    // Tier 2 allowed only when machine-verified offline proof is true
    input.offlineLaunchProofVerified = true;
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::Allow);
}

TEST(LaunchGateTest, KillSwitchBlocksRevokedBuildKey) {
    std::string err;
    PolicyBundle policy{};
    const std::wstring policyDir = (GetSelfDir() / "policy").wstring();
    const std::string ac = ReadFileAscii(std::filesystem::path(policyDir) / "anticheat_signatures.json");
    const std::string cf = ReadFileAscii(std::filesystem::path(policyDir) / "known_vr_injectors.json");
    const std::string ks = R"({"schemaVersion":1,"expiresAt":1893456000,"revokedBuildKeys":["deadbeef:12345"],"revokedVersions":["0.1.99"]})";
    ASSERT_TRUE(LoadPolicyBundleFromJsonStrings(ac, cf, ks, policy, err)) << err;

    LaunchGateInput input{};
    input.userAcknowledgedUntested = true;
    input.buildKey = "DEADBEEF:12345";
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RefuseKillSwitch);
}

TEST(LaunchGateTest, RefusesConflictingVrInjectorsAndCoexistsWithOpenXrLayers) {
    const PolicyBundle policy = LoadBinPolicyOrFail();

    for (const char* conflictingDll : {"C:\\Mods\\UEVRBackend.dll", "C:\\Game\\BepInEx\\plugins\\UUVR.dll", "C:\\Game\\PortXR.dll"}) {
        LaunchGateInput input{};
        input.userAcknowledgedUntested = true;
        input.targetLoadedModules = {conflictingDll};
        EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RefuseConflictingInjector) << conflictingDll;
    }

    // Coexistence with OFXR-Bridge + OpenXR-Toolkit + SpecialK suppresses overlapping synthesis/VRS without refusing
    LaunchGateInput coexist{};
    coexist.userAcknowledgedUntested = true;
    coexist.activeOpenXrLayers = {"XR_APILAYER_OFXR_BRIDGE", "XR_APILAYER_NOVENDOR_toolkit"};
    coexist.targetLoadedModules = {"C:\\Game\\SpecialK64.dll"};
    LaunchGateDecision d = EvaluateLaunchGate(policy, coexist);
    EXPECT_EQ(d.verdict, LaunchVerdict::Allow);
    EXPECT_TRUE(d.suppressInternalAsw);
    EXPECT_TRUE(d.suppressInternalVrs);
    EXPECT_GE(d.warnings.size(), 3u);
}

TEST(LaunchGateTest, IdleOpenXrAndOpenVrLoadersAloneDoNotTriggerRefusal) {
    const PolicyBundle policy = LoadBinPolicyOrFail();

    LaunchGateInput input{};
    input.userAcknowledgedUntested = true;
    input.targetLoadedModules = {
        "C:\\Games\\SampleGame\\openxr_loader.dll",
        "C:\\Games\\SampleGame\\openvr_api.dll"
    };
    input.gameOwnsActiveXrSession = false;
    input.isLateAttach = false;

    LaunchGateDecision d = EvaluateLaunchGate(policy, input);
    EXPECT_EQ(d.verdict, LaunchVerdict::Allow);

    // Active game-owned XR session cleanly skips without error
    input.gameOwnsActiveXrSession = true;
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::SkipAlreadyNativeVR);

    // Late attach with loader + runtime client DLL asks user to confirm rather than guessing
    input.gameOwnsActiveXrSession = false;
    input.isLateAttach = true;
    input.targetLoadedModules.push_back("C:\\Program Files\\Oculus\\Support\\oculus-runtime\\oculus_openxr_64.dll");
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RequireUserPromptLateAttachVR);
}

TEST(LaunchGateTest, UntestedGameRequiresExplicitAckBeforeAllowing) {
    const PolicyBundle policy = LoadBinPolicyOrFail();

    LaunchGateInput input{};
    input.hasVerifiedProfile = false;
    input.userAcknowledgedUntested = false;
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::RequireUntestedAck);

    input.userAcknowledgedUntested = true;
    EXPECT_EQ(EvaluateLaunchGate(policy, input).verdict, LaunchVerdict::Allow);
}

#if !defined(STEREIX_ALLOW_DEV_OVERRIDES) && defined(NDEBUG)
TEST(ReleaseCliLockdownTest, ReleaseCliRejectsLegacyOverrideFlagsAndStripsStringsFromBinary) {
    const std::filesystem::path cliPath = GetSelfDir() / "vr-inject-cli.exe";
    ASSERT_TRUE(std::filesystem::exists(cliPath)) << cliPath;

    // 1. Live execution checks: Release CLI MUST reject legacy override flags with exit code 10
    const int rcDll = RunProcessAndGetExitCode(
        L"\"" + cliPath.wstring() + L"\" --pid 9999 --dll C:\\Windows\\System32\\kernel32.dll");
    EXPECT_EQ(rcDll, 10);

    const int rcHotfix = RunProcessAndGetExitCode(
        L"\"" + cliPath.wstring() + L"\" --pid 9999 --allow-unverified-hotfix");
    EXPECT_EQ(rcHotfix, 10);

    // 2. Job-file override rejection check
    const auto tmpJob = std::filesystem::temp_directory_path() / "stereix_test_rejected_job.json";
    {
        std::ofstream ofs(tmpJob, std::ios::binary | std::ios::trunc);
        ofs << R"({"authToken":"7d9b4f1a-8c2e-4f3b-9a1d-5e6c7b8a9f0e","pid":9999,"allowUnverifiedHotfix":true})";
    }
    const int rcJob = RunProcessAndGetExitCode(
        L"\"" + cliPath.wstring() + L"\" --job-file \"" + tmpJob.wstring() + L"\"");
    std::error_code ec;
    std::filesystem::remove(tmpJob, ec);
    EXPECT_EQ(rcJob, 10);

    // 3. Binary image scan: forbidden dev flags/field names must be completely compiled out of Release binary
    const std::string binaryBytes = ReadFileAscii(cliPath);
    ASSERT_GT(binaryBytes.size(), 1024u);
    EXPECT_FALSE(ContainsAsciiOrUtf16(binaryBytes, "--dll"));
    EXPECT_FALSE(ContainsAsciiOrUtf16(binaryBytes, "--allow-unverified-hotfix"));
    EXPECT_FALSE(ContainsAsciiOrUtf16(binaryBytes, "allowUnverifiedHotfix"));
    EXPECT_FALSE(ContainsAsciiOrUtf16(binaryBytes, "dllPath"));
}
#endif
