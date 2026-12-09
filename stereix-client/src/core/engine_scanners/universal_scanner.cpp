#include "core/engine_scanners/universal_scanner.h"
#include "core/logger.h"
#include "core/seh_shield.h"
#include "memory_scanner/page_scanner.h"
#include "vr/data_space_camera_adapter.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vrinject {
namespace engine_scanners {

namespace {

bool IsWritableCpuBufferRange(const void* ptr, size_t bytes) {
    if (!ptr || bytes == 0) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT || mbi.Type == MEM_IMAGE) return false;
    const DWORD prot = mbi.Protect & 0xFFu;
    const bool writable = (prot == PAGE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY);
    if (!writable || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0u) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t regEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return (start >= reinterpret_cast<uintptr_t>(mbi.BaseAddress)) && (start + bytes <= regEnd);
}

bool SafeReadCB(const void* ptr, void* dst, size_t bytes) {
    return ptr && dst && bytes > 0 && seh::SafeReadMemory(const_cast<void*>(ptr), dst, bytes);
}

bool SafeWriteCB(void* ptr, const void* src, size_t bytes) {
    if (!ptr || !src || bytes == 0) return false;
    if (!IsWritableCpuBufferRange(ptr, bytes)) return false;
    return seh::SafeWriteMemory(ptr, const_cast<void*>(src), bytes);
}

float MaxDiff16(const float* a, const float* b) {
    float md = 0.0f;
    for (int i = 0; i < 16; ++i) {
        md = (std::max)(md, std::fabs(a[i] - b[i]));
    }
    return md;
}

float RotDiff16(const float* a, const float* b) {
    float d = 0.0f;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            d += std::fabs(a[r * 4 + c] - b[r * 4 + c]);
        }
    }
    return d;
}

bool IsWidescreenProj(const float* m) {
    if (!PageScanner::IsValidProjectionMatrixFloat(m, 90.0f)) return false;
    const float m00 = std::fabs(m[0]);
    const float m11 = std::fabs(m[5]);
    if (m00 < 0.1f || m11 < 0.1f) return false;
    const float ar0 = m11 / m00;
    const float ar1 = m00 / m11;
    return (ar0 >= 1.20f && ar0 <= 2.90f) || (ar1 >= 1.20f && ar1 <= 2.90f);
}

bool ReadCanonicalCBMatrix(const uint8_t* addr, bool rowMajor, bool isCompact3x4, float outCanonical[16]) {
    if (isCompact3x4) {
        float raw12[12]{};
        if (!SafeReadCB(addr, raw12, sizeof(raw12))) return false;
        for (float v : raw12) {
            if (!std::isfinite(v) || std::fabs(v) > 50000.0f) return false;
        }
        float padded[16]{};
        for (int i = 0; i < 12; ++i) padded[i] = raw12[i];
        padded[15] = 1.0f;
        if (rowMajor) {
            std::memcpy(outCanonical, padded, sizeof(padded));
        } else {
            // Transpose 4x4 into canonical row-major translation in [12..14]
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    outCanonical[r * 4 + c] = padded[c * 4 + r];
                }
            }
        }
        return true;
    }

    float raw16[16]{};
    if (!SafeReadCB(addr, raw16, sizeof(raw16))) return false;
    for (float v : raw16) {
        if (!std::isfinite(v) || std::fabs(v) > 50000.0f) return false;
    }
    if (rowMajor) {
        std::memcpy(outCanonical, raw16, sizeof(raw16));
    } else {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                outCanonical[r * 4 + c] = raw16[c * 4 + r];
            }
        }
    }
    return true;
}

bool WriteCanonicalCBMatrix(uint8_t* addr, bool rowMajor, bool isCompact3x4, const float canonical[16]) {
    if (isCompact3x4) {
        float out12[12]{};
        if (rowMajor) {
            std::memcpy(out12, canonical, sizeof(out12));
        } else {
            // Write first 3 rows of transposed matrix (= columns 0..2 of canonical row-major)
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    out12[r * 4 + c] = canonical[c * 4 + r];
                }
            }
        }
        return SafeWriteCB(addr, out12, sizeof(out12));
    }

    float out16[16]{};
    if (rowMajor) {
        std::memcpy(out16, canonical, sizeof(out16));
    } else {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                out16[r * 4 + c] = canonical[c * 4 + r];
            }
        }
    }
    return SafeWriteCB(addr, out16, sizeof(out16));
}

