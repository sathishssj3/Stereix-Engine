#include <gtest/gtest.h>
#include "injector/ipc_channel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <thread>
#include <vector>

using namespace stereix::injector;

namespace {

std::wstring GetSelfExePathW() {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::wstring(buf, len);
}

bool ReadLineSimple(HANDLE hPipe, std::string& outLine) {
    outLine.clear();
    char ch = 0;
    DWORD readBytes = 0;
    while (outLine.size() < 65536) {
        if (!::ReadFile(hPipe, &ch, 1, &readBytes, nullptr) || readBytes == 0) break;
        if (ch == '\n') return true;
        if (ch != '\r') outLine.push_back(ch);
    }
    return !outLine.empty();
}

} // namespace

TEST(IpcAndCallerAuthTest, RejectsSpoofedCallersAndDevRunnersInReleasePolicy) {
    const std::wstring winDir = L"C:\\Windows";
    const std::wstring selfDir = L"C:\\Apps\\Stereix\\resources\\bin";

    // Canonical launcher paths pass
    EXPECT_TRUE(IsAllowedCallerImagePathWithPolicy(
        L"C:\\Users\\player\\AppData\\Local\\Programs\\Stereix Engine\\Stereix Engine.exe", false, selfDir, winDir));
    EXPECT_TRUE(IsAllowedCallerImagePathWithPolicy(
        L"C:\\Program Files\\Stereix Engine\\Stereix Engine.exe", false, selfDir, winDir));
    EXPECT_TRUE(IsAllowedCallerImagePathWithPolicy(
        L"C:\\Apps\\Stereix\\Stereix Engine.exe", false, selfDir, winDir));

    // Spoofed launcher copies in arbitrary directories are rejected!
    EXPECT_FALSE(IsAllowedCallerImagePathWithPolicy(
        L"C:\\Temp\\Stereix Engine.exe", false, selfDir, winDir));
    EXPECT_FALSE(IsAllowedCallerImagePathWithPolicy(
        L"C:\\Users\\attacker\\Desktop\\NexVR Engine.exe", false, selfDir, winDir));

    // Arbitrary node/electron dev runners rejected in Release policy, allowed only when allowDevRunners=true
    EXPECT_FALSE(IsAllowedCallerImagePathWithPolicy(L"C:\\Tools\\node.exe", false, selfDir, winDir));
    EXPECT_FALSE(IsAllowedCallerImagePathWithPolicy(L"C:\\Tools\\electron.exe", false, selfDir, winDir));
    EXPECT_TRUE(IsAllowedCallerImagePathWithPolicy(L"C:\\Tools\\node.exe", true, selfDir, winDir));
    EXPECT_TRUE(IsAllowedCallerImagePathWithPolicy(L"C:\\Tools\\electron.exe", true, selfDir, winDir));
}

TEST(IpcAndCallerAuthTest, ValidatesPipeNameAndHmacCryptoHelpers) {
    EXPECT_TRUE(IsValidBrokerPipeName(L"\\\\.\\pipe\\stereix_broker_0123456789abcdef"));
    EXPECT_TRUE(IsValidBrokerPipeName(L"\\\\.\\pipe\\stereix_broker_0123456789abcdef0123456789abcdef"));

    EXPECT_FALSE(IsValidBrokerPipeName(L""));
    EXPECT_FALSE(IsValidBrokerPipeName(L"\\\\.\\pipe\\other_pipe_0123456789abcdef"));
    EXPECT_FALSE(IsValidBrokerPipeName(L"\\\\.\\pipe\\stereix_broker_short"));
    EXPECT_FALSE(IsValidBrokerPipeName(L"\\\\.\\pipe\\stereix_broker_0123456789abcdeg"));
    EXPECT_FALSE(IsValidBrokerPipeName(L"\\\\evil-host\\pipe\\stereix_broker_0123456789abcdef"));

    std::string r1, r2;
    ASSERT_TRUE(GenerateRandomHex256(r1));
    ASSERT_TRUE(GenerateRandomHex256(r2));
    EXPECT_EQ(r1.size(), 64u);
    EXPECT_NE(r1, r2);

    std::string digest, hmac1, hmac2;
    ASSERT_TRUE(ComputeSha256HexLower("hello-stereix", digest));
    EXPECT_EQ(digest.size(), 64u);
    ASSERT_TRUE(ComputeHmacSha256HexLower(r1, digest, hmac1));
    ASSERT_TRUE(ComputeHmacSha256HexLower(r1, digest, hmac2));
    EXPECT_TRUE(ConstantTimeEquals(hmac1, hmac2));
    EXPECT_FALSE(ConstantTimeEquals(hmac1, digest));
}

