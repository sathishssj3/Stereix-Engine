#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace stereix {
namespace injector {

enum class LaunchVerdict {
    Allow = 0,
    RefusePolicyCorrupt,
    RefuseKillSwitch,
    RefuseAntiCheatTier3,
    RefuseAntiCheatTier2NoOfflineProof,
    RefuseConflictingInjector,
    SkipAlreadyNativeVR,
    RequireUserPromptLateAttachVR,
    RequireUntestedAck,
};

struct AntiCheatTierRules {
    std::vector<std::string> processes;
    std::vector<std::string> servicesAndDrivers;
    std::vector<std::string> modules;
    std::vector<std::string> installMarkers;
};

struct ConflictRules {
    std::vector<std::string> hardRefuseModules;
    std::vector<std::string> ofxrBridgeSignals;
    std::vector<std::string> openxrToolkitSignals;
    std::vector<std::string> coexistHookchainWarnings;
    std::vector<std::string> idleLoadersAllowed;
    std::vector<std::string> runtimeClientModules;
};

struct KillSwitchRules {
    std::vector<std::string> revokedBuildKeys;
    std::vector<std::string> revokedVersions;
};

struct PolicyBundle {
    bool valid = false;
    uint64_t minExpiresAt = 0;
    AntiCheatTierRules tier3;
    AntiCheatTierRules tier2;
    ConflictRules conflicts;
    KillSwitchRules killSwitch;
};

struct LaunchGateInput {
    std::string buildKey;
    std::string engineVersion;
    std::vector<std::string> runningProcesses;
    std::vector<std::string> runningServicesAndDrivers;
    std::vector<std::string> targetLoadedModules;
    std::vector<std::string> installDirEntries;
    std::vector<std::string> activeOpenXrLayers;
    uint64_t nowUnixSeconds = 0;
    bool hasVerifiedProfile = false;
    bool userAcknowledgedUntested = false;
    bool offlineLaunchProofVerified = false;
    bool gameOwnsActiveXrSession = false;
    bool isLateAttach = false;
};

struct LaunchGateDecision {
    LaunchVerdict verdict = LaunchVerdict::RefusePolicyCorrupt;
    bool suppressInternalAsw = false;
    bool suppressInternalVrs = false;
    bool policyStaleWarning = false;
    std::string matchedSignal;
    std::string reason;
    std::vector<std::string> warnings;
};

bool LoadPolicyBundleFromJsonStrings(
    const std::string& acJson,
    const std::string& conflictJson,
    const std::string& ksJson,
    PolicyBundle& out,
    std::string& errOut);

bool LoadPolicyBundleFromDirectory(
    const std::wstring& policyDir,
    const std::wstring& expectedAcSha256,
    const std::wstring& expectedConflictSha256,
    const std::wstring& expectedKsSha256,
    PolicyBundle& out,
    std::string& errOut);

LaunchGateDecision EvaluateLaunchGate(
    const PolicyBundle& policy,
    const LaunchGateInput& input);

// Live Windows system & target probes used by vr-inject-cli.exe
std::vector<std::string> CollectRunningProcessesLower();
std::vector<std::string> CollectRunningServicesAndDriversLower();
std::vector<std::string> CollectProcessModulesLower(unsigned long pid);
std::vector<std::string> CollectInstallDirEntriesLower(const std::wstring& installRoot);
std::vector<std::string> CollectActiveOpenXrImplicitLayersLower();

} // namespace injector
} // namespace stereix
