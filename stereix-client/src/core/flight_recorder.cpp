#include "core/flight_recorder.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

#include <cstring>
#include <filesystem>

namespace vrinject {
namespace {

uint64_t FileTimeToUint64(const FILETIME& ft) noexcept {
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

uint64_t QueryCurrentUtcMs() noexcept {
    FILETIME ft{};
    ::GetSystemTimeAsFileTime(&ft);
    const uint64_t t100ns = FileTimeToUint64(ft);
    // Win32 epoch (1601-01-01) to Unix epoch (1970-01-01) in 100ns ticks.
    constexpr uint64_t kEpochDiff100ns = 116444736000000000ULL;
    if (t100ns <= kEpochDiff100ns) {
        return 0ULL;
    }
    return (t100ns - kEpochDiff100ns) / 10000ULL;
}

template <typename T>
void VolatileWrite(volatile T* dst, T value) noexcept {
    *dst = value;
}

} // namespace

FlightRecorder::~FlightRecorder() {
    Close();
}

uint64_t FlightRecorder::QueryCurrentProcessCreateTime100ns() {
    FILETIME createTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!::GetProcessTimes(::GetCurrentProcess(), &createTime, &exitTime, &kernelTime, &userTime)) {
        return 0ULL;
    }
    return FileTimeToUint64(createTime);
}

std::wstring FlightRecorder::BuildDefaultBreadcrumbPath(uint32_t pid) {
    wchar_t localAppData[MAX_PATH]{};
    std::wstring baseDir;
    if (SUCCEEDED(::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData))) {
        baseDir = std::wstring(localAppData) + L"\\VRInject\\flight";
    } else {
        wchar_t tempBuf[MAX_PATH]{};
        const DWORD len = ::GetTempPathW(MAX_PATH, tempBuf);
        if (len > 0 && len < MAX_PATH) {
            baseDir = std::wstring(tempBuf) + L"VRInject\\flight";
        } else {
            baseDir = L"flight";
        }
    }
    return baseDir + L"\\flight_" + std::to_wstring(pid) + L".mmf";
}

