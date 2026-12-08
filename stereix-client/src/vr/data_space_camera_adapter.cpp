#include "vr/data_space_camera_adapter.h"
#include "core/logger.h"
#include <DirectXMath.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vrinject {
namespace {

bool IsSafeWritableDataPage(const void* addr, size_t bytes) {
    if (!addr || bytes == 0) return false;
    const uintptr_t p = reinterpret_cast<uintptr_t>(addr);
    if (p < 0x10000ULL || p > 0x00007FFFFFFFFFFFULL) return false;

    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;

    // STRICT DENUVO / ANTI-TAMPER INVARIANT:
    // 1. NEVER modify PE image sections (MEM_IMAGE) with any execute flags, or read-only pages.
    // 2. Dynamic heap allocations (MEM_PRIVATE) in engines such as Capcom RE Engine are commonly
    //    allocated with PAGE_EXECUTE_READWRITE (0x40); permit writable MEM_PRIVATE heap pages while
    //    still forbidding execute-only / execute-read / read-only pages.
    if (mbi.Type == MEM_PRIVATE) {
        constexpr DWORD kAllowedHeap = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if ((mbi.Protect & kAllowedHeap) == 0) {
            return false;
        }
    } else {
        constexpr DWORD kAllowedStatic = PAGE_READWRITE | PAGE_WRITECOPY;
        constexpr DWORD kForbiddenExec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if ((mbi.Protect & kAllowedStatic) == 0 || (mbi.Protect & kForbiddenExec) != 0) {
            return false;
        }
    }

    const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t regionEnd = regionStart + mbi.RegionSize;
    return (p >= regionStart && (p + bytes) <= regionEnd);
}

bool SafeReadBytes(const void* addr, void* dst, size_t bytes) {
    if (!addr || !dst || bytes == 0) return false;
    __try {
        std::memcpy(dst, addr, bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeWriteBytes(void* addr, const void* src, size_t bytes) {
    if (!IsSafeWritableDataPage(addr, bytes) || !src) return false;
    __try {
        std::memcpy(addr, src, bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void Transpose4x4(const float src[16], float dst[16]) {
    float tmp[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            tmp[r * 4 + c] = src[c * 4 + r];
        }
    }
    std::memcpy(dst, tmp, sizeof(tmp));
}

void Multiply4x4(const float a[16], const float b[16], float out[16]) {
    float res[16]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            res[r * 4 + c] =
                a[r * 4 + 0] * b[0 * 4 + c] +
                a[r * 4 + 1] * b[1 * 4 + c] +
                a[r * 4 + 2] * b[2 * 4 + c] +
                a[r * 4 + 3] * b[3 * 4 + c];
        }
    }
    std::memcpy(out, res, sizeof(res));
}

bool Invert4x4(const float in[16], float out[16]) {
    DirectX::XMMATRIX m = DirectX::XMLoadFloat4x4(reinterpret_cast<const DirectX::XMFLOAT4X4*>(in));
    DirectX::XMVECTOR det{};
    DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(&det, m);
    float d = DirectX::XMVectorGetX(det);
    if (!std::isfinite(d) || std::fabs(d) < 1e-8f) return false;
    DirectX::XMStoreFloat4x4(reinterpret_cast<DirectX::XMFLOAT4X4*>(out), inv);
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(out[i])) return false;
    }
    return true;
}

bool IsOrthonormal3x3(const float m[16]) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m[i]) || std::fabs(m[i]) > 1e6f) return false;
    }
    if (std::fabs(m[15] - 1.0f) > 0.08f) return false;

    for (int c = 0; c < 3; ++c) {
        const float len2 = m[0 * 4 + c] * m[0 * 4 + c] +
                           m[1 * 4 + c] * m[1 * 4 + c] +
                           m[2 * 4 + c] * m[2 * 4 + c];
        if (std::fabs(len2 - 1.0f) > 0.12f) return false;
    }
    const float dot01 = m[0] * m[1] + m[4] * m[5] + m[8] * m[9];
    const float dot02 = m[0] * m[2] + m[4] * m[6] + m[8] * m[10];
    const float dot12 = m[1] * m[2] + m[5] * m[6] + m[9] * m[10];
    return (std::fabs(dot01) < 0.12f && std::fabs(dot02) < 0.12f && std::fabs(dot12) < 0.12f);
}

bool IsOrthonormalViewOrWorld(const float m[16]) {
    if (!IsOrthonormal3x3(m)) return false;
    return (std::fabs(m[3]) <= 0.08f && std::fabs(m[7]) <= 0.08f && std::fabs(m[11]) <= 0.08f);
}

bool DetectCompact3x4InMemory(const float raw[16]) {
    for (int i = 0; i < 12; ++i) {
        if (!std::isfinite(raw[i]) || std::fabs(raw[i]) > 50000.0f) return false;
    }
    const float colTrans = std::fabs(raw[3]) + std::fabs(raw[7]) + std::fabs(raw[11]);
    if (colTrans <= 0.10f) return false;

    const float l0 = raw[0] * raw[0] + raw[1] * raw[1] + raw[2] * raw[2];
    const float l1 = raw[4] * raw[4] + raw[5] * raw[5] + raw[6] * raw[6];
    const float l2 = raw[8] * raw[8] + raw[9] * raw[9] + raw[10] * raw[10];
    if (std::fabs(l0 - 1.0f) > 0.12f || std::fabs(l1 - 1.0f) > 0.12f || std::fabs(l2 - 1.0f) > 0.12f) return false;

    const float c0 = raw[0] * raw[0] + raw[4] * raw[4] + raw[8] * raw[8];
    const float c1 = raw[1] * raw[1] + raw[5] * raw[5] + raw[9] * raw[9];
    const float c2 = raw[2] * raw[2] + raw[6] * raw[6] + raw[10] * raw[10];
    if (std::fabs(c0 - 1.0f) > 0.12f || std::fabs(c1 - 1.0f) > 0.12f || std::fabs(c2 - 1.0f) > 0.12f) return false;

    const float dot01 = raw[0] * raw[4] + raw[1] * raw[5] + raw[2] * raw[6];
    const float dot12 = raw[4] * raw[8] + raw[5] * raw[9] + raw[6] * raw[10];
    const float dot02 = raw[0] * raw[8] + raw[1] * raw[9] + raw[2] * raw[10];
    if (std::fabs(dot01) > 0.12f || std::fabs(dot12) > 0.12f || std::fabs(dot02) > 0.12f) return false;

    const float det = raw[0] * (raw[5] * raw[10] - raw[6] * raw[9]) -
                      raw[1] * (raw[4] * raw[10] - raw[6] * raw[8]) +
                      raw[2] * (raw[4] * raw[9]  - raw[5] * raw[8]);
    return std::fabs(std::fabs(det) - 1.0f) <= 0.15f;
}

bool DetectRowMajorLayout(const float raw[16], bool fallbackRowMajor);

