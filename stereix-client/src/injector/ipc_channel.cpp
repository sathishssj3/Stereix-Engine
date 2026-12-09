#include "ipc_channel.h"

#include <Softpub.h>
#include <WinTrust.h>
#include <wincrypt.h>
#include <sddl.h>
#include <bcrypt.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <vector>

namespace stereix {
namespace injector {
namespace {

std::string BytesToLowerHex(const BYTE* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

std::wstring GetParentDirLocal(const std::wstring& p) {
    const size_t pos = p.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"" : p.substr(0, pos);
}

bool ReadProcessTokenUserSid(HANDLE hProcess, std::vector<BYTE>& outSidBuf) {
    outSidBuf.clear();
    HANDLE hToken = nullptr;
    if (!::OpenProcessToken(hProcess, TOKEN_QUERY, &hToken)) {
        return false;
    }
    DWORD needed = 0;
    ::GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
    if (needed == 0 || needed > 4096) {
        ::CloseHandle(hToken);
        return false;
    }
    std::vector<BYTE> tokBuf(needed);
    bool ok = false;
    if (::GetTokenInformation(hToken, TokenUser, tokBuf.data(), needed, &needed)) {
        const auto* tu = reinterpret_cast<const TOKEN_USER*>(tokBuf.data());
        if (tu->User.Sid && ::IsValidSid(tu->User.Sid)) {
            const DWORD sidLen = ::GetLengthSid(tu->User.Sid);
            outSidBuf.resize(sidLen);
            if (::CopySid(sidLen, outSidBuf.data(), tu->User.Sid)) {
                ok = true;
            }
        }
    }
    ::CloseHandle(hToken);
    return ok;
}

bool ReadProcessIntegrityRid(HANDLE hProcess, DWORD& outRid) {
    outRid = 0;
    HANDLE hToken = nullptr;
    if (!::OpenProcessToken(hProcess, TOKEN_QUERY, &hToken)) {
        return false;
    }
    DWORD needed = 0;
    ::GetTokenInformation(hToken, TokenIntegrityLevel, nullptr, 0, &needed);
    if (needed == 0 || needed > 4096) {
        ::CloseHandle(hToken);
        return false;
    }
    std::vector<BYTE> buf(needed);
    bool ok = false;
    if (::GetTokenInformation(hToken, TokenIntegrityLevel, buf.data(), needed, &needed)) {
        const auto* til = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
        if (til->Label.Sid && ::IsValidSid(til->Label.Sid)) {
            const DWORD subAuthCount = *::GetSidSubAuthorityCount(til->Label.Sid);
            if (subAuthCount > 0) {
                outRid = *::GetSidSubAuthority(til->Label.Sid, subAuthCount - 1);
                ok = true;
            }
        }
    }
    ::CloseHandle(hToken);
    return ok;
}

bool WriteAllPipe(HANDLE hPipe, const std::string& bytes) {
    size_t offset = 0;
    while (offset < bytes.size()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>((std::min)(bytes.size() - offset, size_t{65536}));
        if (!::WriteFile(hPipe, bytes.data() + offset, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

bool ReadLineFromPipe(HANDLE hPipe, std::string& outLine, size_t maxBytes = 1024 * 1024) {
    outLine.clear();
    char ch = 0;
    DWORD readBytes = 0;
    while (outLine.size() < maxBytes) {
        if (!::ReadFile(hPipe, &ch, 1, &readBytes, nullptr) || readBytes == 0) {
            break;
        }
        if (ch == '\n') {
            return true;
        }
        if (ch != '\r') {
            outLine.push_back(ch);
        }
    }
    return !outLine.empty() && outLine.size() < maxBytes;
}

} // namespace

bool IsValidBrokerPipeName(const std::wstring& pipeName) {
    static constexpr wchar_t kPrefix[] = L"\\\\.\\pipe\\stereix_broker_";
    static constexpr size_t kPrefixLen = (sizeof(kPrefix) / sizeof(wchar_t)) - 1;
    if (pipeName.size() < kPrefixLen + 16 || pipeName.size() > kPrefixLen + 64) {
        return false;
    }
    for (size_t i = 0; i < kPrefixLen; ++i) {
        if (::towlower(pipeName[i]) != kPrefix[i]) {
            return false;
        }
    }
    for (size_t i = kPrefixLen; i < pipeName.size(); ++i) {
        const wchar_t c = pipeName[i];
        const bool isHex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
        if (!isHex) {
            return false;
        }
    }
    return true;
}

bool GenerateRandomHex256(std::string& outHex64) {
    outHex64.clear();
    BYTE raw[32] = {};
    if (BCryptGenRandom(nullptr, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return false;
    }
    outHex64 = BytesToLowerHex(raw, sizeof(raw));
    return true;
}

bool ComputeSha256HexLower(const std::string& data, std::string& outHex64) {
    outHex64.clear();
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return false;
    }
    DWORD cbData = 0, cbObj = 0, cbHash = 0;
    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PBYTE>(&cbObj), sizeof(DWORD), &cbData, 0) != 0 ||
        BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PBYTE>(&cbHash), sizeof(DWORD), &cbData, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }
    std::vector<BYTE> obj(cbObj);
    std::vector<BYTE> hash(cbHash);
    if (BCryptCreateHash(hAlg, &hHash, obj.data(), cbObj, nullptr, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }
    bool ok = (data.empty() || BCryptHashData(hHash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                              static_cast<ULONG>(data.size()), 0) == 0) &&
              BCryptFinishHash(hHash, hash.data(), cbHash, 0) == 0;
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    if (!ok) {
        return false;
    }
    outHex64 = BytesToLowerHex(hash.data(), hash.size());
    return true;
}

bool ComputeHmacSha256HexLower(const std::string& keyUtf8, const std::string& message, std::string& outHex64) {
    outHex64.clear();
    if (keyUtf8.empty()) {
        return false;
    }
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
        return false;
    }
    DWORD cbData = 0, cbObj = 0, cbHash = 0;
    if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PBYTE>(&cbObj), sizeof(DWORD), &cbData, 0) != 0 ||
        BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PBYTE>(&cbHash), sizeof(DWORD), &cbData, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }
    std::vector<BYTE> obj(cbObj);
    std::vector<BYTE> hash(cbHash);
    if (BCryptCreateHash(
            hAlg, &hHash, obj.data(), cbObj,
            reinterpret_cast<PUCHAR>(const_cast<char*>(keyUtf8.data())),
            static_cast<ULONG>(keyUtf8.size()), 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }
    bool ok = (message.empty() || BCryptHashData(hHash, reinterpret_cast<PUCHAR>(const_cast<char*>(message.data())),
                                                 static_cast<ULONG>(message.size()), 0) == 0) &&
              BCryptFinishHash(hHash, hash.data(), cbHash, 0) == 0;
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    if (!ok) {
        return false;
    }
    outHex64 = BytesToLowerHex(hash.data(), hash.size());
    return true;
}

bool ConstantTimeEquals(const std::string& a, const std::string& b) {
    if (a.empty() || a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    }
    return diff == 0;
}

AuthenticodeInfo QueryAuthenticodeInfo(const std::wstring& filePath) {
    AuthenticodeInfo info{};
    if (filePath.empty() || !IsAbsoluteDrivePath(filePath) || IsReparsePointPath(filePath)) {
        return info;
    }

    WINTRUST_FILE_INFO fileData{};
    fileData.cbStruct = sizeof(fileData);
    fileData.pcwszFilePath = filePath.c_str();

    GUID policyGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA winTrust{};
    winTrust.cbStruct = sizeof(winTrust);
    winTrust.dwUIChoice = WTD_UI_NONE;
    winTrust.fdwRevocationChecks = WTD_REVOKE_NONE;
    winTrust.dwUnionChoice = WTD_CHOICE_FILE;
    winTrust.pFile = &fileData;
    winTrust.dwStateAction = WTD_STATEACTION_VERIFY;
    winTrust.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    const LONG trustStatus = ::WinVerifyTrust(nullptr, &policyGuid, &winTrust);
    winTrust.dwStateAction = WTD_STATEACTION_CLOSE;
    ::WinVerifyTrust(nullptr, &policyGuid, &winTrust);

    if (trustStatus != ERROR_SUCCESS) {
        return info;
    }

    DWORD encoding = 0, contentType = 0, formatType = 0;
    HCERTSTORE hStore = nullptr;
    HCRYPTMSG hMsg = nullptr;
    if (!::CryptQueryObject(
            CERT_QUERY_OBJECT_FILE,
            filePath.c_str(),
            CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
            CERT_QUERY_FORMAT_FLAG_BINARY,
            0,
            &encoding,
            &contentType,
            &formatType,
            &hStore,
            &hMsg,
            nullptr)) {
        return info;
    }

    DWORD signerSize = 0;
    if (hMsg && ::CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signerSize) && signerSize > 0) {
        std::vector<BYTE> signerBuf(signerSize);
        if (::CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, signerBuf.data(), &signerSize)) {
            const auto* signer = reinterpret_cast<const CMSG_SIGNER_INFO*>(signerBuf.data());
            CERT_INFO certInfo{};
            certInfo.Issuer = signer->Issuer;
            certInfo.SerialNumber = signer->SerialNumber;
            PCCERT_CONTEXT pCert = ::CertFindCertificateInStore(
                hStore,
                X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                0,
                CERT_FIND_SUBJECT_CERT,
                &certInfo,
                nullptr);
            if (pCert) {
                BYTE hashBuf[32] = {};
                DWORD hashLen = sizeof(hashBuf);
                if (::CertGetCertificateContextProperty(pCert, CERT_SHA256_HASH_PROP_ID, hashBuf, &hashLen)) {
                    info.signatureValid = true;
                    info.certThumbprintSha256 = BytesToLowerHex(hashBuf, hashLen);
                }
                ::CertFreeCertificateContext(pCert);
            }
        }
    }

