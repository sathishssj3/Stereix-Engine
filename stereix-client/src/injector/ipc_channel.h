#pragma once

#include "injector_security.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <cstdint>
#include <string>

namespace stereix {
namespace injector {

struct AuthenticodeInfo {
    bool signatureValid = false;
    std::string certThumbprintSha256;
};

struct ElevationProbeResult {
    bool canInjectWithoutElevation = false;
    bool targetProcessAccessible = false;
    DWORD currentIntegrityRid = 0;
    DWORD targetIntegrityRid = 0;
    std::string reason;
};

bool IsValidBrokerPipeName(const std::wstring& pipeName);
bool GenerateRandomHex256(std::string& outHex64);
bool ComputeSha256HexLower(const std::string& data, std::string& outHex64);
bool ComputeHmacSha256HexLower(const std::string& keyUtf8, const std::string& message, std::string& outHex64);
bool ConstantTimeEquals(const std::string& a, const std::string& b);

AuthenticodeInfo QueryAuthenticodeInfo(const std::wstring& filePath);
bool VerifyProcessMatchesCurrentUserSid(DWORD peerPid, std::string& errOut);
bool VerifyCallerProcessTrust(
    DWORD peerPid,
    const std::wstring& selfExePath,
    bool allowDevRunners,
    std::string& errOut,
    bool allowSameProcessForTest = false);

HANDLE CreateOwnerOnlyNamedPipeServer(const std::wstring& pipeName, std::string& errOut);

bool RequestJobOverNamedPipe(
    const std::wstring& pipeName,
    const std::wstring& selfExePath,
    bool allowDevRunners,
    InjectorJobConfig& outJob,
    HANDLE& outPipeHandle,
    std::string& errOut,
    bool allowSameProcessForTest = false);

bool SendResultOverNamedPipe(HANDLE hPipe, bool ok, int exitCode, DWORD resolvedPid);

// M1.7 Elevation-on-Demand Spike helper
ElevationProbeResult ProbeElevationRequirement(DWORD targetPid);

} // namespace injector
} // namespace stereix