uint8_t* ResolveMaybeIndirectMatrixAddr(uint8_t* addr) {
    if (!addr) return nullptr;
    // First check if addr ALREADY contains an orthonormal 4x4 or compact 3x4 matrix directly,
    // so identity-like floats (1.0f, 0.0f -> 0x3F800000) are never mistaken for a 64-bit pointer!
    float direct[16]{};
    if (SafeReadBytes(addr, direct, sizeof(direct))) {
        const bool rm = DetectRowMajorLayout(direct, true);
        float cand[16]{};
        if (!rm) Transpose4x4(direct, cand); else std::memcpy(cand, direct, sizeof(cand));
        if (IsOrthonormalViewOrWorld(cand) || DetectCompact3x4InMemory(direct)) {
            return addr;
        }
    }

    uintptr_t derefVal = 0;
    if (SafeReadBytes(addr, &derefVal, sizeof(derefVal))) {
        if (derefVal >= 0x10000ULL && derefVal <= 0x00007FFFFFFFFFFFULL && (derefVal & 3ULL) == 0ULL) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void*>(derefVal), &mbi, sizeof(mbi)) != 0 &&
                mbi.State == MEM_COMMIT &&
                (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) != 0 &&
                (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0) {
                return reinterpret_cast<uint8_t*>(derefVal);
            }
        }
    }
    return addr;
}

bool DetectRowMajorLayout(const float raw[16], bool fallbackRowMajor) {
    const float colTrans = std::fabs(raw[3]) + std::fabs(raw[7]) + std::fabs(raw[11]);
    const float rowTrans = std::fabs(raw[12]) + std::fabs(raw[13]) + std::fabs(raw[14]);
    if (colTrans > 0.05f && rowTrans <= 0.05f) return false; // Column-major
    if (rowTrans > 0.05f && colTrans <= 0.05f) return true;  // Row-major
    if (colTrans > rowTrans * 2.0f && colTrans > 0.10f) return false;
    if (rowTrans > colTrans * 2.0f && rowTrans > 0.10f) return true;
    return fallbackRowMajor;
}

bool IsWidescreenProjection(const float m[16]) {
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    const float m00 = std::fabs(m[0]);
    const float m11 = std::fabs(m[5]);
    if (m00 < 0.2f || m00 > 6.0f || m11 < 0.2f || m11 > 6.0f) return false;
    const float ratio = m11 / m00;
    if (ratio < 1.20f || ratio > 2.80f) return false;
    if (std::fabs(m[1]) > 0.05f || std::fabs(m[4]) > 0.05f) return false;
    if (std::fabs(m[15]) > 0.05f) return false;
    return (std::fabs(std::fabs(m[11]) - 1.0f) <= 0.05f);
}

bool ReadMatrixCanonical(const uint8_t* addr, bool isDouble, bool rowMajorInMemory, bool isCompact3x4, float outRowMajor[16]) {
    if (!addr) return false;
    float raw[16]{};
    if (isCompact3x4 && !isDouble) {
        float raw12[12]{};
        if (!SafeReadBytes(addr, raw12, sizeof(raw12))) return false;
        std::memcpy(raw, raw12, sizeof(raw12));
        raw[12] = 0.0f; raw[13] = 0.0f; raw[14] = 0.0f; raw[15] = 1.0f;
        if (!rowMajorInMemory) {
            Transpose4x4(raw, outRowMajor);
        } else {
            std::memcpy(outRowMajor, raw, sizeof(raw));
        }
        return true;
    }
    if (isDouble) {
        double d[16]{};
        if (!SafeReadBytes(addr, d, sizeof(d))) return false;
        for (int i = 0; i < 16; ++i) raw[i] = static_cast<float>(d[i]);
    } else {
        if (!SafeReadBytes(addr, raw, sizeof(raw))) return false;
    }
    if (!rowMajorInMemory) {
        Transpose4x4(raw, outRowMajor);
    } else {
        std::memcpy(outRowMajor, raw, sizeof(raw));
    }
    return true;
}

bool ReadNormalizedRigidTransform(
    const uint8_t* addr,
    bool isDouble,
    bool fallbackRowMajor,
    bool& ioIsCompact3x4,
    bool& outRowMajorInMemory,
    float outCanonical[16],
    float outRawDebug[16])
{
    if (!addr) return false;
    if (ioIsCompact3x4 && !isDouble) {
        outRowMajorInMemory = false;
        float raw12[12]{};
        if (!SafeReadBytes(addr, raw12, sizeof(raw12))) return false;
        std::memcpy(outRawDebug, raw12, sizeof(raw12));
        outRawDebug[12] = 0.0f; outRawDebug[13] = 0.0f; outRawDebug[14] = 0.0f; outRawDebug[15] = 1.0f;
        Transpose4x4(outRawDebug, outCanonical);
        return IsOrthonormalViewOrWorld(outCanonical);
    }

    if (!ReadMatrixCanonical(addr, isDouble, true, false, outRawDebug)) return false;
    outRowMajorInMemory = DetectRowMajorLayout(outRawDebug, fallbackRowMajor);
    if (!outRowMajorInMemory) {
        Transpose4x4(outRawDebug, outCanonical);
    } else {
        std::memcpy(outCanonical, outRawDebug, sizeof(float) * 16);
    }
    if (IsOrthonormalViewOrWorld(outCanonical)) {
        return true;
    }

    // Auto-detect compact 3x4 (48-byte) layout where bytes [+48..+63] hold an adjacent matrix!
    if (!isDouble && DetectCompact3x4InMemory(outRawDebug)) {
        ioIsCompact3x4 = true;
        outRowMajorInMemory = false;
        float padded[16]{};
        std::memcpy(padded, outRawDebug, sizeof(float) * 12);
        padded[12] = 0.0f; padded[13] = 0.0f; padded[14] = 0.0f; padded[15] = 1.0f;
        Transpose4x4(padded, outCanonical);
        return IsOrthonormalViewOrWorld(outCanonical);
    }
    return false;
}

bool WriteMatrixCanonical(uint8_t* addr, bool isDouble, bool rowMajorInMemory, bool isCompact3x4, const float inRowMajor[16]) {
    if (!addr) return false;
    float toStore[16]{};
    if (!rowMajorInMemory) {
        Transpose4x4(inRowMajor, toStore);
    } else {
        std::memcpy(toStore, inRowMajor, sizeof(toStore));
    }
    if (isCompact3x4 && !isDouble) {
        // STRICT 48-BYTE INVARIANT: Never touch [+48..+63] of adjacent matrix in packed 3x4 arrays!
        return SafeWriteBytes(addr, toStore, 12 * sizeof(float));
    }
    if (isDouble) {
        double d[16]{};
        for (int i = 0; i < 16; ++i) d[i] = static_cast<double>(toStore[i]);
        return SafeWriteBytes(addr, d, sizeof(d));
    }
    return SafeWriteBytes(addr, toStore, sizeof(toStore));
}

float MatrixMaxDiff(const float a[16], const float b[16]) {
    float maxD = 0.0f;
    for (int i = 0; i < 16; ++i) {
        maxD = (std::max)(maxD, std::fabs(a[i] - b[i]));
    }
    return maxD;
}