    if (hStore) ::CertCloseStore(hStore, 0);
    if (hMsg) ::CryptMsgClose(hMsg);
    return info;
}

bool VerifyProcessMatchesCurrentUserSid(DWORD peerPid, std::string& errOut) {
    if (peerPid <= 4) {
        errOut = "Invalid peer PID";
        return false;
    }
    HANDLE hSelf = ::GetCurrentProcess();
    HANDLE hPeer = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, peerPid);
    if (!hPeer) {
        errOut = "Unable to open peer process for SID verification";
        return false;
    }

    std::vector<BYTE> selfSid, peerSid;
    const bool gotSelf = ReadProcessTokenUserSid(hSelf, selfSid);
    const bool gotPeer = ReadProcessTokenUserSid(hPeer, peerSid);
    ::CloseHandle(hPeer);

    if (!gotSelf || !gotPeer) {
        errOut = "Failed querying User SID from process token";
        return false;
    }
    if (!::EqualSid(selfSid.data(), peerSid.data())) {
        errOut = "Peer process User SID does not match broker User SID";
        return false;
    }
    return true;
}

bool VerifyCallerProcessTrust(
    DWORD peerPid,
    const std::wstring& selfExePath,
    bool allowDevRunners,
    std::string& errOut,
    bool allowSameProcessForTest) {
    if (!VerifyProcessMatchesCurrentUserSid(peerPid, errOut)) {
        return false;
    }

    HANDLE hPeer = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, peerPid);
    if (!hPeer) {
        errOut = "Unable to inspect peer process image path";
        return false;
    }
    wchar_t peerBuf[1024] = {};
    DWORD peerLen = static_cast<DWORD>(std::size(peerBuf));
    const bool gotPath = ::QueryFullProcessImageNameW(hPeer, 0, peerBuf, &peerLen) != FALSE;
    ::CloseHandle(hPeer);
    if (!gotPath || peerLen == 0) {
        errOut = "Unable to resolve peer full image path";
        return false;
    }
    const std::wstring peerPath(peerBuf, peerLen);