TEST(IpcAndCallerAuthTest, NamedPipeHandshakeAcceptsValidHmacAndRejectsTamperedHmacOrOverrideKeys) {
    auto runPipeRoundTrip = [](bool tamperHmac, bool injectDisallowedField, InjectorJobConfig& outJob, std::string& errOut) -> bool {
        std::string suffix;
        EXPECT_TRUE(GenerateRandomHex256(suffix));
        const std::wstring pipeName = L"\\\\.\\pipe\\stereix_broker_" + Utf8ToWide(suffix.substr(0, 32));

        std::string srvErr;
        HANDLE hServer = CreateOwnerOnlyNamedPipeServer(pipeName, srvErr);
        EXPECT_NE(hServer, INVALID_HANDLE_VALUE) << srvErr;
        if (hServer == INVALID_HANDLE_VALUE) return false;

        std::string serverSeenResult;
        std::thread serverThread([&]() {
            if (!::ConnectNamedPipe(hServer, nullptr) && ::GetLastError() != ERROR_PIPE_CONNECTED) {
                ::CloseHandle(hServer);
                return;
            }
            std::string helloLine;
            if (ReadLineSimple(hServer, helloLine)) {
                auto helloJson = nlohmann::json::parse(helloLine, nullptr, false);
                if (!helloJson.is_discarded() && helloJson.contains("clientChallenge")) {
                    const std::string challenge = helloJson["clientChallenge"].get<std::string>();
                    std::string nonce;
                    GenerateRandomHex256(nonce);
                    const std::string payload = injectDisallowedField
                        ? R"({"authToken":"7d9b4f1a-8c2e-4f3b-9a1d-5e6c7b8a9f0e","pid":4242,"allowUnverifiedHotfix":true})"
                        : R"({"authToken":"7d9b4f1a-8c2e-4f3b-9a1d-5e6c7b8a9f0e","pid":4242,"expectedExeName":"Game.exe","userAcknowledgedUntested":true})";
                    std::string pHash, hmac;
                    ComputeSha256HexLower(payload, pHash);
                    ComputeHmacSha256HexLower(nonce, challenge + ":" + pHash, hmac);
                    if (tamperHmac) {
                        hmac[0] = (hmac[0] == 'a') ? 'b' : 'a';
                    }
                    nlohmann::json env = {
                        {"nonce", nonce},
                        {"payload", payload},
                        {"payloadHash", pHash},
                        {"hmac", hmac}
                    };
                    std::string msg = env.dump() + "\n";
                    DWORD written = 0;
                    ::WriteFile(hServer, msg.data(), static_cast<DWORD>(msg.size()), &written, nullptr);
                    ::FlushFileBuffers(hServer);

                    if (!tamperHmac && !injectDisallowedField) {
                        ReadLineSimple(hServer, serverSeenResult);
                    }
                }
            }
            ::DisconnectNamedPipe(hServer);
            ::CloseHandle(hServer);
        });

        HANDLE hClient = INVALID_HANDLE_VALUE;
        const bool ok = RequestJobOverNamedPipe(
            pipeName, GetSelfExePathW(), false, outJob, hClient, errOut, /*allowSameProcessForTest=*/true);
        if (ok && hClient != INVALID_HANDLE_VALUE) {
            SendResultOverNamedPipe(hClient, true, 0, 5150);
            ::CloseHandle(hClient);
        }
        serverThread.join();
        if (ok && !tamperHmac && !injectDisallowedField) {
            EXPECT_NE(serverSeenResult.find("\"resolvedPid\":5150"), std::string::npos);
        }
        return ok;
    };

    // 1. Valid ACL Named Pipe HMAC handshake + result round-trip succeeds
    {
        InjectorJobConfig job{};
        std::string err;
        EXPECT_TRUE(runPipeRoundTrip(false, false, job, err)) << err;
        EXPECT_EQ(job.pid, 4242u);
        EXPECT_TRUE(job.userAcknowledgedUntested);
    }

    // 2. Tampered HMAC is rejected fail-closed
    {
        InjectorJobConfig job{};
        std::string err;
        EXPECT_FALSE(runPipeRoundTrip(true, false, job, err));
        EXPECT_NE(err.find("HMAC"), std::string::npos);
    }

    // 3. Disallowed Release job field over pipe is rejected by allowlist
    {
        InjectorJobConfig job{};
        std::string err;
        EXPECT_FALSE(runPipeRoundTrip(false, true, job, err));
    }
}

TEST(ElevationOnDemandSpikeTest, ProbesSameUserMediumIntegrityProcessAccessibility) {
    const ElevationProbeResult probe = ProbeElevationRequirement(::GetCurrentProcessId());
    EXPECT_TRUE(probe.targetProcessAccessible);
    EXPECT_TRUE(probe.canInjectWithoutElevation);
    EXPECT_EQ(probe.currentIntegrityRid, probe.targetIntegrityRid);
    EXPECT_GT(probe.currentIntegrityRid, 0u);
}