void GetPresetOffsets(FirstPersonPreset preset, float& outForwardMeters, float& outUpMeters) {
    switch (preset) {
        case FirstPersonPreset::CloseOverShoulder:
            outForwardMeters = 1.35f;
            outUpMeters = 0.12f;
            break;
        case FirstPersonPreset::EyeLevelFirstPerson:
            outForwardMeters = 2.10f;
            outUpMeters = 0.18f;
            break;
        case FirstPersonPreset::WideFirstPerson:
            outForwardMeters = 2.65f;
            outUpMeters = 0.22f;
            break;
        case FirstPersonPreset::OffThirdPerson:
        default:
            outForwardMeters = 0.0f;
            outUpMeters = 0.0f;
            break;
    }
}

} // namespace

DataSpaceCameraAdapter::~DataSpaceCameraAdapter() {
    RestoreOriginalStateImpl();
}

void DataSpaceCameraAdapter::InvertRigid4x4(const float in[16], float out[16]) {
    const float rx[3] = { in[0], in[4], in[8] };
    const float ry[3] = { in[1], in[5], in[9] };
    const float rz[3] = { in[2], in[6], in[10] };
    const float tx = in[12];
    const float ty = in[13];
    const float tz = in[14];
    out[0]  = rx[0]; out[1]  = rx[1]; out[2]  = rx[2]; out[3]  = 0.0f;
    out[4]  = ry[0]; out[5]  = ry[1]; out[6]  = ry[2]; out[7]  = 0.0f;
    out[8]  = rz[0]; out[9]  = rz[1]; out[10] = rz[2]; out[11] = 0.0f;
    out[12] = -(tx * rx[0] + ty * ry[0] + tz * rz[0]);
    out[13] = -(tx * rx[1] + ty * ry[1] + tz * rz[1]);
    out[14] = -(tx * rx[2] + ty * ry[2] + tz * rz[2]);
    out[15] = 1.0f;
}

bool DataSpaceCameraAdapter::LooksLikeWorldTransform(const float m[16]) {
    return (std::fabs(m[1]) + 0.04f < std::fabs(m[4]));
}

void DataSpaceCameraAdapter::ComputeShiftedCameraMatrices(
    const float inViewRowMajor[16],
    float rightMeters,
    float upMeters,
    float forwardMeters,
    bool isLeftHanded,
    float outViewRowMajor[16],
    float outWorldRowMajor[16],
    float outCamPosWorld[3])
{
    std::memcpy(outViewRowMajor, inViewRowMajor, sizeof(float) * 16);

    // Camera basis axes in world space are columns 0, 1, 2 of the row-major View matrix
    const float rx[3] = { inViewRowMajor[0], inViewRowMajor[4], inViewRowMajor[8] };
    const float ry[3] = { inViewRowMajor[1], inViewRowMajor[5], inViewRowMajor[9] };
    const float rz[3] = { inViewRowMajor[2], inViewRowMajor[6], inViewRowMajor[10] };

    // Forward axis sign in view space (+Z for LH DirectX/RE Engine, -Z for RH)
    const float sz = isLeftHanded ? 1.0f : -1.0f;

    // Shift camera-space translation row: moving camera by (+dx, +dy, +sz*dz) shifts view-space coords by (-dx, -dy, -sz*dz)
    outViewRowMajor[12] = inViewRowMajor[12] - rightMeters;
    outViewRowMajor[13] = inViewRowMajor[13] - upMeters;
    outViewRowMajor[14] = inViewRowMajor[14] - (sz * forwardMeters);
    outViewRowMajor[15] = 1.0f;

    // Reconstruct exact world camera position P' = -(t'_x * Rx + t'_y * Ry + t'_z * Rz)
    const float tx = outViewRowMajor[12];
    const float ty = outViewRowMajor[13];
    const float tz = outViewRowMajor[14];
    outCamPosWorld[0] = -(tx * rx[0] + ty * ry[0] + tz * rz[0]);
    outCamPosWorld[1] = -(tx * rx[1] + ty * ry[1] + tz * rz[1]);
    outCamPosWorld[2] = -(tx * rx[2] + ty * ry[2] + tz * rz[2]);

    // Build exact inverse World Camera Transform W' = (V')^{-1}
    outWorldRowMajor[0]  = rx[0]; outWorldRowMajor[1]  = rx[1]; outWorldRowMajor[2]  = rx[2]; outWorldRowMajor[3]  = 0.0f;
    outWorldRowMajor[4]  = ry[0]; outWorldRowMajor[5]  = ry[1]; outWorldRowMajor[6]  = ry[2]; outWorldRowMajor[7]  = 0.0f;
    outWorldRowMajor[8]  = rz[0]; outWorldRowMajor[9]  = rz[1]; outWorldRowMajor[10] = rz[2]; outWorldRowMajor[11] = 0.0f;
    outWorldRowMajor[12] = outCamPosWorld[0];
    outWorldRowMajor[13] = outCamPosWorld[1];
    outWorldRowMajor[14] = outCamPosWorld[2];
    outWorldRowMajor[15] = 1.0f;
}

void DataSpaceCameraAdapter::UpdateLockedAddresses(
    uint8_t* viewAddress,
    uint8_t* projAddress,
    bool isDoublePrecision,
    bool isLeftHanded,
    bool rowMajorInMemory,
    const std::vector<uint8_t*>& siblingViewAddresses,
    bool isCompact3x4)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    uint8_t* resolvedView = ResolveMaybeIndirectMatrixAddr(viewAddress);
    uint8_t* resolvedProj = ResolveMaybeIndirectMatrixAddr(projAddress);
    const size_t matBytes = isDoublePrecision ? (16 * sizeof(double))
                                              : (isCompact3x4 ? (12 * sizeof(float)) : (16 * sizeof(float)));

    auto refreshSiblings = [&]() {
        std::vector<SiblingViewRecord> nextSiblings;
        for (uint8_t* rawSib : siblingViewAddresses) {
            uint8_t* rs = ResolveMaybeIndirectMatrixAddr(rawSib);
            if (!rs || rs == resolvedView) continue;
            if (!IsSafeWritableDataPage(rs, matBytes)) continue;
            bool dup = false;
            for (const auto& s : nextSiblings) {
                if (s.address == rs) { dup = true; break; }
            }
            if (!dup) {
                SiblingViewRecord rec{};
                rec.address = rs;
                rec.rowMajor = isCompact3x4 ? false : rowMajorInMemory;
                rec.isCompact3x4 = isCompact3x4;
                nextSiblings.push_back(rec);
            }
        }
        bool changed = (nextSiblings.size() != m_siblings.size());
        if (!changed) {
            for (size_t i = 0; i < nextSiblings.size(); ++i) {
                if (nextSiblings[i].address != m_siblings[i].address) { changed = true; break; }
            }
        }
        if (changed) {
            for (auto& s : m_siblings) {
                const size_t restoreBytes = m_layout.isDoublePrecision
                    ? (16 * sizeof(double))
                    : (s.isCompact3x4 ? (12 * sizeof(float)) : (16 * sizeof(float)));
                if (s.hasWritten && IsSafeWritableDataPage(s.address, restoreBytes)) {
                    float cur[16]{};
                    if (ReadMatrixCanonical(s.address, m_layout.isDoublePrecision, s.rowMajor, s.isCompact3x4, cur) &&
                        MatrixMaxDiff(cur, s.writtenView) < 0.05f) {
                        WriteMatrixCanonical(s.address, m_layout.isDoublePrecision, s.rowMajor, s.isCompact3x4, s.originalView);
                    }
                }
            }
            m_siblings = std::move(nextSiblings);
        }
    };

    if (resolvedView == m_layout.viewAddress &&
        isDoublePrecision == m_layout.isDoublePrecision &&
        (m_layout.handednessFromProj || isLeftHanded == m_layout.isLeftHanded) &&
        isCompact3x4 == m_layout.isCompact3x4) {
        refreshSiblings();
        return;
    }

    RestoreOriginalLocked();
    m_layout = {};
    m_layout.viewAddress = resolvedView;
    m_layout.isDoublePrecision = isDoublePrecision;
    m_layout.isLeftHanded = isLeftHanded;
    m_layout.isCompact3x4 = isCompact3x4;
    m_layout.rowMajorInMemory = isCompact3x4 ? false : rowMajorInMemory;
    m_lastWritePersisted = false;
    m_nonPersistingWrites = 0;
    m_hasRoPrev = false;
    m_roDiagCounter = 0;
    m_siblings.clear();

    if (!resolvedView) return;

    m_layout.writablePageVerified = IsSafeWritableDataPage(resolvedView, matBytes);
    if (!m_layout.writablePageVerified) {
        MEMORY_BASIC_INFORMATION mbi{};
        DWORD prot = 0;
        DWORD type = 0;
        if (VirtualQuery(resolvedView, &mbi, sizeof(mbi)) != 0) {
            prot = mbi.Protect;
            type = mbi.Type;
        }
        LOG_WARN("[L2-CAM-STRUCT] REJECTED addr=%p (raw=%p) not writable data page (Type=0x%X Protect=0x%X)",
                 resolvedView, viewAddress, static_cast<unsigned>(type), static_cast<unsigned>(prot));
        return;
    }
    refreshSiblings();
    ProbeNeighborhoodLocked(resolvedView, resolvedProj);
}