    if (allowSameProcessForTest && peerPid == ::GetCurrentProcessId()) {
        return true;
    }

    const std::wstring selfDir = GetParentDirLocal(selfExePath);
    if (!IsAllowedCallerImagePathWithPolicy(peerPath, allowDevRunners, selfDir)) {
        errOut = "Caller process image path rejected by trust policy: " + WideToUtf8(peerPath);
        return false;
    }

    // In signed production builds, require peer caller to share the exact valid Authenticode certificate
    const AuthenticodeInfo selfAuth = QueryAuthenticodeInfo(selfExePath);
    if (selfAuth.signatureValid) {
        const AuthenticodeInfo peerAuth = QueryAuthenticodeInfo(peerPath);
        if (!peerAuth.signatureValid || peerAuth.certThumbprintSha256 != selfAuth.certThumbprintSha256) {
            errOut = "Caller Authenticode signature missing or publisher mismatch";
            return false;
        }
    }
    return true;
}

HANDLE CreateOwnerOnlyNamedPipeServer(const std::wstring& pipeName, std::string& errOut) {
    if (!IsValidBrokerPipeName(pipeName)) {
        errOut = "Invalid broker pipe name";
        return INVALID_HANDLE_VALUE;
    }

    PSECURITY_DESCRIPTOR pSd = nullptr;
    // Grant full access strictly to Owner (OW), SYSTEM (SY), and Administrators (BA)
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)",
            SDDL_REVISION_1,
            &pSd,
            nullptr)) {
        errOut = "Failed building owner-only pipe SECURITY_DESCRIPTOR";
        return INVALID_HANDLE_VALUE;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = pSd;
    sa.bInheritHandle = FALSE;

    HANDLE hPipe = ::CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1,
        65536,
        65536,
        15000,
        &sa);
    ::LocalFree(pSd);

    if (hPipe == INVALID_HANDLE_VALUE) {
        errOut = "CreateNamedPipeW failed";
    }
    return hPipe;
}

