#include "memory_scanner/page_scanner.h"
#include "memory_scanner/pointer_chain_resolver.h"
#include "core/logger.h"
#include "core/subsystem_context.h"
#include "core/seh_shield.h"
#include <Psapi.h>
#include <chrono>
#include <cmath>
#include <algorithm>

namespace vrinject {

bool PageScanner::Initialize() {
    auto info = GetModuleInfo("");
    if (!info.baseAddress) {
        LOG_ERROR("PageScanner failed to get main module info.");
        return false;
    }
    m_mainModuleBase = info.baseAddress;
    m_mainModuleSize = info.size;
    SubsystemContext::Get().GetPointerChainResolver()->SetModuleBounds(m_mainModuleBase, m_mainModuleSize);
    LOG_INFO("PageScanner initialized. Base: %p, Size: %zx", m_mainModuleBase, m_mainModuleSize);

    // Fast-path: check if a valid pointer chain was cached from a previous session
    char exePath[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0) {
        std::string fullPath(exePath);
        size_t lastSlash = fullPath.find_last_of("\\/");
        std::string exeName = (lastSlash != std::string::npos) ? fullPath.substr(lastSlash + 1) : fullPath;
        
        PointerChain cachedChain;
        if (SubsystemContext::Get().GetPointerChainResolver()->LoadCache(exeName, cachedChain)) {
            uint8_t* ptr = SubsystemContext::Get().GetPointerChainResolver()->DereferenceChain(cachedChain);
            if (ptr) {
                float testMat[16];
                if (seh::SafeReadMemory(ptr, testMat, sizeof(testMat))) {
                    if (IsValidViewMatrixFloat(testMat)) {
                        LOG_INFO("PageScanner: Fast-path instant camera lock using cached pointer chain at %p!", ptr);
                        MemoryMatrixCandidate cand;
                        cand.address = ptr;
                        cand.isDoublePrecision = cachedChain.isDoublePrecision;
                        cand.isViewMatrix = true;
                        cand.isProjectionMatrix = false;
                        
                        std::lock_guard<std::mutex> lock(m_candidatesMutex);
                        m_cachedCandidates.push_back(cand);
                        m_dynamicCandidates.push_back(cand);
                        m_candidatePointers.push_back(ptr);
                    }
                }
            }
        }
    }

    return true;
}

PageScanner::ModuleInfo PageScanner::GetModuleInfo(const std::string& moduleName) {
    ModuleInfo info;
    HMODULE hModule = nullptr;
    if (moduleName.empty()) {
        hModule = GetModuleHandle(nullptr);
    } else {
        hModule = GetModuleHandleA(moduleName.c_str());
    }

    if (hModule) {
        MODULEINFO moduleInfo;
        if (GetModuleInformation(GetCurrentProcess(), hModule, &moduleInfo, sizeof(moduleInfo))) {
            info.baseAddress = static_cast<uint8_t*>(moduleInfo.lpBaseOfDll);
            info.size = moduleInfo.SizeOfImage;
        }
    }
    return info;
}

void PageScanner::StartDynamicScan(float targetFov) {
    if (m_scanRunning) return;
    m_targetFov = targetFov;
    m_scanCursor = nullptr;
    m_scanRunning = true;
    m_scanThread = std::thread(&PageScanner::ScanDynamicHeaps, this);
    LOG_INFO("PageScanner: Async dynamic scan thread started (Target FOV: %.1f).", targetFov);
}

void PageScanner::StopDynamicScan() {
    {
        // Hold m_sleepMutex while clearing m_scanRunning to eliminate lost-wakeup race on 30s deep sleep (MED-02)
        std::lock_guard<std::mutex> lk(m_sleepMutex);
        if (!m_scanRunning.load(std::memory_order_acquire) && !m_scanThread.joinable()) {
            return;
        }
        m_scanRunning.store(false, std::memory_order_release);
    }
    m_wakeCv.notify_all();
    if (m_scanThread.joinable()) {
        m_scanThread.join();
        LOG_INFO("PageScanner: Async dynamic scan thread stopped.");
    }
}

std::vector<MemoryMatrixCandidate> PageScanner::GetDynamicCandidates() {
    std::vector<MemoryMatrixCandidate> result;
    if (m_candidatesMutex.try_lock()) {
        result = m_dynamicCandidates;
        m_candidatesMutex.unlock();
    }
    return result;
}

bool PageScanner::GetDynamicCandidatesWithGeneration(uint64_t& outGeneration, std::vector<MemoryMatrixCandidate>& outCandidates) {
    if (!m_candidatesMutex.try_lock()) {
        return false;
    }
    outCandidates = m_dynamicCandidates;
    outGeneration = m_sweepGeneration.load(std::memory_order_acquire);
    m_candidatesMutex.unlock();
    return true;
}

std::vector<uint8_t*> PageScanner::GetCandidateStaticPointers() {
    std::vector<uint8_t*> result;
    if (m_candidatesMutex.try_lock()) {
        result = m_candidatePointers;
        m_candidatesMutex.unlock();
    }
    return result;
}

bool PageScanner::IsEligibleScanRegion(DWORD state, DWORD protect, DWORD type, size_t regionSize) {
    if (state != MEM_COMMIT) return false;
    if (regionSize <= sizeof(double) * 16) return false;

    // Exclude guarded, no-access, write-combined, read-only, and executable code pages
    // so read-only assets and JIT/text pages cannot exhaust candidate slots before high heaps.
    if ((protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_WRITECOMBINE)) != 0u) return false;
    const DWORD baseProtect = protect & 0xFFu;
    const bool writableData = (baseProtect == PAGE_READWRITE || baseProtect == PAGE_WRITECOPY);
    if (!writableData) return false;