void DataSpaceCameraAdapter::ProbeNeighborhoodLocked(uint8_t* viewAddr, uint8_t* hintProjAddr) {
    float rawMat[16]{};
    float primaryMat[16]{};
    if (!ReadNormalizedRigidTransform(
            viewAddr,
            m_layout.isDoublePrecision,
            m_layout.rowMajorInMemory,
            m_layout.isCompact3x4,
            m_layout.rowMajorInMemory,
            primaryMat,
            rawMat)) {
        LOG_WARN("[L2-CAM-STRUCT] addr=%p non-orthonormal (rowMaj=%d compact=%d) r0=(%.2f,%.2f,%.2f,%.2f) r1=(%.2f,%.2f,%.2f,%.2f) r2=(%.2f,%.2f,%.2f,%.2f) r3=(%.2f,%.2f,%.2f,%.2f)",
                 viewAddr, m_layout.rowMajorInMemory ? 1 : 0, m_layout.isCompact3x4 ? 1 : 0,
                 rawMat[0], rawMat[1], rawMat[2], rawMat[3],
                 rawMat[4], rawMat[5], rawMat[6], rawMat[7],
                 rawMat[8], rawMat[9], rawMat[10], rawMat[11],
                 rawMat[12], rawMat[13], rawMat[14], rawMat[15]);
        return;
    }

    m_layout.viewSlotIsWorld = LooksLikeWorldTransform(primaryMat);
    float viewMat[16]{};
    float expectedPartner[16]{};
    float expectedPos[3]{};
    if (m_layout.viewSlotIsWorld) {
        InvertRigid4x4(primaryMat, viewMat);
        std::memcpy(expectedPartner, viewMat, sizeof(expectedPartner));
        expectedPos[0] = primaryMat[12];
        expectedPos[1] = primaryMat[13];
        expectedPos[2] = primaryMat[14];
    } else {
        std::memcpy(viewMat, primaryMat, sizeof(viewMat));
        float tmpView[16]{};
        ComputeShiftedCameraMatrices(viewMat, 0.0f, 0.0f, 0.0f, m_layout.isLeftHanded, tmpView, expectedPartner, expectedPos);
    }

    const size_t fullMatBytes = m_layout.isDoublePrecision ? (16 * sizeof(double)) : (16 * sizeof(float));
    const size_t partnerBytes = m_layout.isDoublePrecision
        ? (16 * sizeof(double))
        : (m_layout.isCompact3x4 ? (12 * sizeof(float)) : (16 * sizeof(float)));

    // 1. Check hinted projection pointer if within nearby struct range
    float projMat[16]{};
    if (hintProjAddr && hintProjAddr != viewAddr) {
        const ptrdiff_t diff = hintProjAddr - viewAddr;
        if (diff >= -0x400 && diff <= 0x400 && IsSafeWritableDataPage(hintProjAddr, fullMatBytes)) {
            float cand[16]{};
            if (ReadMatrixCanonical(hintProjAddr, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, cand) &&
                IsWidescreenProjection(cand)) {
                m_layout.hasProj = true;
                m_layout.projMatrixOffset = static_cast<int32_t>(diff);
                std::memcpy(projMat, cand, sizeof(projMat));
            }
        }
    }

    // 2. Scan writable 16-byte-aligned neighborhood outward from viewAddr (closest offset wins,
    //    preventing matches against adjacent double-buffered / previous-frame camera copies).
    auto forEachOutwardOffset = [&](auto&& fn) {
        for (int32_t dist = 16; dist <= 0x300; dist += 16) {
            fn(+dist);
            if (dist <= 0x200) {
                fn(-dist);
            }
        }
    };

    forEachOutwardOffset([&](int32_t off) {
        if (m_layout.hasWorld && m_layout.hasProj) return;
        uint8_t* probe = viewAddr + off;
        if (!m_layout.hasWorld && IsSafeWritableDataPage(probe, partnerBytes)) {
            float cand[16]{};
            if (ReadMatrixCanonical(probe, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, cand) &&
                MatrixMaxDiff(cand, expectedPartner) < 0.05f) {
                m_layout.hasWorld = true;
                m_layout.worldMatrixOffset = off;
            }
        }
        if (!m_layout.hasProj && IsSafeWritableDataPage(probe, fullMatBytes)) {
            float cand[16]{};
            if (ReadMatrixCanonical(probe, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, cand) &&
                IsWidescreenProjection(cand)) {
                m_layout.hasProj = true;
                m_layout.projMatrixOffset = off;
                std::memcpy(projMat, cand, sizeof(projMat));
            }
        }
    });

    if (m_layout.hasProj) {
        m_layout.isLeftHanded = (projMat[11] > 0.0f);
        m_layout.handednessFromProj = true;
    }

    // 3. If Proj was found, discover closest paired ViewProj (= View * Proj) and InvViewProj
    if (m_layout.hasProj) {
        float expectedVp[16]{};
        Multiply4x4(viewMat, projMat, expectedVp);
        float expectedInvVp[16]{};
        const bool hasValidInvVp = Invert4x4(expectedVp, expectedInvVp);

        forEachOutwardOffset([&](int32_t off) {
            if (m_layout.hasViewProj && (!hasValidInvVp || m_layout.hasInvViewProj)) return;
            if (off == m_layout.projMatrixOffset || (m_layout.hasWorld && off == m_layout.worldMatrixOffset)) return;
            uint8_t* probe = viewAddr + off;
            if (!IsSafeWritableDataPage(probe, fullMatBytes)) return;

            float cand[16]{};
            if (!ReadMatrixCanonical(probe, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, cand)) return;

            if (!m_layout.hasViewProj && MatrixMaxDiff(cand, expectedVp) < 0.08f) {
                m_layout.hasViewProj = true;
                m_layout.viewProjOffset = off;
            } else if (hasValidInvVp && !m_layout.hasInvViewProj && MatrixMaxDiff(cand, expectedInvVp) < 0.12f) {
                m_layout.hasInvViewProj = true;
                m_layout.invViewProjOffset = off;
            }
        });
    }

    // 4. Discover closest standalone CameraPos float3/double3 outside the primary/partner matrices
    const size_t posBytes = m_layout.isDoublePrecision ? (3 * sizeof(double)) : (3 * sizeof(float));
    forEachOutwardOffset([&](int32_t off) {
        if (m_layout.hasCameraPos) return;
        if (off >= 0 && off < static_cast<int32_t>(partnerBytes)) return;
        if (m_layout.hasWorld && off >= m_layout.worldMatrixOffset && off < m_layout.worldMatrixOffset + static_cast<int32_t>(partnerBytes)) return;
        uint8_t* probe = viewAddr + off;
        if (!IsSafeWritableDataPage(probe, posBytes)) return;

        float p[3]{};
        if (m_layout.isDoublePrecision) {
            double d[3]{};
            if (!SafeReadBytes(probe, d, sizeof(d))) return;
            p[0] = static_cast<float>(d[0]);
            p[1] = static_cast<float>(d[1]);
            p[2] = static_cast<float>(d[2]);
        } else {
            if (!SafeReadBytes(probe, p, sizeof(p))) return;
        }
        if (std::fabs(p[0] - expectedPos[0]) < 0.05f &&
            std::fabs(p[1] - expectedPos[1]) < 0.05f &&
            std::fabs(p[2] - expectedPos[2]) < 0.05f &&
            (std::fabs(expectedPos[0]) + std::fabs(expectedPos[1]) + std::fabs(expectedPos[2]) > 0.25f)) {
            m_layout.hasCameraPos = true;
            m_layout.cameraPosOffset = off;
        }
    });

    LOG_INFO("[L2-CAM-STRUCT] addr=%p dbl=%d compact=%d isWorld=%d rw=%d LH=%d rowMaj=%d sibs=%zu | world=%d(%+d) proj=%d(%+d) vp=%d(%+d) invVp=%d(%+d) pos=%d(%+d) camPos=(%.2f,%.2f,%.2f)",
             viewAddr,
             m_layout.isDoublePrecision ? 1 : 0,
             m_layout.isCompact3x4 ? 1 : 0,
             m_layout.viewSlotIsWorld ? 1 : 0,
             m_layout.writablePageVerified ? 1 : 0,
             m_layout.isLeftHanded ? 1 : 0,
             m_layout.rowMajorInMemory ? 1 : 0,
             m_siblings.size(),
             m_layout.hasWorld ? 1 : 0, m_layout.worldMatrixOffset,
             m_layout.hasProj ? 1 : 0, m_layout.projMatrixOffset,
             m_layout.hasViewProj ? 1 : 0, m_layout.viewProjOffset,
             m_layout.hasInvViewProj ? 1 : 0, m_layout.invViewProjOffset,
             m_layout.hasCameraPos ? 1 : 0, m_layout.cameraPosOffset,
             expectedPos[0], expectedPos[1], expectedPos[2]);

    if (!m_layout.hasWorld || !m_layout.hasViewProj) {
        std::string extra;
        int foundExtra = 0;
        forEachOutwardOffset([&](int32_t off) {
            if (foundExtra >= 6) return;
            uint8_t* probe = viewAddr + off;
            if (!IsSafeWritableDataPage(probe, partnerBytes)) return;
            float rawC[16]{};
            float candC[16]{};
            bool rm = m_layout.rowMajorInMemory;
            bool compactC = m_layout.isCompact3x4;
            if (ReadNormalizedRigidTransform(probe, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, compactC, rm, candC, rawC)) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "%s%+d(rm=%d c34=%d t=%.1f,%.1f,%.1f)",
                              foundExtra > 0 ? ", " : "", off, rm ? 1 : 0, compactC ? 1 : 0, candC[12], candC[13], candC[14]);
                extra += buf;
                ++foundExtra;
            }
        });
        if (!extra.empty()) {
            LOG_INFO("[L2-CAM-NEIGHBORS] ortho=[%s]", extra.c_str());
        }
    }
}