bool ValidateRigidOrthonormalCanonical(const float m[16]) {
    if (std::fabs(m[3]) > 0.08f || std::fabs(m[7]) > 0.08f ||
        std::fabs(m[11]) > 0.08f || std::fabs(m[15] - 1.0f) > 0.08f) {
        return false;
    }
    const float l0 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
    const float l1 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
    const float l2 = m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
    if (std::fabs(l0 - 1.0f) > 0.12f || std::fabs(l1 - 1.0f) > 0.12f || std::fabs(l2 - 1.0f) > 0.12f) return false;
    const float d01 = m[0] * m[4] + m[1] * m[5] + m[2] * m[6];
    const float d12 = m[4] * m[8] + m[5] * m[9] + m[6] * m[10];
    const float d02 = m[0] * m[8] + m[1] * m[9] + m[2] * m[10];
    if (std::fabs(d01) > 0.12f || std::fabs(d12) > 0.12f || std::fabs(d02) > 0.12f) return false;
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) -
                      m[1] * (m[4] * m[10] - m[6] * m[8]) +
                      m[2] * (m[4] * m[9] - m[5] * m[8]);
    return std::fabs(std::fabs(det) - 1.0f) <= 0.20f;
}

} // namespace

bool UniversalScanner::Initialize() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initialized) return true;
    LOG_INFO("UniversalScanner: Initializing DX12 constant-buffer camera scanner [FPV].");
    m_hasLock = false;
    m_lockedLayout = {};
    m_fastLockedBaseVA.store(0, std::memory_order_release);
    m_fastLockedEndVA.store(0, std::memory_order_release);
    m_pendingSlices.clear();
    m_candidateStats.clear();
    m_negativeCooldownUntilFrame.clear();
    m_rejectedKeys.clear();
    m_totalSlicesObserved = 0;
    m_slicesAnalyzed = 0;
    m_projSlicesDetected = 0;
    m_bonePaletteRejections = 0;
    m_negativeCooldownHits = 0;
    m_lockedHasCrossSliceProj = false;
    m_lockedScore = 0.0f;
    m_lockedMotionMatches = 0;
    m_lockedHasInversePair = false;
    m_hasObservedProj = false;
    m_initialized = true;
    return true;
}

void UniversalScanner::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initialized = false;
    m_hasLock = false;
    m_writeAuthorized = false;
    m_overrideAttemptFailed = false;
    m_fastLockedBaseVA.store(0, std::memory_order_release);
    m_fastLockedEndVA.store(0, std::memory_order_release);
    m_pendingSlices.clear();
    m_candidateStats.clear();
    m_negativeCooldownUntilFrame.clear();
    m_rejectedKeys.clear();
    m_hasBaseline = false;
    m_hasObservedProj = false;
}

void UniversalScanner::Reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_hasLock = false;
    m_lockedLayout = {};
    m_fastLockedBaseVA.store(0, std::memory_order_release);
    m_fastLockedEndVA.store(0, std::memory_order_release);
    m_lockedInvalidStreak = 0;
    m_lastWriteApplied = false;
    m_overrideAttemptFailed = false;
    m_loggedOverrideEnabled = false;
    m_hasBaseline = false;
    m_hasObservedProj = false;
    m_bonePaletteRejections = 0;
    m_lockedHasCrossSliceProj = false;
    m_lockedScore = 0.0f;
    m_lockedMotionMatches = 0;
    m_lockedHasInversePair = false;
    m_pendingSlices.clear();
    m_candidateStats.clear();
    m_negativeCooldownUntilFrame.clear();
    m_rejectedKeys.clear();
}

void UniversalScanner::SetFppOverride(
    bool enableFpp,
    float forwardMeters,
    float upMeters,
    float rightMeters,
    bool isLeftHanded,
    bool rowMajorHint,
    bool writeAuthorized)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const bool wasActiveIntent = m_fppEnabled && m_writeAuthorized;
    const bool newActiveIntent = enableFpp && writeAuthorized;
    if (wasActiveIntent && !newActiveIntent) {
        LOG_INFO("[FPV] First-person mode disabled (UniversalScanner CBV override inactive; fpp=%d auth=%d).",
                 enableFpp ? 1 : 0, writeAuthorized ? 1 : 0);
        m_loggedOverrideEnabled = false;
    }
    if (!enableFpp) {
        m_overrideAttemptFailed = false;
    }
    m_fppEnabled = enableFpp;
    m_writeAuthorized = writeAuthorized;
    m_fppForward = forwardMeters;
    m_fppUp = upMeters;
    m_fppRight = rightMeters;
    m_isLeftHandedHint = isLeftHanded;
    m_rowMajorHint = rowMajorHint;
}

void UniversalScanner::SetWriteAuthorized(bool authorized) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_writeAuthorized && !authorized) {
        m_loggedOverrideEnabled = false;
    }
    m_writeAuthorized = authorized;
}