    // Prioritize MEM_PRIVATE C++ object heaps; accept bounded MEM_MAPPED <= 64 MB only.
    if (type == MEM_PRIVATE) return true;
    if (type == MEM_MAPPED && regionSize <= 64ULL * 1024ULL * 1024ULL) return true;
    return false;
}

bool PageScanner::IsValidProjectionMatrixFloat(const float* mat, float targetFov) {
    if (!mat) return false;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(mat[i])) return false;
    }
    const bool rowMajor = (std::abs(std::abs(mat[11]) - 1.0f) <= 0.05f && std::abs(mat[15]) <= 0.01f);
    const bool colMajor = (std::abs(std::abs(mat[14]) - 1.0f) <= 0.05f && std::abs(mat[15]) <= 0.01f);
    if (!rowMajor && !colMajor) return false;
    if (mat[0] <= 0.05f || mat[0] > 20.0f) return false;
    if (std::abs(mat[5]) <= 0.05f || std::abs(mat[5]) > 20.0f) return false;
    if (std::abs(mat[1]) > 0.05f || std::abs(mat[2]) > 0.05f ||
        std::abs(mat[4]) > 0.05f || std::abs(mat[6]) > 0.05f ||
        std::abs(mat[3]) > 0.05f || std::abs(mat[7]) > 0.05f) {
        return false;
    }
    return true;
}

bool PageScanner::IsValidProjectionMatrixDouble(const double* mat, float targetFov) {
    if (!mat) return false;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(mat[i])) return false;
    }
    const bool rowMajor = (std::abs(std::abs(mat[11]) - 1.0) <= 0.05 && std::abs(mat[15]) <= 0.01);
    const bool colMajor = (std::abs(std::abs(mat[14]) - 1.0) <= 0.05 && std::abs(mat[15]) <= 0.01);
    if (!rowMajor && !colMajor) return false;
    if (mat[0] <= 0.05 || mat[0] > 20.0) return false;
    if (std::abs(mat[5]) <= 0.05 || std::abs(mat[5]) > 20.0) return false;
    if (std::abs(mat[1]) > 0.05 || std::abs(mat[2]) > 0.05 ||
        std::abs(mat[4]) > 0.05 || std::abs(mat[6]) > 0.05 ||
        std::abs(mat[3]) > 0.05 || std::abs(mat[7]) > 0.05) {
        return false;
    }
    return true;
}