IStereixEngineAdapter DataSpaceCameraAdapter::MakeCAbiAdapter() {
    IStereixEngineAdapter a{};
    a.structSize = sizeof(IStereixEngineAdapter);
    a.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    a.userContext = this;
    a.ProbeCapabilities = &DataSpaceCameraAdapter::StaticProbeCapabilities;
    a.OnFrameUpdate = &DataSpaceCameraAdapter::StaticOnFrameUpdate;
    a.RestoreOriginalState = &DataSpaceCameraAdapter::StaticRestoreOriginalState;
    a.Shutdown = &DataSpaceCameraAdapter::StaticShutdown;
    return a;
}

FirstPersonPreset DataSpaceCameraAdapter::CycleFirstPersonPreset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    const int next = (static_cast<int>(m_preset) + 1) % 4;
    m_preset = static_cast<FirstPersonPreset>(next);
    m_nonPersistingWrites = 0;
    m_diagFrameCounter = 0; // Log immediately on next frame after cycling [F5]
    if (m_preset == FirstPersonPreset::OffThirdPerson) {
        RestoreOriginalLocked();
    } else if (m_layout.viewAddress && m_layout.writablePageVerified) {
        // Re-probe live struct neighborhood in gameplay (initial lock may have happened on Title Screen!)
        m_layout.hasWorld = false;
        m_layout.hasProj = false;
        m_layout.hasViewProj = false;
        m_layout.hasInvViewProj = false;
        m_layout.hasCameraPos = false;
        ProbeNeighborhoodLocked(m_layout.viewAddress, nullptr);
    }
    const bool attached = (m_layout.viewAddress != nullptr && m_layout.writablePageVerified);
    const FirstPersonPreset effective = (attached && m_writeAuthorized) ? m_preset : FirstPersonPreset::OffThirdPerson;
    LOG_INFO("DataSpaceCameraAdapter: [F5] requested=%s effective=%s attached=%d rw=%d auth=%d addr=%p.",
             PresetName(m_preset), PresetName(effective),
             attached ? 1 : 0, m_layout.writablePageVerified ? 1 : 0,
             m_writeAuthorized ? 1 : 0, m_layout.viewAddress);
    return m_preset;
}

void DataSpaceCameraAdapter::SetFirstPersonPreset(FirstPersonPreset preset) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_preset = preset;
    m_nonPersistingWrites = 0;
    if (m_preset == FirstPersonPreset::OffThirdPerson || !m_writeAuthorized) {
        RestoreOriginalLocked();
    }
}

void DataSpaceCameraAdapter::SetWriteAuthorized(bool authorized) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_writeAuthorized = authorized;
    if (!m_writeAuthorized && m_hasAppliedWrite) {
        RestoreOriginalLocked();
    }
}