bool FlightRecorder::Open(const std::wstring& filePath, uint32_t pid, uint64_t processCreateTime100ns) {
    Close();
    if (filePath.empty()) {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path fsPath(filePath);
    if (fsPath.has_parent_path()) {
        std::filesystem::create_directories(fsPath.parent_path(), ec);
    }

    HANDLE hFile = ::CreateFileW(
        filePath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER targetSize{};
    targetSize.QuadPart = static_cast<LONGLONG>(sizeof(FlightRecorderRecord));
    if (!::SetFilePointerEx(hFile, targetSize, nullptr, FILE_BEGIN) || !::SetEndOfFile(hFile)) {
        ::CloseHandle(hFile);
        return false;
    }

    HANDLE hMap = ::CreateFileMappingW(
        hFile,
        nullptr,
        PAGE_READWRITE,
        0,
        static_cast<DWORD>(sizeof(FlightRecorderRecord)),
        nullptr);
    if (!hMap) {
        ::CloseHandle(hFile);
        return false;
    }

    void* view = ::MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(FlightRecorderRecord));
    if (!view) {
        ::CloseHandle(hMap);
        ::CloseHandle(hFile);
        return false;
    }

    std::memset(view, 0, sizeof(FlightRecorderRecord));
    auto* rec = static_cast<FlightRecorderRecord*>(view);
    rec->magic = kFlightRecorderMagic;
    rec->version = kFlightRecorderVersion;
    rec->pid = pid;
    rec->cleanDetach = 0;
    rec->processCreateTime100ns =
        (processCreateTime100ns != 0ULL) ? processCreateTime100ns : QueryCurrentProcessCreateTime100ns();
    rec->lastStage = static_cast<uint32_t>(FlightStage::DllAttach);
    rec->failureStage = static_cast<uint32_t>(FlightStage::None);
    rec->updatedAtUtcMs = QueryCurrentUtcMs();
    rec->sequence = 1u;

    m_sequence.store(1u, std::memory_order_release);
    m_fileHandle = hFile;
    m_mappingHandle = hMap;
    m_view = rec;
    m_filePath = filePath;
    ::FlushViewOfFile(m_view, sizeof(FlightRecorderRecord));
    return true;
}

void FlightRecorder::Close() {
    if (m_view) {
        ::FlushViewOfFile(m_view, sizeof(FlightRecorderRecord));
        ::UnmapViewOfFile(m_view);
        m_view = nullptr;
    }
    if (m_mappingHandle) {
        ::CloseHandle(static_cast<HANDLE>(m_mappingHandle));
        m_mappingHandle = nullptr;
    }
    if (m_fileHandle) {
        ::CloseHandle(static_cast<HANDLE>(m_fileHandle));
        m_fileHandle = nullptr;
    }
}

void FlightRecorder::TouchTimestampAndSequence() noexcept {
    if (!m_view) return;
    VolatileWrite(&m_view->updatedAtUtcMs, QueryCurrentUtcMs());
    const uint32_t seq = m_sequence.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    VolatileWrite(&m_view->sequence, seq);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

void FlightRecorder::RecordStage(FlightStage stage) {
    if (!m_view) return;
    VolatileWrite(&m_view->lastStage, static_cast<uint32_t>(stage));
    TouchTimestampAndSequence();
}

void FlightRecorder::RecordFailure(FlightStage failureStage, uint32_t hardwareExceptionCode, int32_t deviceRemovedHr) {
    if (!m_view) return;
    VolatileWrite(&m_view->failureStage, static_cast<uint32_t>(failureStage));
    if (hardwareExceptionCode != 0u) {
        VolatileWrite(&m_view->lastHardwareExceptionCode, hardwareExceptionCode);
    }
    if (deviceRemovedHr != 0) {
        VolatileWrite(&m_view->lastDeviceRemovedHr, deviceRemovedHr);
    }
    TouchTimestampAndSequence();
}

void FlightRecorder::SetActiveFeaturesMask(uint64_t mask) {
    if (!m_view) return;
    VolatileWrite(&m_view->activeFeaturesMask, mask);
    TouchTimestampAndSequence();
}

void FlightRecorder::SetStereoTier(uint32_t tier) {
    if (!m_view) return;
    VolatileWrite(&m_view->stereoTier, tier);
    TouchTimestampAndSequence();
}

void FlightRecorder::SetAdapterState(uint32_t state) {
    if (!m_view) return;
    VolatileWrite(&m_view->adapterState, state);
    TouchTimestampAndSequence();
}

void FlightRecorder::SetLastFramePoseId(uint64_t framePoseId) {
    if (!m_view) return;
    VolatileWrite(&m_view->lastFramePoseId, framePoseId);
    TouchTimestampAndSequence();
}

void FlightRecorder::MarkCleanDetach(bool flushView) {
    if (!m_view) return;
    VolatileWrite(&m_view->cleanDetach, 1u);
    VolatileWrite(&m_view->lastStage, static_cast<uint32_t>(FlightStage::TeardownComplete));
    TouchTimestampAndSequence();
    if (flushView) {
        ::FlushViewOfFile(m_view, sizeof(FlightRecorderRecord));
    }
}

bool FlightRecorder::ReadFromFile(const std::wstring& filePath, FlightRecorderRecord& outRecord) {
    std::memset(&outRecord, 0, sizeof(outRecord));
    if (filePath.empty()) {
        return false;
    }

    HANDLE hFile = ::CreateFileW(
        filePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!::GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < static_cast<LONGLONG>(sizeof(FlightRecorderRecord))) {
        ::CloseHandle(hFile);
        return false;
    }

    FlightRecorderRecord candidate{};
    DWORD bytesRead = 0;
    const BOOL ok = ::ReadFile(hFile, &candidate, static_cast<DWORD>(sizeof(candidate)), &bytesRead, nullptr);
    ::CloseHandle(hFile);
    if (!ok || bytesRead != sizeof(candidate)) {
        return false;
    }
    if (candidate.magic != kFlightRecorderMagic || candidate.version != kFlightRecorderVersion) {
        return false;
    }
    outRecord = candidate;
    return true;
}

const char* FlightRecorder::StageToString(FlightStage stage) {
    switch (stage) {
        case FlightStage::None: return "None";
        case FlightStage::DllAttach: return "DllAttach";
        case FlightStage::BackgroundInit: return "BackgroundInit";
        case FlightStage::ConfigLoaded: return "ConfigLoaded";
        case FlightStage::HooksInstalling: return "HooksInstalling";
        case FlightStage::HooksActive: return "HooksActive";
        case FlightStage::Running: return "Running";
        case FlightStage::TeardownStart: return "TeardownStart";
        case FlightStage::TeardownComplete: return "TeardownComplete";
        case FlightStage::InitError: return "InitError";
        case FlightStage::AntiCheatAbort: return "AntiCheatAbort";
        case FlightStage::VehHardwareFault: return "VehHardwareFault";
        default: return "Unknown";
    }
}

} // namespace vrinject