bool PageScanner::IsValidViewMatrixFloat(const float* mat) {
    if (!mat) return false;

    // Check row-major or col-major orthonormal rotation block
    float l0 = mat[0]*mat[0] + mat[1]*mat[1] + mat[2]*mat[2];
    float l1 = mat[4]*mat[4] + mat[5]*mat[5] + mat[6]*mat[6];
    float l2 = mat[8]*mat[8] + mat[9]*mat[9] + mat[10]*mat[10];
    bool rowsNormalized = (std::abs(l0 - 1.0f) < 0.12f && std::abs(l1 - 1.0f) < 0.12f && std::abs(l2 - 1.0f) < 0.12f);

    float c0 = mat[0]*mat[0] + mat[4]*mat[4] + mat[8]*mat[8];
    float c1 = mat[1]*mat[1] + mat[5]*mat[5] + mat[9]*mat[9];
    float c2 = mat[2]*mat[2] + mat[6]*mat[6] + mat[10]*mat[10];
    bool colsNormalized = (std::abs(c0 - 1.0f) < 0.12f && std::abs(c1 - 1.0f) < 0.12f && std::abs(c2 - 1.0f) < 0.12f);

    if (!rowsNormalized && !colsNormalized) return false;

    if (rowsNormalized) {
        float dot01 = mat[0]*mat[4] + mat[1]*mat[5] + mat[2]*mat[6];
        float dot12 = mat[4]*mat[8] + mat[5]*mat[9] + mat[6]*mat[10];
        float dot02 = mat[0]*mat[8] + mat[1]*mat[9] + mat[2]*mat[10];
        if (std::abs(dot01) > 0.12f || std::abs(dot12) > 0.12f || std::abs(dot02) > 0.12f) return false;
    } else {
        float dot01 = mat[0]*mat[1] + mat[4]*mat[5] + mat[8]*mat[9];
        float dot12 = mat[1]*mat[2] + mat[5]*mat[6] + mat[9]*mat[10];
        float dot02 = mat[0]*mat[2] + mat[4]*mat[6] + mat[8]*mat[10];
        if (std::abs(dot01) > 0.12f || std::abs(dot12) > 0.12f || std::abs(dot02) > 0.12f) return false;
    }

    float det = mat[0]*(mat[5]*mat[10] - mat[6]*mat[9]) -
                mat[1]*(mat[4]*mat[10] - mat[6]*mat[8]) +
                mat[2]*(mat[4]*mat[9] - mat[5]*mat[8]);
    if (std::abs(std::abs(det) - 1.0f) > 0.20f) return false;

    if (std::abs(mat[15] - 1.0f) > 0.08f) return false;

    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(mat[i])) return false;
    }
    return true;
}

bool PageScanner::IsValidCompact3x4ViewFloat(const float* mat12) {
    if (!mat12) return false;
    for (int i = 0; i < 12; ++i) {
        if (!std::isfinite(mat12[i]) || std::abs(mat12[i]) > 50000.0f) return false;
    }

    // Compact 3x4 stores translation in column 3 (m[3], m[7], m[11]); require non-trivial world offset
    const float colTrans = std::abs(mat12[3]) + std::abs(mat12[7]) + std::abs(mat12[11]);
    if (colTrans <= 1.5f) return false;

    const float l0 = mat12[0]*mat12[0] + mat12[1]*mat12[1] + mat12[2]*mat12[2];
    const float l1 = mat12[4]*mat12[4] + mat12[5]*mat12[5] + mat12[6]*mat12[6];
    const float l2 = mat12[8]*mat12[8] + mat12[9]*mat12[9] + mat12[10]*mat12[10];
    if (std::abs(l0 - 1.0f) >= 0.08f || std::abs(l1 - 1.0f) >= 0.08f || std::abs(l2 - 1.0f) >= 0.08f) {
        return false;
    }

    const float c0 = mat12[0]*mat12[0] + mat12[4]*mat12[4] + mat12[8]*mat12[8];
    const float c1 = mat12[1]*mat12[1] + mat12[5]*mat12[5] + mat12[9]*mat12[9];
    const float c2 = mat12[2]*mat12[2] + mat12[6]*mat12[6] + mat12[10]*mat12[10];
    if (std::abs(c0 - 1.0f) >= 0.08f || std::abs(c1 - 1.0f) >= 0.08f || std::abs(c2 - 1.0f) >= 0.08f) {
        return false;
    }

    const float rDot01 = mat12[0]*mat12[4] + mat12[1]*mat12[5] + mat12[2]*mat12[6];
    const float rDot12 = mat12[4]*mat12[8] + mat12[5]*mat12[9] + mat12[6]*mat12[10];
    const float rDot02 = mat12[0]*mat12[8] + mat12[1]*mat12[9] + mat12[2]*mat12[10];
    if (std::abs(rDot01) > 0.08f || std::abs(rDot12) > 0.08f || std::abs(rDot02) > 0.08f) {
        return false;
    }

    const float det = mat12[0]*(mat12[5]*mat12[10] - mat12[6]*mat12[9]) -
                      mat12[1]*(mat12[4]*mat12[10] - mat12[6]*mat12[8]) +
                      mat12[2]*(mat12[4]*mat12[9]  - mat12[5]*mat12[8]);
    return std::abs(std::abs(det) - 1.0f) <= 0.12f;
}