bool DataSpaceCameraAdapter::IsWriteAuthorized() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_writeAuthorized;
}

bool DataSpaceCameraAdapter::HasAttachedCamera() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return (m_layout.viewAddress != nullptr && m_layout.writablePageVerified);
}

bool DataSpaceCameraAdapter::DidOverrideFail() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_nonPersistingWrites >= 3u;
}

FirstPersonPreset DataSpaceCameraAdapter::GetFirstPersonPreset() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_preset;
}

const char* DataSpaceCameraAdapter::PresetName(FirstPersonPreset preset) {
    switch (preset) {
        case FirstPersonPreset::CloseOverShoulder:   return "FPP_CLOSE (+1.35m)";
        case FirstPersonPreset::EyeLevelFirstPerson: return "FPP_EYES (+2.10m)";
        case FirstPersonPreset::WideFirstPerson:     return "FPP_WIDE (+2.65m)";
        case FirstPersonPreset::OffThirdPerson:
        default:                                     return "OFF (3rd-Person VR)";
    }
}

DiscoveredCameraStructLayout DataSpaceCameraAdapter::GetDiscoveredLayout() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_layout;
}

bool DataSpaceCameraAdapter::DidLastWritePersist() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastWritePersisted;
}

uint64_t DataSpaceCameraAdapter::GetSuccessfulWrites() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_successfulWrites;
}

uint32_t DataSpaceCameraAdapter::GetNonPersistingWriteStreak() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_nonPersistingWrites;
}

int DataSpaceCameraAdapter::StaticProbeCapabilities(void* ctx, StereixAdapterDescriptor* outDesc) {
    return ctx ? static_cast<DataSpaceCameraAdapter*>(ctx)->ProbeCapabilitiesImpl(outDesc) : 0;
}

int DataSpaceCameraAdapter::StaticOnFrameUpdate(void* ctx, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output) {
    return ctx ? static_cast<DataSpaceCameraAdapter*>(ctx)->OnFrameUpdateImpl(input, output) : 0;
}

void DataSpaceCameraAdapter::StaticRestoreOriginalState(void* ctx) {
    if (ctx) static_cast<DataSpaceCameraAdapter*>(ctx)->RestoreOriginalStateImpl();
}

void DataSpaceCameraAdapter::StaticShutdown(void* ctx) {
    if (ctx) static_cast<DataSpaceCameraAdapter*>(ctx)->RestoreOriginalStateImpl();
}

int DataSpaceCameraAdapter::ProbeCapabilitiesImpl(StereixAdapterDescriptor* outDesc) {
    if (!outDesc || outDesc->structSize != sizeof(StereixAdapterDescriptor) ||
        outDesc->abiVersion != STEREIX_ADAPTER_ABI_VERSION) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    std::snprintf(outDesc->adapterName, sizeof(outDesc->adapterName), "DataSpace6DofCameraAdapter");
    std::snprintf(outDesc->engineFamily, sizeof(outDesc->engineFamily), "UniversalDataSpace");
    outDesc->supportedCapabilities =
        STEREIX_CAP_CAMERA_READ |
        STEREIX_CAP_CAMERA_WRITE_6DOF |
        STEREIX_CAP_FIRST_PERSON_ATTACH;
    return 1;
}