void UniversalScanner::BeginFrame() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_unknownScansThisFrame = 0;
    ++m_frameCounter;
    if (m_initialized && (m_frameCounter == 60ULL || (m_frameCounter % 180ULL) == 0ULL)) {
        LOG_INFO("[CBV-DIAG] frame=%llu slicesObs=%llu analyzed=%llu projDetected=%llu boneRej=%llu negCooldown=%llu cands=%zu hasLock=%d lockKey=0x%llX descTbl=%d copyBuf=%d",
                 static_cast<unsigned long long>(m_frameCounter),
                 static_cast<unsigned long long>(m_totalSlicesObserved),
                 static_cast<unsigned long long>(m_slicesAnalyzed),
                 static_cast<unsigned long long>(m_projSlicesDetected),
                 static_cast<unsigned long long>(m_bonePaletteRejections),
                 static_cast<unsigned long long>(m_negativeCooldownHits),
                 m_candidateStats.size(),
                 m_hasLock ? 1 : 0,
                 static_cast<unsigned long long>(m_hasLock ? m_lockedLayout.bufferKey : 0ULL),
                 0, 0);

        if (!m_candidateStats.empty()) {
            std::vector<const CandidateMotion*> ranked;
            ranked.reserve(m_candidateStats.size());
            for (const auto& kv : m_candidateStats) {
                ranked.push_back(&kv.second);
            }
            std::sort(ranked.begin(), ranked.end(), [](const CandidateMotion* a, const CandidateMotion* b) {
                return a->score > b->score;
            });
            const size_t limit = (std::min)(ranked.size(), static_cast<size_t>(3));
            for (size_t r = 0; r < limit; ++r) {
                const CandidateMotion* c = ranked[r];
                const float aspect = (c->projM00 > 0.05f && std::fabs(c->projM11) > 0.05f)
                    ? (std::fabs(c->projM11) / c->projM00)
                    : 0.0f;
                LOG_INFO("[CBV-CAND-DIAG] rank=%zu key=0x%llX off=+%u sz=%zu rm=%d c34=%d world=%d proj=%d cross=%d vp=%d m00=%.3f m11=%.3f asp=%.3f seen=%u chg=%u match=%u rotD=%.4f posD=%.4f t=(%.2f,%.2f,%.2f) score=%.2f",
                         r + 1,
                         static_cast<unsigned long long>(c->bufferKey),
                         c->viewOffset,
                         c->bufferSize,
                         c->rowMajor ? 1 : 0,
                         c->compact3x4 ? 1 : 0,
                         c->isWorld ? 1 : 0,
                         c->hasProj ? 1 : 0,
                         c->hasCrossProj ? 1 : 0,
                         c->hasViewProj ? 1 : 0,
                         c->projM00,
                         c->projM11,
                         aspect,
                         c->seenCount,
                         c->changedCount,
                         c->motionMatches,
                         c->lastRotDelta,
                         c->lastTransDelta,
                         c->prevView[12], c->prevView[13], c->prevView[14],
                         c->score);
            }
        }
    }
}

void UniversalScanner::RecordBoundConstantBuffer(void* cpuData, size_t size, uint64_t gpuVA) {
    if (!cpuData || size < 48 || !m_initialized) return;
    const size_t windowSize = (std::min)(size, static_cast<size_t>(16384));
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_totalSlicesObserved;
    for (const auto& s : m_pendingSlices) {
        if (s.gpuVA == gpuVA || s.data == cpuData) return;
    }
    if (m_pendingSlices.size() < 48) {
        m_pendingSlices.push_back({ cpuData, windowSize, gpuVA });
    }
}

void UniversalScanner::ProcessPendingBoundConstantBuffers() {
    std::vector<PendingBoundSlice> localSlices;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized || m_pendingSlices.empty()) return;
        localSlices.swap(m_pendingSlices);
    }
    std::sort(localSlices.begin(), localSlices.end(),
              [](const PendingBoundSlice& a, const PendingBoundSlice& b) {
                  return a.gpuVA < b.gpuVA;
              });
    for (const auto& s : localSlices) {
        ProcessConstantBufferInternal(s.data, s.size, s.gpuVA, false);
    }
}