bool PageScanner::IsValidViewMatrixDouble(const double* mat) {
    if (!mat) return false;

    double l0 = mat[0]*mat[0] + mat[1]*mat[1] + mat[2]*mat[2];
    double l1 = mat[4]*mat[4] + mat[5]*mat[5] + mat[6]*mat[6];
    double l2 = mat[8]*mat[8] + mat[9]*mat[9] + mat[10]*mat[10];
    bool rowsNormalized = (std::abs(l0 - 1.0) < 0.12 && std::abs(l1 - 1.0) < 0.12 && std::abs(l2 - 1.0) < 0.12);

    double c0 = mat[0]*mat[0] + mat[4]*mat[4] + mat[8]*mat[8];
    double c1 = mat[1]*mat[1] + mat[5]*mat[5] + mat[9]*mat[9];
    double c2 = mat[2]*mat[2] + mat[6]*mat[6] + mat[10]*mat[10];
    bool colsNormalized = (std::abs(c0 - 1.0) < 0.12 && std::abs(c1 - 1.0) < 0.12 && std::abs(c2 - 1.0) < 0.12);

    if (!rowsNormalized && !colsNormalized) return false;

    if (rowsNormalized) {
        double dot01 = mat[0]*mat[4] + mat[1]*mat[5] + mat[2]*mat[6];
        double dot12 = mat[4]*mat[8] + mat[5]*mat[9] + mat[6]*mat[10];
        double dot02 = mat[0]*mat[8] + mat[1]*mat[9] + mat[2]*mat[10];
        if (std::abs(dot01) > 0.12 || std::abs(dot12) > 0.12 || std::abs(dot02) > 0.12) return false;
    } else {
        double dot01 = mat[0]*mat[1] + mat[4]*mat[5] + mat[8]*mat[9];
        double dot12 = mat[1]*mat[2] + mat[5]*mat[6] + mat[9]*mat[10];
        double dot02 = mat[0]*mat[2] + mat[4]*mat[6] + mat[8]*mat[10];
        if (std::abs(dot01) > 0.12 || std::abs(dot12) > 0.12 || std::abs(dot02) > 0.12) return false;
    }

    double det = mat[0]*(mat[5]*mat[10] - mat[6]*mat[9]) -
                 mat[1]*(mat[4]*mat[10] - mat[6]*mat[8]) +
                 mat[2]*(mat[4]*mat[9] - mat[5]*mat[8]);
    if (std::abs(std::abs(det) - 1.0) > 0.20) return false;

    if (std::abs(mat[15] - 1.0) > 0.08) return false;

    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(mat[i])) return false;
    }
    return true;
}

void PageScanner::NotifyCameraLocked() {
    m_cameraLocked.store(true, std::memory_order_release);
    LOG_INFO("PageScanner: Camera lock notification received. Scanner entering deep sleep.");
}