int DataSpaceCameraAdapter::OnFrameUpdateImpl(const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output) {
    if (!input || !output ||
        input->structSize != sizeof(StereixAdapterFrameInput) ||
        output->structSize != sizeof(StereixAdapterFrameOutput)) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    output->activeCapabilities = STEREIX_CAP_NONE;
    output->sceneHint = STEREIX_SCENE_HINT_UNKNOWN;
    output->originalHudSafelyHidden = 0u;
    output->cameraWriteApplied = 0u;
    output->activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;

    if (!m_layout.viewAddress || !m_layout.writablePageVerified) {
        if (m_hasAppliedWrite) {
            RestoreOriginalLocked();
        }
        return 1;
    }
    output->activeCapabilities |= STEREIX_CAP_CAMERA_READ;

    if (!m_writeAuthorized || m_preset == FirstPersonPreset::OffThirdPerson || input->requestFirstPerson == 0u) {
        if ((m_roDiagCounter++ % 90ULL) == 0ULL) {
            float roRaw[16]{};
            float roPrimary[16]{};
            if (ReadNormalizedRigidTransform(
                    m_layout.viewAddress,
                    m_layout.isDoublePrecision,
                    m_layout.rowMajorInMemory,
                    m_layout.isCompact3x4,
                    m_layout.rowMajorInMemory,
                    roPrimary,
                    roRaw)) {
                float roView[16]{};
                float roWorld[16]{};
                if (m_layout.viewSlotIsWorld) {
                    std::memcpy(roWorld, roPrimary, sizeof(roWorld));
                    InvertRigid4x4(roWorld, roView);
                } else {
                    std::memcpy(roView, roPrimary, sizeof(roView));
                    InvertRigid4x4(roView, roWorld);
                }
                float roRotD = 0.0f;
                float roPosD = 0.0f;
                if (m_hasRoPrev) {
                    for (int r = 0; r < 3; ++r) {
                        for (int c = 0; c < 3; ++c) {
                            roRotD += std::fabs(roWorld[r * 4 + c] - m_roPrevPrimary[r * 4 + c]);
                        }
                    }
                    roPosD = std::fabs(roWorld[12] - m_roPrevPrimary[12]) +
                             std::fabs(roWorld[13] - m_roPrevPrimary[13]) +
                             std::fabs(roWorld[14] - m_roPrevPrimary[14]);
                }
                std::memcpy(m_roPrevPrimary, roWorld, sizeof(roWorld));
                m_hasRoPrev = true;

                MEMORY_BASIC_INFORMATION mbi{};
                DWORD memType = 0, memProt = 0;
                size_t memSz = 0;
                if (VirtualQuery(m_layout.viewAddress, &mbi, sizeof(mbi)) != 0) {
                    memType = mbi.Type;
                    memProt = mbi.Protect;
                    memSz = mbi.RegionSize;
                }
                float projM00 = 0.0f, projM11 = 0.0f, projAsp = 0.0f;
                if (m_layout.hasProj) {
                    float pMat[16]{};
                    if (ReadMatrixCanonical(m_layout.viewAddress + m_layout.projMatrixOffset,
                                            m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, pMat)) {
                        projM00 = pMat[0];
                        projM11 = pMat[5];
                        if (std::fabs(projM00) > 0.05f && std::fabs(projM11) > 0.05f) {
                            projAsp = std::fabs(projM11) / std::fabs(projM00);
                        }
                    }
                }
                LOG_INFO("[L2-CAM-RO-DIAG] addr=%p mem=(t=0x%X,p=0x%X,sz=0x%zX) rm=%d c34=%d isW=%d auth=0 camPos=(%.2f,%.2f,%.2f) fwd=(%.3f,%.3f,%.3f) rotD=%.4f posD=%.4f world=%d(%+d) proj=%d(%+d,m00=%.3f,m11=%.3f,asp=%.3f) vp=%d(%+d) invVp=%d(%+d)",
                         m_layout.viewAddress,
                         static_cast<unsigned>(memType), static_cast<unsigned>(memProt), memSz,
                         m_layout.rowMajorInMemory ? 1 : 0, m_layout.isCompact3x4 ? 1 : 0, m_layout.viewSlotIsWorld ? 1 : 0,
                         roWorld[12], roWorld[13], roWorld[14],
                         roWorld[8], roWorld[9], roWorld[10],
                         roRotD, roPosD,
                         m_layout.hasWorld ? 1 : 0, m_layout.worldMatrixOffset,
                         m_layout.hasProj ? 1 : 0, m_layout.projMatrixOffset, projM00, projM11, projAsp,
                         m_layout.hasViewProj ? 1 : 0, m_layout.viewProjOffset,
                         m_layout.hasInvViewProj ? 1 : 0, m_layout.invViewProjOffset);
            }
        }
        if (m_preset != FirstPersonPreset::OffThirdPerson && (m_diagFrameCounter++ % 240ULL) == 0ULL) {
            const char* reason = !m_writeAuthorized ? "write_not_authorized" : "requestFirstPerson=0";
            LOG_INFO("[L2-CAM-FPP] SKIPPED requested=%s effective=%s reason=%s",
                     PresetName(m_preset), PresetName(FirstPersonPreset::OffThirdPerson), reason);
        }
        if (m_hasAppliedWrite) {
            RestoreOriginalLocked();
        }
        return 1;
    }

    float rawCur[16]{};
    float curPrimary[16]{};
    if (!ReadNormalizedRigidTransform(
            m_layout.viewAddress,
            m_layout.isDoublePrecision,
            m_layout.rowMajorInMemory,
            m_layout.isCompact3x4,
            m_layout.rowMajorInMemory,
            curPrimary,
            rawCur)) {
        if ((m_diagFrameCounter++ % 240ULL) == 0ULL) {
            LOG_WARN("[L2-CAM-FPP] SKIPPED preset=%s reason=nonOrthonormal rowMaj=%d compact=%d r3=(%.2f,%.2f,%.2f,%.2f) c3=(%.2f,%.2f,%.2f,%.2f)",
                     PresetName(m_preset), m_layout.rowMajorInMemory ? 1 : 0, m_layout.isCompact3x4 ? 1 : 0,
                     rawCur[12], rawCur[13], rawCur[14], rawCur[15],
                     rawCur[3], rawCur[7], rawCur[11], rawCur[15]);
        }
        return 1;
    }

    // Honesty & anti-drift check:
    // If our previous frame's written primary matrix is still sitting in RAM untouched, use our saved
    // clean baseline so we NEVER accumulate infinite forward drift across frames!
    float basePrimary[16]{};
    if (m_hasAppliedWrite && MatrixMaxDiff(curPrimary, m_lastWrittenView) < 0.02f) {
        m_lastWritePersisted = true;
        m_nonPersistingWrites = 0;
        std::memcpy(basePrimary, m_lastOriginalView, sizeof(basePrimary));
    } else {
        m_lastWritePersisted = false;
        if (m_hasAppliedWrite) {
            ++m_nonPersistingWrites;
            if (m_nonPersistingWrites >= 3u) {
                if ((m_diagFrameCounter++ % 240ULL) == 0ULL) {
                    LOG_WARN("[L2-CAM-FPP] OVERRIDE_FAILED requested=%s reason=non_persisting_writes streak=%u addr=%p",
                             PresetName(m_preset), m_nonPersistingWrites, m_layout.viewAddress);
                }
                m_hasAppliedWrite = false;
                return 1;
            }
        }
        std::memcpy(basePrimary, curPrimary, sizeof(basePrimary));
        std::memcpy(m_lastOriginalView, curPrimary, sizeof(m_lastOriginalView));
        if (m_layout.hasWorld) {
            ReadMatrixCanonical(m_layout.viewAddress + m_layout.worldMatrixOffset,
                                m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, m_lastOriginalWorld);
        }
        if (m_layout.hasViewProj) {
            ReadMatrixCanonical(m_layout.viewAddress + m_layout.viewProjOffset,
                                m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, m_lastOriginalViewProj);
        }
        if (m_layout.hasInvViewProj) {
            ReadMatrixCanonical(m_layout.viewAddress + m_layout.invViewProjOffset,
                                m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, m_lastOriginalInvViewProj);
        }
        if (m_layout.hasCameraPos) {
            uint8_t* posPtr = m_layout.viewAddress + m_layout.cameraPosOffset;
            if (m_layout.isDoublePrecision) {
                double d[3]{};
                if (SafeReadBytes(posPtr, d, sizeof(d))) {
                    m_lastOriginalCamPos[0] = static_cast<float>(d[0]);
                    m_lastOriginalCamPos[1] = static_cast<float>(d[1]);
                    m_lastOriginalCamPos[2] = static_cast<float>(d[2]);
                }
            } else {
                SafeReadBytes(posPtr, m_lastOriginalCamPos, sizeof(m_lastOriginalCamPos));
            }
        }
    }

    float baseView[16]{};
    float baseWorld[16]{};
    if (m_layout.viewSlotIsWorld) {
        std::memcpy(baseWorld, basePrimary, sizeof(baseWorld));
        InvertRigid4x4(baseWorld, baseView);
    } else {
        std::memcpy(baseView, basePrimary, sizeof(baseView));
        InvertRigid4x4(baseView, baseWorld);
    }

    float fppFwd = 0.0f;
    float fppUp = 0.0f;
    GetPresetOffsets(m_preset, fppFwd, fppUp);

    // Combine First-Person eye attachment with live 6DOF HMD translational delta (clamped for comfort)
    float hmdRight = 0.0f;
    float hmdUp = 0.0f;
    float hmdFwd = 0.0f;
    if ((input->headPose.validFlags & 2u) != 0u) {
        if (std::isfinite(input->headPose.px)) hmdRight = (std::min)(0.75f, (std::max)(-0.75f, input->headPose.px));
        if (std::isfinite(input->headPose.py)) hmdUp    = (std::min)(0.50f, (std::max)(-0.50f, input->headPose.py));
        if (std::isfinite(input->headPose.pz)) hmdFwd   = (std::min)(0.75f, (std::max)(-0.75f, -input->headPose.pz));
    }

    float newView[16]{};
    float newWorld[16]{};
    float newCamPos[3]{};
    ComputeShiftedCameraMatrices(
        baseView,
        hmdRight,
        fppUp + hmdUp,
        fppFwd + hmdFwd,
        m_layout.isLeftHanded,
        newView,
        newWorld,
        newCamPos);

    const float* primaryWrite = m_layout.viewSlotIsWorld ? newWorld : newView;
    const float* partnerWrite = m_layout.viewSlotIsWorld ? newView : newWorld;

    if (!WriteMatrixCanonical(m_layout.viewAddress, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, primaryWrite)) {
        return 1;
    }

    if (m_layout.hasWorld) {
        WriteMatrixCanonical(m_layout.viewAddress + m_layout.worldMatrixOffset,
                             m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, partnerWrite);
    }

    if (m_layout.hasProj && (m_layout.hasViewProj || m_layout.hasInvViewProj)) {
        float projMat[16]{};
        if (ReadMatrixCanonical(m_layout.viewAddress + m_layout.projMatrixOffset,
                                m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, projMat) &&
            IsWidescreenProjection(projMat)) {
            float newVp[16]{};
            Multiply4x4(newView, projMat, newVp);
            if (m_layout.hasViewProj) {
                WriteMatrixCanonical(m_layout.viewAddress + m_layout.viewProjOffset,
                                     m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, newVp);
            }
            if (m_layout.hasInvViewProj) {
                float newInvVp[16]{};
                if (Invert4x4(newVp, newInvVp)) {
                    WriteMatrixCanonical(m_layout.viewAddress + m_layout.invViewProjOffset,
                                         m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, newInvVp);
                }
            }
        }
    }

    if (m_layout.hasCameraPos) {
        uint8_t* posPtr = m_layout.viewAddress + m_layout.cameraPosOffset;
        if (m_layout.isDoublePrecision) {
            double d[3] = { newCamPos[0], newCamPos[1], newCamPos[2] };
            SafeWriteBytes(posPtr, d, sizeof(d));
        } else {
            SafeWriteBytes(posPtr, newCamPos, sizeof(newCamPos));
        }
    }

    std::memcpy(m_lastWrittenView, primaryWrite, sizeof(m_lastWrittenView));
    m_hasAppliedWrite = true;
    ++m_successfulWrites;

    // Also update coherent sibling View & World matrix copies discovered by PageScanner/CameraDeltaTracker
    const size_t minSibBytes = m_layout.isDoublePrecision ? (16 * sizeof(double)) : (12 * sizeof(float));
    uint32_t sibWrites = 0;
    for (auto& sib : m_siblings) {
        if (!sib.address || !IsSafeWritableDataPage(sib.address, minSibBytes)) continue;
        float sibRaw[16]{};
        float sibCur[16]{};
        if (!ReadNormalizedRigidTransform(
                sib.address,
                m_layout.isDoublePrecision,
                m_layout.rowMajorInMemory,
                sib.isCompact3x4,
                sib.rowMajor,
                sibCur,
                sibRaw)) {
            continue;
        }
        const size_t exactSibBytes = m_layout.isDoublePrecision
            ? (16 * sizeof(double))
            : (sib.isCompact3x4 ? (12 * sizeof(float)) : (16 * sizeof(float)));
        if (!IsSafeWritableDataPage(sib.address, exactSibBytes)) continue;

        const bool sibPersisted = (sib.hasWritten && MatrixMaxDiff(sibCur, sib.writtenView) < 0.02f);
        bool matchesView = false;
        bool matchesWorld = false;
        if (!sibPersisted) {
            matchesView  = (MatrixMaxDiff(sibCur, baseView) < 0.18f);
            matchesWorld = !matchesView && (MatrixMaxDiff(sibCur, baseWorld) < 0.18f);
            if (!matchesView && !matchesWorld) continue;
            sib.isWorld = matchesWorld;
            std::memcpy(sib.originalView, sibCur, sizeof(sib.originalView));
        }
        const float* sibTarget = sib.isWorld ? newWorld : newView;
        if (WriteMatrixCanonical(sib.address, m_layout.isDoublePrecision, sib.rowMajor, sib.isCompact3x4, sibTarget)) {
            std::memcpy(sib.writtenView, sibTarget, sizeof(sib.writtenView));
            sib.hasWritten = true;
            ++sibWrites;
        }
    }

    output->activeCapabilities |= (STEREIX_CAP_CAMERA_WRITE_6DOF | STEREIX_CAP_FIRST_PERSON_ATTACH);
    output->cameraWriteApplied = 1u;
    output->activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;

    const uint64_t fIdx = m_diagFrameCounter++;
    if (fIdx == 0ULL || fIdx == 1ULL || fIdx == 5ULL || (fIdx % 240ULL) == 0ULL) {
        LOG_INFO("[L2-CAM-FPP] f=%llu requested=%s effective=%s persisted=%d writes=%llu sibs=%u/%zu offset=(R=%.2f,U=%.2f,F=%.2f) newPos=(%.2f,%.2f,%.2f)",
                 static_cast<unsigned long long>(fIdx),
                 PresetName(m_preset),
                 PresetName(m_preset),
                 m_lastWritePersisted ? 1 : 0,
                 static_cast<unsigned long long>(m_successfulWrites),
                 sibWrites,
                 m_siblings.size(),
                 hmdRight, fppUp + hmdUp, fppFwd + hmdFwd,
                 newCamPos[0], newCamPos[1], newCamPos[2]);
    }
    return 1;
}