bool UniversalScanner::AnalyzeBufferForCamera(
    const void* data,
    size_t size,
    uint64_t bufferKey,
    CbvCameraLayout& outLayout,
    float& outScore)
{
    if (!data || size < 48) return false;
    uint8_t localBuf[16384]{};
    const size_t copySize = (std::min)(size, sizeof(localBuf));
    if (!SafeReadCB(data, localBuf, copySize)) return false;
    ++m_slicesAnalyzed;

    // 1. Scan for widescreen projection matrices (strongest anchor for a true camera/view CBV vs bone/model CBVs)
    int bestProjOff = -1;
    bool bestProjRowMajor = m_rowMajorHint;
    float bestProjCanonical[16]{};

    int rigidCount = 0;
    struct RigidCand {
        uint32_t offset = 0;
        bool compact3x4 = false;
        bool rowMajor = false;
        float canonical[16] = {};
    };
    std::vector<RigidCand> rigids;
    rigids.reserve(12);

    for (size_t off = 0; off + 48 <= copySize; off += 16) {
        const float* fp = reinterpret_cast<const float*>(localBuf + off);
        bool validFloats = true;
        for (size_t k = 0; k < 12; ++k) {
            if (!std::isfinite(fp[k]) || std::fabs(fp[k]) > 50000.0f) {
                validFloats = false;
                break;
            }
        }
        if (!validFloats) continue;

        const bool has64 = (off + 64 <= copySize);
        if (has64 && bestProjOff < 0 && PageScanner::IsValidProjectionMatrixFloat(fp, 90.0f)) {
            bool isCol = (std::fabs(std::fabs(fp[14]) - 1.0f) <= 0.05f && std::fabs(fp[15]) <= 0.01f && std::fabs(fp[11]) < 0.8f);
            float candProj[16]{};
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    candProj[r * 4 + c] = isCol ? fp[c * 4 + r] : fp[r * 4 + c];
                }
            }
            if (IsWidescreenProj(candProj)) {
                bestProjOff = static_cast<int>(off);
                bestProjRowMajor = !isCol;
                std::memcpy(bestProjCanonical, candProj, sizeof(candProj));
                std::memcpy(m_lastObservedProj, candProj, sizeof(candProj));
                m_hasObservedProj = true;
                ++m_projSlicesDetected;
                off += 48; // loop adds 16 -> advances 64 bytes past proj matrix
                continue;
            }
        }

        bool matchedFull4x4 = false;
        if (has64 && PageScanner::IsValidViewMatrixFloat(fp)) {
            const bool isCol = (std::fabs(fp[3]) + std::fabs(fp[7]) + std::fabs(fp[11]) > 0.25f) &&
                               (std::fabs(fp[12]) + std::fabs(fp[13]) + std::fabs(fp[14]) < 0.05f);
            RigidCand rc{};
            rc.offset = static_cast<uint32_t>(off);
            rc.compact3x4 = false;
            rc.rowMajor = !isCol;
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    rc.canonical[r * 4 + c] = rc.rowMajor ? fp[r * 4 + c] : fp[c * 4 + r];
                }
            }
            if (ValidateRigidOrthonormalCanonical(rc.canonical)) {
                rigids.push_back(rc);
                ++rigidCount;
                matchedFull4x4 = true;
            }
        }
        if (!matchedFull4x4 && PageScanner::IsValidCompact3x4ViewFloat(fp)) {
            const bool isCol = (std::fabs(fp[3]) + std::fabs(fp[7]) + std::fabs(fp[11]) > 0.5f) &&
                               (std::fabs(fp[8]) <= 1.1f);
            RigidCand rc{};
            rc.offset = static_cast<uint32_t>(off);
            rc.compact3x4 = true;
            rc.rowMajor = !isCol;
            float padded[16]{};
            for (int i = 0; i < 12; ++i) padded[i] = fp[i];
            padded[15] = 1.0f;
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    rc.canonical[r * 4 + c] = rc.rowMajor ? padded[r * 4 + c] : padded[c * 4 + r];
                }
            }
            if (ValidateRigidOrthonormalCanonical(rc.canonical)) {
                rigids.push_back(rc);
                ++rigidCount;
                off += 32; // loop adds 16 -> advance 48 past compact 3x4
            }
        }
    }

    // Reject bone skinning palettes / instance arrays (>= 6 rigid transforms without widescreen camera proj)
    if (rigidCount >= 6 && bestProjOff < 0) {
        ++m_bonePaletteRejections;
        return false;
    }
    if (rigids.empty()) return false;

    // Pick best view/world transform (preferring non-identity world position + View/InvView pair + Proj pair)
    float bestCandidateScore = -1.0f;
    for (size_t i = 0; i < rigids.size(); ++i) {
        const auto& rc = rigids[i];
        float s = 0.35f;
        const float tMag = std::fabs(rc.canonical[12]) + std::fabs(rc.canonical[13]) + std::fabs(rc.canonical[14]);
        if (tMag > 0.5f) s += 0.25f;
        if (bestProjOff >= 0) s += 0.45f;

        bool hasInversePair = false;
        int32_t pairOffset = 0;
        float invMat[16]{};
        DataSpaceCameraAdapter::InvertRigid4x4(rc.canonical, invMat);
        for (size_t j = 0; j < rigids.size(); ++j) {
            if (i == j) continue;
            if (MaxDiff16(rigids[j].canonical, invMat) < 0.08f) {
                hasInversePair = true;
                pairOffset = static_cast<int32_t>(rigids[j].offset) - static_cast<int32_t>(rc.offset);
                s += 0.40f;
                break;
            }
        }

        const bool isWorld = DataSpaceCameraAdapter::LooksLikeWorldTransform(rc.canonical);
        float viewCanon[16]{};
        if (isWorld) {
            DataSpaceCameraAdapter::InvertRigid4x4(rc.canonical, viewCanon);
        } else {
            std::memcpy(viewCanon, rc.canonical, sizeof(viewCanon));
        }

        int32_t vpOff = 0;
        bool hasVp = false;
        const float* activeProjForVp = (bestProjOff >= 0) ? bestProjCanonical : (m_hasObservedProj ? m_lastObservedProj : nullptr);
        if (activeProjForVp && !rc.compact3x4) {
            float expectedVp[16]{};
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 4; ++c) {
                    expectedVp[r * 4 + c] =
                        viewCanon[r * 4 + 0] * activeProjForVp[0 * 4 + c] +
                        viewCanon[r * 4 + 1] * activeProjForVp[1 * 4 + c] +
                        viewCanon[r * 4 + 2] * activeProjForVp[2 * 4 + c] +
                        viewCanon[r * 4 + 3] * activeProjForVp[3 * 4 + c];
                }
            }
            for (size_t off = 0; off + 64 <= copySize; off += 16) {
                if (off == rc.offset || static_cast<int>(off) == bestProjOff) continue;
                float cand[16]{};
                if (ReadCanonicalCBMatrix(localBuf + off, rc.rowMajor, false, cand) &&
                    MaxDiff16(cand, expectedVp) < 0.12f) {
                    hasVp = true;
                    vpOff = static_cast<int32_t>(off) - static_cast<int32_t>(rc.offset);
                    s += 0.50f;
                    break;
                }
            }
        }

        if (s > bestCandidateScore) {
            bestCandidateScore = s;
            outLayout = {};
            outLayout.bufferKey = bufferKey;
            outLayout.bufferSize = copySize;
            outLayout.viewOffset = rc.offset;
            outLayout.isCompact3x4 = rc.compact3x4;
            outLayout.rowMajorInMemory = rc.rowMajor;
            outLayout.viewSlotIsWorld = isWorld;
            outLayout.isLeftHanded = (bestProjOff >= 0) ? (bestProjCanonical[11] > 0.0f) : m_isLeftHandedHint;
            outLayout.hasWorld = hasInversePair;
            outLayout.worldOffset = pairOffset;
            outLayout.hasProj = (bestProjOff >= 0);
            outLayout.projOffset = (bestProjOff >= 0) ? (bestProjOff - static_cast<int32_t>(rc.offset)) : 0;
            outLayout.hasViewProj = hasVp;
            outLayout.viewProjOffset = vpOff;
        }
    }

    outScore = bestCandidateScore;
    return bestCandidateScore >= 0.60f;
}