bool RequestJobOverNamedPipe(
    const std::wstring& pipeName,
    const std::wstring& selfExePath,
    bool allowDevRunners,
    InjectorJobConfig& outJob,
    HANDLE& outPipeHandle,
    std::string& errOut,
    bool allowSameProcessForTest) {
    outPipeHandle = INVALID_HANDLE_VALUE;
    if (!IsValidBrokerPipeName(pipeName)) {
        errOut = "Invalid or untrusted IPC pipe name rejected";
        return false;
    }

    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 25; ++attempt) {
        hPipe = ::CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr);
        if (hPipe != INVALID_HANDLE_VALUE) break;
        if (::GetLastError() == ERROR_PIPE_BUSY) {
            ::WaitNamedPipeW(pipeName.c_str(), 200);
        } else {
            ::Sleep(40);
        }
    }
    if (hPipe == INVALID_HANDLE_VALUE) {
        errOut = "Unable to connect to launcher IPC pipe";
        return false;
    }

    ULONG serverPid = 0;
    if (!::GetNamedPipeServerProcessId(hPipe, &serverPid) ||
        !VerifyCallerProcessTrust(serverPid, selfExePath, allowDevRunners, errOut, allowSameProcessForTest)) {
        if (errOut.empty()) errOut = "GetNamedPipeServerProcessId verification failed";
        ::CloseHandle(hPipe);
        return false;
    }

    std::string clientChallenge;
    if (!GenerateRandomHex256(clientChallenge)) {
        ::CloseHandle(hPipe);
        errOut = "CSPRNG failure generating IPC challenge";
        return false;
    }

    const std::string helloLine =
        "{\"type\":\"hello\",\"clientChallenge\":\"" + clientChallenge +
        "\",\"cliPid\":" + std::to_string(::GetCurrentProcessId()) + "}\n";
    if (!WriteAllPipe(hPipe, helloLine)) {
        ::CloseHandle(hPipe);
        errOut = "Failed writing IPC hello challenge";
        return false;
    }

    std::string respLine;
    if (!ReadLineFromPipe(hPipe, respLine)) {
        ::CloseHandle(hPipe);
        errOut = "Failed reading job payload from IPC pipe";
        return false;
    }

    try {
        auto env = nlohmann::json::parse(respLine);
        if (!env.is_object() ||
            !env.contains("nonce") || !env["nonce"].is_string() ||
            !env.contains("payload") || !env["payload"].is_string() ||
            !env.contains("payloadHash") || !env["payloadHash"].is_string() ||
            !env.contains("hmac") || !env["hmac"].is_string()) {
            ::CloseHandle(hPipe);
            errOut = "Malformed IPC job envelope";
            return false;
        }

        const std::string nonce = env["nonce"].get<std::string>();
        const std::string payloadStr = env["payload"].get<std::string>();
        const std::string expectedPayloadHash = env["payloadHash"].get<std::string>();
        const std::string receivedHmac = env["hmac"].get<std::string>();

        if (nonce.size() != 64 || expectedPayloadHash.size() != 64 || receivedHmac.size() != 64) {
            ::CloseHandle(hPipe);
            errOut = "Invalid IPC cryptographic field lengths";
            return false;
        }

        std::string computedPayloadHash;
        std::string computedHmac;
        if (!ComputeSha256HexLower(payloadStr, computedPayloadHash) ||
            !ConstantTimeEquals(computedPayloadHash, expectedPayloadHash) ||
            !ComputeHmacSha256HexLower(nonce, clientChallenge + ":" + computedPayloadHash, computedHmac) ||
            !ConstantTimeEquals(computedHmac, receivedHmac)) {
            ::CloseHandle(hPipe);
            errOut = "IPC challenge-response HMAC or payload digest verification failed";
            return false;
        }

        if (!ParseJobConfigJson(payloadStr, outJob, errOut)) {
            ::CloseHandle(hPipe);
            return false;
        }
    } catch (const std::exception& ex) {
        ::CloseHandle(hPipe);
        errOut = std::string("IPC envelope parse exception: ") + ex.what();
        return false;
    }

    outPipeHandle = hPipe;
    return true;
}