void PageScanner::NotifyCameraLost() {
    bool wasLocked = false;
    {
        std::lock_guard<std::mutex> lk(m_sleepMutex);
        wasLocked = m_cameraLocked.exchange(false, std::memory_order_acq_rel);
    }
    if (wasLocked) {
        LOG_INFO("PageScanner: Camera tracking lost. Waking scanner for revalidation.");
        m_wakeCv.notify_one();
    }
}

void PageScanner::RequestRescan() {
    {
        std::lock_guard<std::mutex> lk(m_sleepMutex);
        m_cameraLocked.store(false, std::memory_order_release);
        m_completedSweeps.store(0, std::memory_order_release);
        m_explicitRescanRequested.store(true, std::memory_order_release);
    }
    m_wakeCv.notify_one();
}

bool PageScanner::IsCameraLocked() const {
    return m_cameraLocked.load(std::memory_order_acquire);
}

void PageScanner::ScanDynamicHeaps() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);

    // Maximum number of full sweeps before the scanner retires permanently.
    // Keep startup/recovery bounded to 4 sweeps unless the user explicitly presses [F5].
    constexpr uint32_t MAX_SWEEPS_BEFORE_RETIRE = 4;
    // Maximum wall-clock time for a single sweep before aborting mid-sweep.
    constexpr int64_t MAX_SWEEP_MS = 10000;

    while (m_scanRunning) {
        // ── Adaptive Sleep Gate ─────────────────────────────────────────────
        // If camera is already locked AND at least one sweep completed in-game, enter deep sleep
        // (0 MB/s bus traffic, 0% CPU). We block on a condition variable instead of polling.
        if (IsCameraLocked() && m_completedSweeps.load(std::memory_order_acquire) >= 1) {
            LOG_INFO("PageScanner: Camera locked. Entering deep sleep (0 MB/s memory bandwidth).");
            {
                std::unique_lock<std::mutex> lk(m_sleepMutex);
                // Sleep indefinitely until camera tracking is lost or scan is stopped.
                // Re-check every 30 seconds as a safety net in case notification was missed.
                m_wakeCv.wait_for(lk, std::chrono::seconds(30), [this] {
                    return !m_scanRunning || !m_cameraLocked.load(std::memory_order_acquire);
                });
            }
            if (!m_scanRunning) break;
            // If we woke but camera is still locked (30s safety timeout), loop back to sleep.
            if (IsCameraLocked()) continue;
            LOG_INFO("PageScanner: Woke from deep sleep — camera tracking lost, starting revalidation sweep.");
        }

        // ── Retirement Check ────────────────────────────────────────────────
        // After enough sweeps, wait quietly in deep sleep rather than exiting the thread so
        // RequestRescan() (e.g. pressing [F5] in gameplay) can still trigger fresh discovery sweeps.
        uint32_t sweepCount = m_completedSweeps.load(std::memory_order_acquire);
        if (sweepCount >= MAX_SWEEPS_BEFORE_RETIRE) {
            LOG_INFO("PageScanner: %u sweeps completed. Resting in deep sleep until [F5] rescan or camera loss.", sweepCount);
            {
                std::unique_lock<std::mutex> lk(m_sleepMutex);
                m_wakeCv.wait(lk, [this, MAX_SWEEPS_BEFORE_RETIRE] {
                    return !m_scanRunning.load(std::memory_order_acquire) ||
                           m_completedSweeps.load(std::memory_order_acquire) < MAX_SWEEPS_BEFORE_RETIRE;
                });
            }
            if (!m_scanRunning) break;
            sweepCount = m_completedSweeps.load(std::memory_order_acquire);
        }
        m_explicitRescanRequested.store(false, std::memory_order_release);

        auto sweepStart = std::chrono::high_resolution_clock::now();
        size_t bytesScanned = 0;
        size_t nextPaceBytes = 32ULL * 1024ULL * 1024ULL;
        int viewCandidates = 0;
        int projCandidates = 0;
        bool abortedEarly = false;

        MEMORY_BASIC_INFORMATION mbi;
        uint8_t* currentAddress = m_scanCursor;
        uint8_t* nextResumeCursor = nullptr;

        std::vector<MemoryMatrixCandidate> newDynamicCandidates;
        std::vector<uint8_t*> newCandidatePointers;
        int movedViewCandidates = 0;
        int originViewCandidates = 0;
        int compact3x4Candidates = 0;
        uint64_t lastAllocBase = 0;
        int regionViewCount = 0;
        int regionCompact3x4Count = 0;
        constexpr int MAX_MOVED_VIEW_CANDIDATES = 512;
        constexpr int MAX_VIEW_CANDIDATES_PER_REGION = 24;
        constexpr int MAX_COMPACT_3X4_CANDIDATES = 256;
        constexpr int MAX_COMPACT_3X4_PER_PAGE = 4;
        constexpr int MAX_COMPACT_3X4_PER_REGION = 4;
        constexpr int MAX_ORIGIN_VIEW_CANDIDATES = 32;
        constexpr int MAX_PROJ_CANDIDATES_PER_SWEEP = 64;

        auto hasWorldTranslation = [](const float* m) -> bool {
            const float r3 = std::fabs(m[12]) + std::fabs(m[13]) + std::fabs(m[14]);
            const float c3 = std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]);
            return (r3 > 1.05f || c3 > 1.05f);
        };
        auto hasWorldTranslationD = [](const double* m) -> bool {
            const double r3 = std::fabs(m[12]) + std::fabs(m[13]) + std::fabs(m[14]);
            const double c3 = std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]);
            return (r3 > 1.05 || c3 > 1.05);
        };

        while (m_scanRunning && movedViewCandidates < MAX_MOVED_VIEW_CANDIDATES) {
            if (VirtualQuery(currentAddress, &mbi, sizeof(mbi)) == 0) {
                nextResumeCursor = nullptr;
                break;
            }

            // ── Mid-Sweep Abort Checks ──────────────────────────────────────
            if (sweepCount >= 1 && IsCameraLocked()) {
                LOG_INFO("PageScanner: Camera locked mid-sweep. Aborting sweep to stop memory bus contention.");
                abortedEarly = true;
                nextResumeCursor = currentAddress;
                break;
            }
            auto now = std::chrono::high_resolution_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - sweepStart).count();
            if (elapsed > MAX_SWEEP_MS) {
                LOG_INFO("PageScanner: Sweep time budget exceeded (%lld ms > %lld ms). Advancing cursor to %p for next sweep.",
                         elapsed, MAX_SWEEP_MS, currentAddress);
                abortedEarly = true;
                nextResumeCursor = currentAddress;
                break;
            }

            if (IsEligibleScanRegion(mbi.State, mbi.Protect, mbi.Type, mbi.RegionSize)) {
                const uint64_t curAllocBase = reinterpret_cast<uint64_t>(mbi.AllocationBase);
                if (curAllocBase != lastAllocBase) {
                    lastAllocBase = curAllocBase;
                    regionViewCount = 0;
                    regionCompact3x4Count = 0;
                }
                uint8_t* scanStart = static_cast<uint8_t*>(mbi.BaseAddress);
                uint8_t* scanEnd = scanStart + (mbi.RegionSize - sizeof(double) * 16);
                
                const size_t CHUNK_SIZE = 4096;
                uint8_t buffer[CHUNK_SIZE];
                
                for (uint8_t* p = scanStart; p < scanEnd && movedViewCandidates < MAX_MOVED_VIEW_CANDIDATES; p += CHUNK_SIZE) {
                    if (!m_scanRunning || (sweepCount >= 1 && IsCameraLocked())) {
                        abortedEarly = true;
                        nextResumeCursor = p;
                        break;
                    }
                    size_t readSize = (std::min)(static_cast<size_t>(CHUNK_SIZE), static_cast<size_t>(scanEnd - p + sizeof(double)*16));
                    if (seh::SafeReadMemory(p, buffer, readSize)) {
                        bytesScanned += readSize;
                        if (bytesScanned >= nextPaceBytes) {
                            nextPaceBytes = bytesScanned + (32ULL * 1024ULL * 1024ULL);
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                        int pageCompact3x4Count = 0;
                        
                        // 16-byte alignment step for matrix scans
                        for (size_t i = 0; i + sizeof(float)*12 <= readSize && movedViewCandidates < MAX_MOVED_VIEW_CANDIDATES; i += 16) {
                            float* fmat = reinterpret_cast<float*>(buffer + i);
                            uint8_t* actualAddr = p + i;

                            const bool hasFull16 = (i + sizeof(float)*16 <= readSize);
                            bool isView = hasFull16 && (regionViewCount < MAX_VIEW_CANDIDATES_PER_REGION) && IsValidViewMatrixFloat(fmat);
                            bool isCompact3x4 = false;
                            if (isView) {
                                const bool moved = hasWorldTranslation(fmat);
                                if (!moved && originViewCandidates >= MAX_ORIGIN_VIEW_CANDIDATES) {
                                    isView = false;
                                } else {
                                    ++regionViewCount;
                                    if (moved) ++movedViewCandidates; else ++originViewCandidates;
                                }
                            } else if (compact3x4Candidates < MAX_COMPACT_3X4_CANDIDATES &&
                                       pageCompact3x4Count < MAX_COMPACT_3X4_PER_PAGE &&
                                       regionCompact3x4Count < MAX_COMPACT_3X4_PER_REGION &&
                                       IsValidCompact3x4ViewFloat(fmat)) {
                                isView = true;
                                isCompact3x4 = true;
                                ++movedViewCandidates;
                                ++compact3x4Candidates;
                                ++pageCompact3x4Count;
                                ++regionCompact3x4Count;
                            }
                            bool isProj = !isView && hasFull16 && (projCandidates < MAX_PROJ_CANDIDATES_PER_SWEEP) &&
                                          IsValidProjectionMatrixFloat(fmat, m_targetFov);

                            if (isView || isProj) {
                                MemoryMatrixCandidate cand;
                                cand.address = actualAddr;
                                cand.isDoublePrecision = false;
                                cand.isViewMatrix = isView;
                                cand.isProjectionMatrix = isProj;
                                cand.isCompact3x4 = isCompact3x4;

                                newDynamicCandidates.push_back(cand);
                                newCandidatePointers.push_back(actualAddr);
                                if (isView) viewCandidates++; else projCandidates++;
                            }
                            
                            // Check Double64 on 32-byte boundaries
                            if (i % 32 == 0 && i + sizeof(double)*16 <= readSize && movedViewCandidates < MAX_MOVED_VIEW_CANDIDATES) {
                                double* dmat = reinterpret_cast<double*>(buffer + i);
                                bool isViewD = (regionViewCount < MAX_VIEW_CANDIDATES_PER_REGION) && IsValidViewMatrixDouble(dmat);
                                if (isViewD) {
                                    const bool movedD = hasWorldTranslationD(dmat);
                                    if (!movedD && originViewCandidates >= MAX_ORIGIN_VIEW_CANDIDATES) {
                                        isViewD = false;
                                    } else {
                                        ++regionViewCount;
                                        if (movedD) ++movedViewCandidates; else ++originViewCandidates;
                                    }
                                }
                                bool isProjD = !isViewD && (projCandidates < MAX_PROJ_CANDIDATES_PER_SWEEP) &&
                                               IsValidProjectionMatrixDouble(dmat, m_targetFov);

                                if (isViewD || isProjD) {
                                    MemoryMatrixCandidate cand;
                                    cand.address = actualAddr;
                                    cand.isDoublePrecision = true;
                                    cand.isViewMatrix = isViewD;
                                    cand.isProjectionMatrix = isProjD;

                                    newDynamicCandidates.push_back(cand);
                                    newCandidatePointers.push_back(actualAddr);
                                    if (isViewD) viewCandidates++; else projCandidates++;
                                }
                            }

                            // Advance past all 48 bytes of a matched 3x4 matrix so +16/+32 intra-matrix overlaps are never re-registered
                            if (isCompact3x4) {
                                i += 32;
                            }
                        }
                    }
                }
            }
            
            const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t nextAddr = baseAddr + mbi.RegionSize;
            if (nextAddr <= reinterpret_cast<uintptr_t>(currentAddress) || nextAddr < baseAddr) {
                nextResumeCursor = nullptr;
                break; // Guard against address-space wraparound (MED-02)
            }
            currentAddress = reinterpret_cast<uint8_t*>(nextAddr);
            nextResumeCursor = (movedViewCandidates >= MAX_MOVED_VIEW_CANDIDATES) ? currentAddress : nullptr;
            std::this_thread::yield();
        }
        m_scanCursor = nextResumeCursor;

        if (m_scanRunning) {
            std::sort(newDynamicCandidates.begin(), newDynamicCandidates.end(),
                      [](const MemoryMatrixCandidate& a, const MemoryMatrixCandidate& b) {
                          return a.address < b.address;
                      });
            newCandidatePointers.clear();
            newCandidatePointers.reserve(newDynamicCandidates.size());
            for (const auto& dc : newDynamicCandidates) {
                newCandidatePointers.push_back(dc.address);
            }

            std::lock_guard<std::mutex> lock(m_candidatesMutex);
            // L-5: Merge and preserve fast-path cached candidates across sweeps
            for (const auto& cached : m_cachedCandidates) {
                bool alreadyPresent = false;
                for (const auto& existing : newDynamicCandidates) {
                    if (existing.address == cached.address) {
                        alreadyPresent = true;
                        break;
                    }
                }
                if (!alreadyPresent) {
                    if (cached.isDoublePrecision) {
                        double mat[16];
                        if (seh::SafeReadMemory(cached.address, mat, sizeof(mat)) && IsValidViewMatrixDouble(mat)) {
                            newDynamicCandidates.insert(newDynamicCandidates.begin(), cached);
                            newCandidatePointers.insert(newCandidatePointers.begin(), cached.address);
                        }
                    } else {
                        float mat[16];
                        if (cached.isCompact3x4) {
                            if (seh::SafeReadMemory(cached.address, mat, sizeof(float) * 12) && IsValidCompact3x4ViewFloat(mat)) {
                                newDynamicCandidates.insert(newDynamicCandidates.begin(), cached);
                                newCandidatePointers.insert(newCandidatePointers.begin(), cached.address);
                            }
                        } else if (seh::SafeReadMemory(cached.address, mat, sizeof(mat)) && IsValidViewMatrixFloat(mat)) {
                            newDynamicCandidates.insert(newDynamicCandidates.begin(), cached);
                            newCandidatePointers.insert(newCandidatePointers.begin(), cached.address);
                        }
                    }
                }
            }
            m_dynamicCandidates = newDynamicCandidates;
            m_candidatePointers = newCandidatePointers;
            m_sweepGeneration.fetch_add(1, std::memory_order_release);
        }

        auto sweepEnd = std::chrono::high_resolution_clock::now();
        auto msTaken = std::chrono::duration_cast<std::chrono::milliseconds>(sweepEnd - sweepStart).count();
        
        LOG_INFO("PageScanner: Sweep %s (gen=%llu nextCursor=%p). Scanned %zu MB in %lld ms. Found %d View, %d Projection candidates.",
                 abortedEarly ? "aborted (camera locked or time budget exceeded)" : "complete",
                 static_cast<unsigned long long>(m_sweepGeneration.load(std::memory_order_acquire)),
                 m_scanCursor,
                 bytesScanned / (1024 * 1024), msTaken, viewCandidates, projCandidates);

        if (!abortedEarly) {
            m_completedSweeps.fetch_add(1, std::memory_order_release);
        }

        // Inter-sweep cooldown: 15 seconds between sweeps, interruptible by camera lock,
        // shutdown, or explicit [F5] RequestRescan().
        for (int i = 0; i < 150 && m_scanRunning && !IsCameraLocked(); ++i) {
            if (m_explicitRescanRequested.load(std::memory_order_acquire)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

} // namespace vrinject