bool UniversalScanner::ApplyOrRestoreOnLayout(void* data, size_t size, const CbvCameraLayout& layout) {
    const size_t viewBytes = layout.isCompact3x4 ? (12 * sizeof(float)) : (16 * sizeof(float));
    if (!data || size < layout.viewOffset + viewBytes) return false;
    uint8_t* viewPtr = static_cast<uint8_t*>(data) + layout.viewOffset;

    float curPrimary[16]{};
    if (!ReadCanonicalCBMatrix(viewPtr, layout.rowMajorInMemory, layout.isCompact3x4, curPrimary) ||
        !ValidateRigidOrthonormalCanonical(curPrimary)) {
        ++m_lockedInvalidStreak;
        if (m_lockedInvalidStreak >= 4) {
            LOG_WARN("[FPV] Camera override rejected (locked CBV key=0x%llX became non-orthonormal); resetting.",
                     static_cast<unsigned long long>(layout.bufferKey));
            m_rejectedKeys.insert(layout.bufferKey);
            m_hasLock = false;
            m_fastLockedBaseVA.store(0, std::memory_order_release);
            m_fastLockedEndVA.store(0, std::memory_order_release);
            m_hasBaseline = false;
            if (m_fppEnabled && m_writeAuthorized) {
                m_overrideAttemptFailed = true;
            }
        }
        m_lastWriteApplied = false;
        return false;
    }
    m_lockedInvalidStreak = 0;

    // Anti-drift baseline guard: never add offset on top of a previously written CBV matrix
    float basePrimary[16]{};
    if (m_hasBaseline && MaxDiff16(curPrimary, m_lastWrittenView) <= 0.015f) {
        std::memcpy(basePrimary, m_lastOriginalView, sizeof(basePrimary));
    } else {
        std::memcpy(basePrimary, curPrimary, sizeof(basePrimary));
        std::memcpy(m_lastOriginalView, curPrimary, sizeof(m_lastOriginalView));
        if (layout.hasWorld) {
            const int64_t worldAbs = static_cast<int64_t>(layout.viewOffset) + layout.worldOffset;
            if (worldAbs >= 0 && static_cast<size_t>(worldAbs) + viewBytes <= size) {
                ReadCanonicalCBMatrix(static_cast<uint8_t*>(data) + worldAbs, layout.rowMajorInMemory, layout.isCompact3x4, m_lastOriginalWorld);
            }
        }
        if (layout.hasViewProj) {
            const int64_t vpAbs = static_cast<int64_t>(layout.viewOffset) + layout.viewProjOffset;
            if (vpAbs >= 0 && static_cast<size_t>(vpAbs) + 64 <= size) {
                ReadCanonicalCBMatrix(static_cast<uint8_t*>(data) + vpAbs, layout.rowMajorInMemory, false, m_lastOriginalViewProj);
            }
        }
        m_hasBaseline = true;
    }

    if (!m_fppEnabled || !m_writeAuthorized) {
        // Restore cleanly if buffer still holds our modified matrix
        if (m_hasBaseline && MaxDiff16(curPrimary, m_lastWrittenView) <= 0.02f) {
            WriteCanonicalCBMatrix(viewPtr, layout.rowMajorInMemory, layout.isCompact3x4, m_lastOriginalView);
            if (layout.hasWorld) {
                const int64_t worldAbs = static_cast<int64_t>(layout.viewOffset) + layout.worldOffset;
                if (worldAbs >= 0 && static_cast<size_t>(worldAbs) + viewBytes <= size) {
                    WriteCanonicalCBMatrix(static_cast<uint8_t*>(data) + worldAbs, layout.rowMajorInMemory, layout.isCompact3x4, m_lastOriginalWorld);
                }
            }
            if (layout.hasViewProj) {
                const int64_t vpAbs = static_cast<int64_t>(layout.viewOffset) + layout.viewProjOffset;
                if (vpAbs >= 0 && static_cast<size_t>(vpAbs) + 64 <= size) {
                    WriteCanonicalCBMatrix(static_cast<uint8_t*>(data) + vpAbs, layout.rowMajorInMemory, false, m_lastOriginalViewProj);
                }
            }
        }
        m_lastWriteApplied = false;
        return false;
    }

    float baseView[16]{};
    float baseWorld[16]{};
    if (layout.viewSlotIsWorld) {
        std::memcpy(baseWorld, basePrimary, sizeof(baseWorld));
        DataSpaceCameraAdapter::InvertRigid4x4(baseWorld, baseView);
    } else {
        std::memcpy(baseView, basePrimary, sizeof(baseView));
        DataSpaceCameraAdapter::InvertRigid4x4(baseView, baseWorld);
    }

    float newView[16]{};
    float newWorld[16]{};
    float newCamPos[3]{};
    DataSpaceCameraAdapter::ComputeShiftedCameraMatrices(
        baseView, m_fppRight, m_fppUp, m_fppForward, layout.isLeftHanded, newView, newWorld, newCamPos);

    const float* primaryWrite = layout.viewSlotIsWorld ? newWorld : newView;
    const float* partnerWrite = layout.viewSlotIsWorld ? newView : newWorld;
    if (!WriteCanonicalCBMatrix(viewPtr, layout.rowMajorInMemory, layout.isCompact3x4, primaryWrite)) {
        m_lastWriteApplied = false;
        m_overrideAttemptFailed = true;
        return false;
    }

    if (layout.hasWorld) {
        const int64_t worldAbs = static_cast<int64_t>(layout.viewOffset) + layout.worldOffset;
        if (worldAbs >= 0 && static_cast<size_t>(worldAbs) + viewBytes <= size) {
            WriteCanonicalCBMatrix(static_cast<uint8_t*>(data) + worldAbs, layout.rowMajorInMemory, layout.isCompact3x4, partnerWrite);
        }
    }

    if (layout.hasProj && layout.hasViewProj) {
        const int64_t pAbs = static_cast<int64_t>(layout.viewOffset) + layout.projOffset;
        const int64_t vpAbs = static_cast<int64_t>(layout.viewOffset) + layout.viewProjOffset;
        if (pAbs >= 0 && static_cast<size_t>(pAbs) + 64 <= size &&
            vpAbs >= 0 && static_cast<size_t>(vpAbs) + 64 <= size) {
            float projMat[16]{};
            if (ReadCanonicalCBMatrix(static_cast<uint8_t*>(data) + pAbs, layout.rowMajorInMemory, false, projMat) &&
                IsWidescreenProj(projMat)) {
                float newVp[16]{};
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        newVp[r * 4 + c] =
                            newView[r * 4 + 0] * projMat[0 * 4 + c] +
                            newView[r * 4 + 1] * projMat[1 * 4 + c] +
                            newView[r * 4 + 2] * projMat[2 * 4 + c] +
                            newView[r * 4 + 3] * projMat[3 * 4 + c];
                    }
                }
                WriteCanonicalCBMatrix(static_cast<uint8_t*>(data) + vpAbs, layout.rowMajorInMemory, false, newVp);
            }
        }
    }

    std::memcpy(m_lastWrittenView, primaryWrite, sizeof(m_lastWrittenView));
    m_lastWriteApplied = true;
    m_overrideAttemptFailed = false;
    if (!m_loggedOverrideEnabled) {
        m_loggedOverrideEnabled = true;
        LOG_INFO("[FPV] Camera transform override enabled (CBV key=0x%llX off=+%u compact=%d newPos=(%.2f,%.2f,%.2f))",
                 static_cast<unsigned long long>(layout.bufferKey),
                 layout.viewOffset,
                 layout.isCompact3x4 ? 1 : 0,
                 newCamPos[0], newCamPos[1], newCamPos[2]);
    }
    return true;
}