bool SendResultOverNamedPipe(HANDLE hPipe, bool ok, int exitCode, DWORD resolvedPid) {
    if (hPipe == INVALID_HANDLE_VALUE || hPipe == nullptr) {
        return false;
    }
    const std::string msg =
        "{\"type\":\"result\",\"ok\":" + std::string(ok ? "true" : "false") +
        ",\"exitCode\":" + std::to_string(exitCode) +
        ",\"resolvedPid\":" + std::to_string(resolvedPid) + "}\n";
    const bool wrote = WriteAllPipe(hPipe, msg);
    ::FlushFileBuffers(hPipe);
    return wrote;
}

ElevationProbeResult ProbeElevationRequirement(DWORD targetPid) {
    ElevationProbeResult res{};
    ReadProcessIntegrityRid(::GetCurrentProcess(), res.currentIntegrityRid);

    if (targetPid <= 4) {
        res.reason = "Target PID must be > 4";
        return res;
    }

    HANDLE hTargetInfo = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, targetPid);
    if (!hTargetInfo) {
        res.reason = "Cannot open target process for integrity query (elevation likely required)";
        return res;
    }
    ReadProcessIntegrityRid(hTargetInfo, res.targetIntegrityRid);
    ::CloseHandle(hTargetInfo);

    constexpr DWORD kInjectAccess =
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ;
    HANDLE hInject = ::OpenProcess(kInjectAccess, FALSE, targetPid);
    if (hInject) {
        res.targetProcessAccessible = true;
        res.canInjectWithoutElevation = true;
        res.reason = "Same-user process accessible without UAC elevation via AddDllDirectory / delay-load";
        ::CloseHandle(hInject);
    } else {
        res.targetProcessAccessible = false;
        res.canInjectWithoutElevation = false;
        res.reason = "Inject access denied at current integrity level; UAC elevation required";
    }
    return res;
}

} // namespace injector
} // namespace stereix