void DataSpaceCameraAdapter::RestoreOriginalStateImpl() {
    std::lock_guard<std::mutex> lock(m_mutex);
    RestoreOriginalLocked();
}

void DataSpaceCameraAdapter::RestoreOriginalLocked() {
    if (!m_hasAppliedWrite || !m_layout.viewAddress || !m_layout.writablePageVerified) {
        m_hasAppliedWrite = false;
        return;
    }

    // Only write back original matrices if our modified values are still present (don't overwrite fresh game frames)
    float curView[16]{};
    if (ReadMatrixCanonical(m_layout.viewAddress, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, curView) &&
        MatrixMaxDiff(curView, m_lastWrittenView) < 0.05f) {
        WriteMatrixCanonical(m_layout.viewAddress, m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, m_lastOriginalView);
        if (m_layout.hasWorld) {
            WriteMatrixCanonical(m_layout.viewAddress + m_layout.worldMatrixOffset,
                                 m_layout.isDoublePrecision, m_layout.rowMajorInMemory, m_layout.isCompact3x4, m_lastOriginalWorld);
        }
        if (m_layout.hasViewProj) {
            WriteMatrixCanonical(m_layout.viewAddress + m_layout.viewProjOffset,
                                 m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, m_lastOriginalViewProj);
        }
        if (m_layout.hasInvViewProj) {
            WriteMatrixCanonical(m_layout.viewAddress + m_layout.invViewProjOffset,
                                 m_layout.isDoublePrecision, m_layout.rowMajorInMemory, false, m_lastOriginalInvViewProj);
        }
        if (m_layout.hasCameraPos) {
            uint8_t* posPtr = m_layout.viewAddress + m_layout.cameraPosOffset;
            if (m_layout.isDoublePrecision) {
                double d[3] = { m_lastOriginalCamPos[0], m_lastOriginalCamPos[1], m_lastOriginalCamPos[2] };
                SafeWriteBytes(posPtr, d, sizeof(d));
            } else {
                SafeWriteBytes(posPtr, m_lastOriginalCamPos, sizeof(m_lastOriginalCamPos));
            }
        }
    }
    for (auto& sib : m_siblings) {
        if (!sib.hasWritten || !sib.address) continue;
        float curSib[16]{};
        if (ReadMatrixCanonical(sib.address, m_layout.isDoublePrecision, sib.rowMajor, sib.isCompact3x4, curSib) &&
            MatrixMaxDiff(curSib, sib.writtenView) < 0.05f) {
            WriteMatrixCanonical(sib.address, m_layout.isDoublePrecision, sib.rowMajor, sib.isCompact3x4, sib.originalView);
        }
        sib.hasWritten = false;
    }
    m_hasAppliedWrite = false;
    m_nonPersistingWrites = 0;
}

} // namespace vrinject