bool UniversalScanner::ProcessConstantBuffer(void* data, size_t size, uint64_t bufferKey) {
    return ProcessConstantBufferInternal(data, size, bufferKey, true);
}

bool UniversalScanner::ProcessConstantBufferInternal(void* data, size_t size, uint64_t bufferKey, bool countObserved) {
    if (!data || size < 48) return false;
    const size_t windowSize = (std::min)(size, static_cast<size_t>(16384));

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized) return false;
    if (countObserved) {
        ++m_totalSlicesObserved;
    }

    if (m_hasLock) {
        const bool keyMatches = (bufferKey != 0 && bufferKey == m_lockedLayout.bufferKey) ||
                                (bufferKey == 0 && windowSize == m_lockedLayout.bufferSize);
        if (keyMatches) {
            return ApplyOrRestoreOnLayout(data, windowSize, m_lockedLayout);
        }
        return false;
    }

    const uint64_t effectiveKey = (bufferKey != 0) ? bufferKey : (reinterpret_cast<uint64_t>(data) ^ (static_cast<uint64_t>(windowSize) << 48));
    if (m_rejectedKeys.find(effectiveKey) != m_rejectedKeys.end()) return false;
    if (auto negIt = m_negativeCooldownUntilFrame.find(effectiveKey); negIt != m_negativeCooldownUntilFrame.end()) {
        if (m_frameCounter < negIt->second) {
            ++m_negativeCooldownHits;
            return false;
        }
        m_negativeCooldownUntilFrame.erase(negIt);
    }
    if (m_unknownScansThisFrame >= 24u) return false;
    ++m_unknownScansThisFrame;

    CbvCameraLayout layout{};
    float layoutScore = 0.0f;
    if (!AnalyzeBufferForCamera(data, windowSize, effectiveKey, layout, layoutScore)) {
        // Put non-camera CBVs on bounded cooldown so unique CBVs further down the frame get inspected
        if (m_negativeCooldownUntilFrame.size() > 512) {
            m_negativeCooldownUntilFrame.clear();
        }
        m_negativeCooldownUntilFrame[effectiveKey] = m_frameCounter + 60ULL;
        if (m_rejectedKeys.size() > 512) m_rejectedKeys.clear();
        return false;
    }

    float curMat[16]{};
    if (!ReadCanonicalCBMatrix(static_cast<uint8_t*>(data) + layout.viewOffset, layout.rowMajorInMemory, layout.isCompact3x4, curMat)) {
        return false;
    }

    const uint64_t candKey = effectiveKey ^ (static_cast<uint64_t>(layout.viewOffset) << 40);
    // Preserve correlating candidates instead of wiping the whole table at capacity
    if (m_candidateStats.size() >= 256 && m_candidateStats.find(candKey) == m_candidateStats.end()) {
        for (auto it = m_candidateStats.begin(); it != m_candidateStats.end();) {
            if (it->second.motionMatches == 0 && it->second.score < 0.80f) {
                it = m_candidateStats.erase(it);
            } else {
                ++it;
            }
        }
        if (m_candidateStats.size() >= 256) {
            auto lowestIt = m_candidateStats.begin();
            for (auto it = m_candidateStats.begin(); it != m_candidateStats.end(); ++it) {
                if (it->second.score < lowestIt->second.score) lowestIt = it;
            }
            m_candidateStats.erase(lowestIt);
        }
    }
    auto& st = m_candidateStats[candKey];
    ++st.seenCount;
    st.bufferKey = effectiveKey;
    st.bufferSize = windowSize;
    st.viewOffset = layout.viewOffset;
    st.rowMajor = layout.rowMajorInMemory;
    st.compact3x4 = layout.isCompact3x4;
    st.isWorld = layout.viewSlotIsWorld;
    st.hasProj = layout.hasProj;
    st.hasCrossProj = (!layout.hasProj && layout.hasViewProj && m_hasObservedProj);
    st.hasViewProj = layout.hasViewProj;
    st.hasPair = layout.hasWorld || layout.hasViewProj;
    if (layout.hasProj) {
        const int64_t pAbs = static_cast<int64_t>(layout.viewOffset) + layout.projOffset;
        float pMat[16]{};
        if (pAbs >= 0 && static_cast<size_t>(pAbs) + 64 <= windowSize &&
            ReadCanonicalCBMatrix(static_cast<uint8_t*>(data) + pAbs, layout.rowMajorInMemory, false, pMat)) {
            st.projM00 = pMat[0];
            st.projM11 = pMat[5];
        }
    } else if (m_hasObservedProj) {
        st.projM00 = m_lastObservedProj[0];
        st.projM11 = m_lastObservedProj[5];
    }

    if (!st.hasPrev) {
        std::memcpy(st.prevView, curMat, sizeof(curMat));
        st.hasPrev = true;
        st.score = layoutScore;
        return false;
    }

    const float rDelta = RotDiff16(curMat, st.prevView);
    const float tDelta = std::fabs(curMat[12] - st.prevView[12]) +
                         std::fabs(curMat[13] - st.prevView[13]) +
                         std::fabs(curMat[14] - st.prevView[14]);
    const float fDelta = MaxDiff16(curMat, st.prevView);
    st.lastRotDelta = rDelta;
    st.lastTransDelta = tDelta;
    if (rDelta > 0.00015f || tDelta > 0.002f) {
        ++st.changedCount;
    }
    std::memcpy(st.prevView, curMat, sizeof(curMat));

    if (rDelta > 0.00015f && rDelta < 3.5f && fDelta < 25.0f) {
        ++st.motionMatches;
        st.score = (std::min)(2.5f, layoutScore + 0.25f * static_cast<float>(st.motionMatches));
    } else if ((layout.hasProj || (layout.hasViewProj && m_hasObservedProj)) &&
               (layout.hasWorld || layout.hasViewProj) && st.seenCount >= 3u) {
        st.score = layoutScore + 0.30f;
    }

    // Lock only when genuinely validated: either Proj + paired View/VP, or >= 3 observed motion updates
    const bool readyToLock = ((layout.hasProj || (layout.hasViewProj && m_hasObservedProj)) && st.seenCount >= 3u && st.score >= 1.10f) ||
                             (st.motionMatches >= 3u && st.score >= 1.15f);
    if (readyToLock) {
        m_lockedLayout = layout;
        m_hasLock = true;
        m_lockedInvalidStreak = 0;
        m_lockedHasCrossSliceProj = (!layout.hasProj && layout.hasViewProj && m_hasObservedProj);
        m_lockedScore = st.score;
        m_lockedMotionMatches = st.motionMatches;
        m_lockedHasInversePair = layout.hasWorld;
        m_fastLockedBaseVA.store(effectiveKey, std::memory_order_release);
        m_fastLockedEndVA.store(effectiveKey + windowSize, std::memory_order_release);
        LOG_INFO("[FPV] Active gameplay camera candidate detected (cbKey=0x%llX off=+%u size=%zu compact=%d hasProj=%d crossProj=%d hasWorld=%d hasVP=%d)",
                 static_cast<unsigned long long>(effectiveKey), layout.viewOffset, windowSize,
                 layout.isCompact3x4 ? 1 : 0, layout.hasProj ? 1 : 0, m_lockedHasCrossSliceProj ? 1 : 0,
                 layout.hasWorld ? 1 : 0, layout.hasViewProj ? 1 : 0);
        LOG_INFO("[FPV] Candidate matrix classified (rowMaj=%d LH=%d pos=(%.2f,%.2f,%.2f))",
                 layout.rowMajorInMemory ? 1 : 0, layout.isLeftHanded ? 1 : 0,
                 curMat[12], curMat[13], curMat[14]);
        LOG_INFO("[FPV] Camera transform validated (score=%.2f, matches=%u)", st.score, st.motionMatches);
        return ApplyOrRestoreOnLayout(data, windowSize, m_lockedLayout);
    }

    return false;
}

bool UniversalScanner::HasLockedCamera() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hasLock;
}

bool UniversalScanner::WasLastWriteApplied() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastWriteApplied;
}

bool UniversalScanner::IsWriteAuthorized() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_writeAuthorized;
}

size_t UniversalScanner::GetCandidateCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_candidateStats.size();
}

bool UniversalScanner::IsValidatingCandidates() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_hasLock && !m_candidateStats.empty();
}

bool UniversalScanner::WasOverrideAttemptFailed() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_overrideAttemptFailed;
}

uint64_t UniversalScanner::GetLockedBufferKey() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hasLock ? m_lockedLayout.bufferKey : 0ULL;
}

uint32_t UniversalScanner::GetLockedMatrixOffset() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hasLock ? m_lockedLayout.viewOffset : 0u;
}

bool UniversalScanner::IsLockedRange(uint64_t bufferKey, uint64_t spanBytes) const {
    const uint64_t base = m_fastLockedBaseVA.load(std::memory_order_acquire);
    const uint64_t end = m_fastLockedEndVA.load(std::memory_order_acquire);
    if (base == 0ULL) return false;
    return bufferKey >= base && bufferKey + spanBytes <= end;
}

UniversalScanner::DiscoveryDiagnostics UniversalScanner::GetDiscoveryDiagnostics() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    DiscoveryDiagnostics d{};
    d.totalSlicesObserved = m_totalSlicesObserved;
    d.slicesAnalyzed = m_slicesAnalyzed;
    d.projSlicesDetected = m_projSlicesDetected;
    d.bonePaletteRejections = m_bonePaletteRejections;
    d.negativeCooldownHits = m_negativeCooldownHits;
    d.candidateCount = m_candidateStats.size();
    d.hasLockedCamera = m_hasLock;
    d.lockedScore = m_lockedScore;
    d.lockedHasSameSliceProj = m_hasLock && m_lockedLayout.hasProj;
    d.lockedHasCrossSliceProj = m_hasLock && m_lockedHasCrossSliceProj;
    d.lockedHasInversePair = m_hasLock && m_lockedHasInversePair;
    d.lockedMotionMatches = m_lockedMotionMatches;
    // Documented Phase B1 safety invariant: SetGraphicsRootDescriptorTable & CopyBufferRegion hooks
    // remain disabled until explicit heap/bundle contention verification passes BUG-14 limits.
    d.descriptorTableHooksActive = false;
    d.copyBufferRegionHooksActive = false;
    return d;
}

} // namespace engine_scanners
} // namespace vrinject
