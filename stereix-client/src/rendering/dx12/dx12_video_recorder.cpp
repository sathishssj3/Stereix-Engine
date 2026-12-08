#include "rendering/dx12/dx12_video_recorder.h"
#include "rendering/dx12/dx12_fence_manager.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/logger.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace vrinject {

namespace {

// 64 KB FP16->sRGB8 and FP16->Linear8 lookup tables (fit in L1/L2 cache; zero per-pixel pow/float math)
uint8_t g_fp16ToSrgb8[65536];
uint8_t g_fp16ToLinear8[65536];
std::once_flag g_fp16LutOnce;

inline float HalfToFloat(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            uint32_t m = mant;
            int e = -14;
            while ((m & 0x0400u) == 0) {
                m <<= 1;
                --e;
            }
            m &= 0x03FFu;
            bits = sign | (static_cast<uint32_t>(e + 127) << 23) | (m << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

inline float LinearToSrgb(float c) {
    if (!std::isfinite(c) || c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

inline uint8_t FloatToByte(float v) {
    if (!std::isfinite(v) || v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return static_cast<uint8_t>(v * 255.0f + 0.5f);
}

void EnsureFp16Luts() {
    std::call_once(g_fp16LutOnce, []() {
        for (uint32_t i = 0; i < 65536u; ++i) {
            const float f = HalfToFloat(static_cast<uint16_t>(i));
            g_fp16ToSrgb8[i] = FloatToByte(LinearToSrgb(f));
            g_fp16ToLinear8[i] = FloatToByte(f);
        }
    });
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

std::string ToForwardSlashes(std::string s) {
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

bool EnsureDirectoryTree(const std::string& dir) {
    if (dir.empty()) return false;
    std::string cur;
    cur.reserve(dir.size());
    for (size_t i = 0; i < dir.size(); ++i) {
        char ch = dir[i];
        cur.push_back(ch);
        if ((ch == '\\' || ch == '/') && cur.size() > 3) {
            CreateDirectoryW(Utf8ToWide(cur).c_str(), nullptr);
        }
    }
    if (CreateDirectoryW(Utf8ToWide(dir).c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

std::string MakeTimestampTag() {
    std::time_t now = std::time(nullptr);
    std::tm tmLocal{};
    localtime_s(&tmLocal, &now);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  tmLocal.tm_year + 1900, tmLocal.tm_mon + 1, tmLocal.tm_mday,
                  tmLocal.tm_hour, tmLocal.tm_min, tmLocal.tm_sec);
    return std::string(buf);
}

void PlayAudioCueAsync(bool isStart) {
    std::thread([isStart]() {
        if (isStart) {
            Beep(880, 85);
            Beep(1320, 115);
        } else {
            Beep(1046, 85);
            Beep(660, 130);
        }
    }).detach();
}

bool IsSupportedEyeFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return true;
        default:
            return false;
    }
}

DXGI_FORMAT ResolveCopyableFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return DXGI_FORMAT_R10G10B10A2_UNORM;
        default:                                return fmt;
    }
}

bool CreateConfiguredSinkWriter(
    const std::wstring& widePath,
    uint32_t outW,
    uint32_t outH,
    uint32_t fps,
    uint32_t bitrateBps,
    bool enableHardwareTransforms,
    Microsoft::WRL::ComPtr<IMFSinkWriter>& outWriter,
    DWORD& outStreamIndex,
    HRESULT& outHr,
    const char*& outStage)
{
    outWriter.Reset();
    outStreamIndex = 0;
    outHr = S_OK;
    outStage = "";

    Microsoft::WRL::ComPtr<IMFAttributes> attrs;
    if (FAILED(outHr = MFCreateAttributes(&attrs, 3))) {
        outStage = "MFCreateAttributes";
        return false;
    }
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHardwareTransforms ? TRUE : FALSE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

    if (FAILED(outHr = MFCreateSinkWriterFromURL(widePath.c_str(), nullptr, attrs.Get(), &outWriter))) {
        outStage = "MFCreateSinkWriterFromURL";
        return false;
    }

    // Output H.264 stream type
    Microsoft::WRL::ComPtr<IMFMediaType> outType;
    if (FAILED(outHr = MFCreateMediaType(&outType))) {
        outStage = "CreateOutMediaType";
        return false;
    }
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    outType->SetUINT32(MF_MT_AVG_BITRATE, bitrateBps);
    outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, outW, outH);
    MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(outHr = outWriter->AddStream(outType.Get(), &outStreamIndex))) {
        outStage = "AddStream";
        return false;
    }

    // Input RGB32 (BGRA in memory) top-down stream type
    Microsoft::WRL::ComPtr<IMFMediaType> inType;
    if (FAILED(outHr = MFCreateMediaType(&inType))) {
        outStage = "CreateInMediaType";
        return false;
    }
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    inType->SetUINT32(MF_MT_DEFAULT_STRIDE, outW * 4u); // Explicit positive stride = top-down (never flipped)
    inType->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    inType->SetUINT32(MF_MT_SAMPLE_SIZE, outW * outH * 4u);
    MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, outW, outH);
    MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, fps, 1);
    MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(outHr = outWriter->SetInputMediaType(outStreamIndex, inType.Get(), nullptr))) {
        outStage = "SetInputMediaType";
        return false;
    }

    if (FAILED(outHr = outWriter->BeginWriting())) {
        outStage = "BeginWriting";
        return false;
    }
    return true;
}

bool WriteBgraFrameToSinkWriter(
    IMFSinkWriter* writer,
    DWORD streamIndex,
    const uint8_t* bgraData,
    uint32_t outW,
    uint32_t outH,
    LONGLONG sampleTimeHns,
    LONGLONG durationHns)
{
    if (!writer || !bgraData) return false;
    const DWORD byteSize = outW * outH * 4u;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(byteSize, &buf))) {
        return false;
    }
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr)) || !dst) {
        return false;
    }
    std::memcpy(dst, bgraData, byteSize);
    buf->Unlock();
    buf->SetCurrentLength(byteSize);

    Microsoft::WRL::ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) {
        return false;
    }
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(sampleTimeHns);
    sample->SetSampleDuration(durationHns);
    return SUCCEEDED(writer->WriteSample(streamIndex, sample.Get()));
}

} // namespace

DX12VideoRecorder::~DX12VideoRecorder() {
    Stop(nullptr, false);
}

void DX12VideoRecorder::ComputeOutputDims(uint32_t srcW, uint32_t srcH, uint32_t& outW, uint32_t& outH) {
    if (srcW < 16u || srcH < 16u) {
        outW = 640u;
        outH = 640u;
        return;
    }
    const uint32_t maxSide = (std::max)(srcW, srcH);
    double scale = 1.0;
    if (maxSide > kMaxOutputDim) {
        scale = static_cast<double>(kMaxOutputDim) / static_cast<double>(maxSide);
    }
    uint32_t w = static_cast<uint32_t>(std::lround(static_cast<double>(srcW) * scale));
    uint32_t h = static_cast<uint32_t>(std::lround(static_cast<double>(srcH) * scale));
    // Align to 16-pixel H.264 macroblock boundary (required by hardware MFTs)
    w = (w + 8u) & ~15u;
    h = (h + 8u) & ~15u;
    if (w < 64u) w = 64u;
    if (h < 64u) h = 64u;
    outW = w;
    outH = h;
}

bool DX12VideoRecorder::EncodeSyntheticBgraMp4ForTest(
    const std::string& outputPath,
    uint32_t width,
    uint32_t height,
    uint32_t frameCount,
    uint32_t fps)
{
    if (outputPath.empty() || width < 64u || height < 64u || frameCount == 0u || fps == 0u) {
        return false;
    }
    const size_t slashPos = outputPath.find_last_of("\\/");
    if (slashPos != std::string::npos) {
        EnsureDirectoryTree(outputPath.substr(0, slashPos));
    }

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = (coHr == S_OK || coHr == S_FALSE);
    const HRESULT mfHr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    const bool didInitMf = SUCCEEDED(mfHr);

    bool ok = false;
    if (didInitMf) {
        Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
        DWORD streamIdx = 0;
        HRESULT failHr = S_OK;
        const char* failStage = "";
        const std::wstring widePath = Utf8ToWide(outputPath);

        bool writerReady = CreateConfiguredSinkWriter(
            widePath, width, height, fps, 6000000u, true, writer, streamIdx, failHr, failStage);
        if (!writerReady) {
            writerReady = CreateConfiguredSinkWriter(
                widePath, width, height, fps, 6000000u, false, writer, streamIdx, failHr, failStage);
        }

        if (writerReady && writer) {
            std::vector<uint8_t> frame(static_cast<size_t>(width) * height * 4u, 0u);
            const LONGLONG durHns = 10000000LL / static_cast<LONGLONG>(fps);
            bool allWritten = true;
            for (uint32_t f = 0; f < frameCount; ++f) {
                for (uint32_t y = 0; y < height; ++y) {
                    uint8_t* row = frame.data() + static_cast<size_t>(y) * width * 4u;
                    const uint8_t g = static_cast<uint8_t>((y * 255u) / height);
                    for (uint32_t x = 0; x < width; ++x) {
                        const uint8_t r = static_cast<uint8_t>(((x + f * 8u) * 255u) / width);
                        const uint8_t b = static_cast<uint8_t>((f * 16u) & 255u);
                        row[x * 4u + 0u] = b;
                        row[x * 4u + 1u] = g;
                        row[x * 4u + 2u] = r;
                        row[x * 4u + 3u] = 255u;
                    }
                }
                if (!WriteBgraFrameToSinkWriter(
                        writer.Get(), streamIdx, frame.data(), width, height,
                        static_cast<LONGLONG>(f) * durHns, durHns)) {
                    allWritten = false;
                    break;
                }
            }
            if (allWritten && SUCCEEDED(writer->Finalize())) {
                ok = true;
            }
        }
        writer.Reset();
        MFShutdown();
    }
    if (didInitCom) {
        CoUninitialize();
    }
    return ok;
}

std::string DX12VideoRecorder::GetLastOutputPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_outputPath;
}

bool DX12VideoRecorder::StartLocked(
    ID3D12Device* device,
    uint32_t srcW,
    uint32_t srcH,
    DXGI_FORMAT srcFmt,
    bool eyeIsLinear,
    const std::string& outputDir)
{
    if (!device || srcW < 16u || srcH < 16u || !IsSupportedEyeFormat(srcFmt)) {
        return false;
    }
    EnsureFp16Luts();

    const std::string dir = outputDir.empty() ? std::string("debug_dumps") : outputDir;
    EnsureDirectoryTree(dir);

    ComputeOutputDims(srcW, srcH, m_outWidth, m_outHeight);
    m_srcWidth = srcW;
    m_srcHeight = srcH;
    m_srcFormat = srcFmt;
    m_eyeIsLinear = eyeIsLinear;
    m_outputPath = dir + "\\vr_capture_" + MakeTimestampTag() + ".mp4";

    D3D12_RESOURCE_DESC texDesc{};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = srcW;
    texDesc.Height = srcH;
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = ResolveCopyableFormat(srcFmt);
    texDesc.SampleDesc.Count = 1;
    texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT numRows = 0;
    UINT64 rowBytes = 0;
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(&texDesc, 0, 1, 0, &fp, &numRows, &rowBytes, &totalBytes);
    if (totalBytes == 0) {
        return false;
    }

    D3D12_HEAP_PROPERTIES rbHeap{};
    rbHeap.Type = D3D12_HEAP_TYPE_READBACK;

    D3D12_RESOURCE_DESC rbDesc{};
    rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rbDesc.Width = totalBytes;
    rbDesc.Height = 1;
    rbDesc.DepthOrArraySize = 1;
    rbDesc.MipLevels = 1;
    rbDesc.Format = DXGI_FORMAT_UNKNOWN;
    rbDesc.SampleDesc.Count = 1;
    rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    for (size_t i = 0; i < kSlotCount; ++i) {
        m_slots[i] = {};
        m_slots[i].footprint = fp;
        m_slots[i].totalBytes = totalBytes;
        m_slots[i].state = SlotState::Free;
        if (FAILED(device->CreateCommittedResource(
                &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&m_slots[i].buffer)))) {
            for (size_t j = 0; j <= i; ++j) {
                m_slots[j].buffer.Reset();
                m_slots[j].state = SlotState::Free;
            }
            LOG_WARN("[VIDEO-CAP] Failed to allocate system-RAM readback slot %zu (%llu bytes).",
                     i, static_cast<unsigned long long>(totalBytes));
            return false;
        }
        m_slots[i].buffer->SetName(L"Stereix_VideoCaptureReadback");
    }

    m_encodeQueue.clear();
    m_stopRequested = false;
    m_encoderInitFailed = false;
    m_framesEncoded = 0;
    m_framesDropped = 0;
    m_startClock = std::chrono::steady_clock::now();
    m_lastCaptureClock = m_startClock - std::chrono::milliseconds(100);
    m_hasCapturedAnyFrame = false;
    m_active.store(true, std::memory_order_release);

    m_encoderThread = std::thread(&DX12VideoRecorder::EncoderThreadMain, this);

    LOG_INFO("[VIDEO-CAP] Recording STARTED -> %s (src=%ux%u fmt=%d linear=%d -> out=%ux%u @ %ufps H.264 %.1fMbps)",
             ToForwardSlashes(m_outputPath).c_str(),
             m_srcWidth, m_srcHeight, static_cast<int>(m_srcFormat), m_eyeIsLinear ? 1 : 0,
             m_outWidth, m_outHeight, kTargetFps, static_cast<double>(kBitrateBps) / 1e6);
    PlayAudioCueAsync(true);
    return true;
}

void DX12VideoRecorder::PollCompletedCopies(DX12FenceManager* fenceManager) {
    if (!m_active.load(std::memory_order_acquire) || !fenceManager) {
        return;
    }
    const uint64_t completed = fenceManager->GetCompletedValue();
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < kSlotCount; ++i) {
            if (m_slots[i].state == SlotState::GpuInFlight &&
                m_slots[i].fenceValue != 0 &&
                completed >= m_slots[i].fenceValue) {
                m_slots[i].state = SlotState::QueuedForEncode;
                m_encodeQueue.push_back(static_cast<int>(i));
                notify = true;
            }
        }
    }
    if (notify) {
        m_cv.notify_one();
    }
}

int DX12VideoRecorder::RecordEyeCopyIfDue(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12Resource* srcEye,
    bool eyeIsLinear,
    const std::string& outputDir,
    bool& outAutoStopped)
{
    outAutoStopped = false;
    if (!device || !cmdList || !srcEye) {
        return -1;
    }

    D3D12_RESOURCE_DESC srcDesc{};
    if (!dx12_seh::SafeGetResourceDesc(srcEye, srcDesc) ||
        srcDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        srcDesc.SampleDesc.Count != 1u) {
        return -1;
    }

    const uint32_t srcW = static_cast<uint32_t>(srcDesc.Width);
    const uint32_t srcH = srcDesc.Height;

    std::unique_lock<std::mutex> lock(m_mutex);

    if (m_active.load(std::memory_order_acquire)) {
        if (m_encoderInitFailed) {
            lock.unlock();
            Stop(nullptr, true);
            outAutoStopped = true;
            return -1;
        }
        // Auto-stop safely if eye dimensions/format changed or max duration reached
        const auto now = std::chrono::steady_clock::now();
        const auto elapsedSec = std::chrono::duration_cast<std::chrono::seconds>(now - m_startClock).count();
        if (srcW != m_srcWidth || srcH != m_srcHeight || srcDesc.Format != m_srcFormat ||
            elapsedSec >= static_cast<long long>(kMaxDurationSec)) {
            if (elapsedSec >= static_cast<long long>(kMaxDurationSec)) {
                LOG_INFO("[VIDEO-CAP] Reached %u s safety duration cap — finalizing video cleanly.", kMaxDurationSec);
            } else {
                LOG_INFO("[VIDEO-CAP] Eye format/size changed mid-recording — finalizing video cleanly.");
            }
            lock.unlock();
            Stop(nullptr, true);
            outAutoStopped = true;
            return -1;
        }
    } else {
        if (!StartLocked(device, srcW, srcH, srcDesc.Format, eyeIsLinear, outputDir)) {
            outAutoStopped = true;
            return -1;
        }
    }

    // Pace to 30 fps (33.0 ms interval) so GPU copy & encoder bandwidth stays negligible
    const auto now = std::chrono::steady_clock::now();
    const auto sinceLastUs = std::chrono::duration_cast<std::chrono::microseconds>(now - m_lastCaptureClock).count();
    constexpr int64_t kMinIntervalUs = 32500; // ~30.8 fps ceiling
    if (m_hasCapturedAnyFrame && sinceLastUs < kMinIntervalUs) {
        return -1;
    }

    int freeSlot = -1;
    for (size_t i = 0; i < kSlotCount; ++i) {
        if (m_slots[i].state == SlotState::Free && m_slots[i].buffer) {
            freeSlot = static_cast<int>(i);
            break;
        }
    }
    if (freeSlot < 0) {
        ++m_framesDropped;
        return -1;
    }

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = m_slots[freeSlot].buffer.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dstLoc.PlacedFootprint = m_slots[freeSlot].footprint;

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = srcEye;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    if (!dx12_seh::SafeCopyTextureRegion(cmdList, &dstLoc, 0, 0, 0, &srcLoc, nullptr)) {
        return -1;
    }

    m_slots[freeSlot].state = SlotState::RecordingCmd;
    m_slots[freeSlot].fenceValue = 0;
    m_slots[freeSlot].captureTimeUs = std::chrono::duration_cast<std::chrono::microseconds>(now - m_startClock).count();
    m_lastCaptureClock = now;
    m_hasCapturedAnyFrame = true;
    return freeSlot;
}

void DX12VideoRecorder::MarkSlotSubmitted(int slotIndex, uint64_t fenceValue) {
    if (slotIndex < 0 || slotIndex >= static_cast<int>(kSlotCount)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_slots[slotIndex].state == SlotState::RecordingCmd) {
        if (fenceValue != 0) {
            m_slots[slotIndex].fenceValue = fenceValue;
            m_slots[slotIndex].state = SlotState::GpuInFlight;
        } else {
            m_slots[slotIndex].state = SlotState::Free;
        }
    }
}

void DX12VideoRecorder::CancelPendingSlot(int slotIndex) {
    if (slotIndex < 0 || slotIndex >= static_cast<int>(kSlotCount)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_slots[slotIndex].state == SlotState::RecordingCmd) {
        m_slots[slotIndex].state = SlotState::Free;
        m_slots[slotIndex].fenceValue = 0;
    }
}

void DX12VideoRecorder::Stop(DX12FenceManager* fenceManager, bool playAudioCue) {
    if (!m_active.load(std::memory_order_acquire) && !m_encoderThread.joinable()) {
        return;
    }

    // Optionally drain any last GPU-in-flight readback slot before closing
    if (fenceManager) {
        uint64_t maxFence = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (size_t i = 0; i < kSlotCount; ++i) {
                if (m_slots[i].state == SlotState::GpuInFlight && m_slots[i].fenceValue > maxFence) {
                    maxFence = m_slots[i].fenceValue;
                }
            }
        }
        if (maxFence != 0) {
            fenceManager->WaitForFenceValue(maxFence);
            PollCompletedCopies(fenceManager);
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopRequested = true;
        m_active.store(false, std::memory_order_release);
    }
    m_cv.notify_all();

    if (m_encoderThread.joinable()) {
        m_encoderThread.join();
    }

    uint64_t encoded = 0;
    uint64_t dropped = 0;
    std::string finalPath;
    double elapsedSec = 0.0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        encoded = m_framesEncoded;
        dropped = m_framesDropped;
        finalPath = m_outputPath;
        elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_startClock).count();
        m_encodeQueue.clear();
        for (size_t i = 0; i < kSlotCount; ++i) {
            m_slots[i].buffer.Reset();
            m_slots[i].state = SlotState::Free;
            m_slots[i].fenceValue = 0;
        }
        m_stopRequested = false;
    }

    const double avgFps = (elapsedSec > 0.05) ? (static_cast<double>(encoded) / elapsedSec) : 0.0;
    LOG_INFO("[VIDEO-CAP] Recording STOPPED -> %s (frames=%llu dropped=%llu duration=%.2fs avgFps=%.1f)",
             ToForwardSlashes(finalPath).c_str(),
             static_cast<unsigned long long>(encoded),
             static_cast<unsigned long long>(dropped),
             elapsedSec, avgFps);
    if (playAudioCue) {
        PlayAudioCueAsync(false);
    }
}

void DX12VideoRecorder::ConvertSlotToBgra(const ReadbackSlot& slot, std::vector<uint8_t>& outBgra) const {
    const uint32_t outW = m_outWidth;
    const uint32_t outH = m_outHeight;
    const uint32_t srcW = m_srcWidth;
    const uint32_t srcH = m_srcHeight;
    outBgra.resize(static_cast<size_t>(outW) * outH * 4u);

    if (!slot.buffer || slot.totalBytes == 0 || srcW == 0 || srcH == 0) {
        return;
    }

    void* mapped = nullptr;
    D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(slot.totalBytes) };
    if (FAILED(slot.buffer->Map(0, &readRange, &mapped)) || !mapped) {
        return;
    }

    const uint8_t* base = static_cast<const uint8_t*>(mapped);
    const UINT rowPitch = slot.footprint.Footprint.RowPitch;
    const DXGI_FORMAT fmt = ResolveCopyableFormat(m_srcFormat);

    // Precompute source X/Y sample pairs for clean 2x2 anti-aliased box downscaling
    std::vector<uint32_t> sx0(outW), sx1(outW);
    for (uint32_t x = 0; x < outW; ++x) {
        const uint32_t a = static_cast<uint32_t>((static_cast<uint64_t>(x) * srcW) / outW);
        const uint32_t b = (std::min)(srcW - 1u, a + ((srcW > outW) ? 1u : 0u));
        sx0[x] = a;
        sx1[x] = b;
    }

    if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        const uint8_t* lut = m_eyeIsLinear ? g_fp16ToSrgb8 : g_fp16ToLinear8;
        for (uint32_t y = 0; y < outH; ++y) {
            const uint32_t sy0 = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / outH);
            const uint32_t sy1 = (std::min)(srcH - 1u, sy0 + ((srcH > outH) ? 1u : 0u));
            const uint16_t* row0 = reinterpret_cast<const uint16_t*>(base + static_cast<size_t>(sy0) * rowPitch);
            const uint16_t* row1 = reinterpret_cast<const uint16_t*>(base + static_cast<size_t>(sy1) * rowPitch);
            uint8_t* dst = outBgra.data() + static_cast<size_t>(y) * outW * 4u;

            for (uint32_t x = 0; x < outW; ++x) {
                const uint32_t i0 = sx0[x] * 4u;
                const uint32_t i1 = sx1[x] * 4u;

                const uint32_t r = static_cast<uint32_t>(lut[row0[i0 + 0]]) + lut[row0[i1 + 0]] +
                                   lut[row1[i0 + 0]] + lut[row1[i1 + 0]];
                const uint32_t g = static_cast<uint32_t>(lut[row0[i0 + 1]]) + lut[row0[i1 + 1]] +
                                   lut[row1[i0 + 1]] + lut[row1[i1 + 1]];
                const uint32_t b = static_cast<uint32_t>(lut[row0[i0 + 2]]) + lut[row0[i1 + 2]] +
                                   lut[row1[i0 + 2]] + lut[row1[i1 + 2]];

                dst[x * 4u + 0u] = static_cast<uint8_t>((b + 2u) >> 2);
                dst[x * 4u + 1u] = static_cast<uint8_t>((g + 2u) >> 2);
                dst[x * 4u + 2u] = static_cast<uint8_t>((r + 2u) >> 2);
                dst[x * 4u + 3u] = 255u;
            }
        }
    } else if (fmt == DXGI_FORMAT_R8G8B8A8_UNORM || fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
               fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        const bool isBgra = (fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        const bool applySrgb = m_eyeIsLinear &&
                               (fmt != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && fmt != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        uint8_t u8Lut[256];
        for (uint32_t i = 0; i < 256u; ++i) {
            u8Lut[i] = applySrgb ? FloatToByte(LinearToSrgb(static_cast<float>(i) / 255.0f))
                                 : static_cast<uint8_t>(i);
        }
        const uint32_t rOff = isBgra ? 2u : 0u;
        const uint32_t bOff = isBgra ? 0u : 2u;
        for (uint32_t y = 0; y < outH; ++y) {
            const uint32_t sy0 = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / outH);
            const uint32_t sy1 = (std::min)(srcH - 1u, sy0 + ((srcH > outH) ? 1u : 0u));
            const uint8_t* row0 = base + static_cast<size_t>(sy0) * rowPitch;
            const uint8_t* row1 = base + static_cast<size_t>(sy1) * rowPitch;
            uint8_t* dst = outBgra.data() + static_cast<size_t>(y) * outW * 4u;

            for (uint32_t x = 0; x < outW; ++x) {
                const uint32_t i0 = sx0[x] * 4u;
                const uint32_t i1 = sx1[x] * 4u;
                const uint32_t r = static_cast<uint32_t>(u8Lut[row0[i0 + rOff]]) + u8Lut[row0[i1 + rOff]] +
                                   u8Lut[row1[i0 + rOff]] + u8Lut[row1[i1 + rOff]];
                const uint32_t g = static_cast<uint32_t>(u8Lut[row0[i0 + 1]]) + u8Lut[row0[i1 + 1]] +
                                   u8Lut[row1[i0 + 1]] + u8Lut[row1[i1 + 1]];
                const uint32_t b = static_cast<uint32_t>(u8Lut[row0[i0 + bOff]]) + u8Lut[row0[i1 + bOff]] +
                                   u8Lut[row1[i0 + bOff]] + u8Lut[row1[i1 + bOff]];
                dst[x * 4u + 0u] = static_cast<uint8_t>((b + 2u) >> 2);
                dst[x * 4u + 1u] = static_cast<uint8_t>((g + 2u) >> 2);
                dst[x * 4u + 2u] = static_cast<uint8_t>((r + 2u) >> 2);
                dst[x * 4u + 3u] = 255u;
            }
        }
    } else if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
        for (uint32_t y = 0; y < outH; ++y) {
            const uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / outH);
            const uint32_t* row = reinterpret_cast<const uint32_t*>(base + static_cast<size_t>(sy) * rowPitch);
            uint8_t* dst = outBgra.data() + static_cast<size_t>(y) * outW * 4u;
            for (uint32_t x = 0; x < outW; ++x) {
                const uint32_t p = row[sx0[x]];
                float r = static_cast<float>(p & 0x3FFu) / 1023.0f;
                float g = static_cast<float>((p >> 10u) & 0x3FFu) / 1023.0f;
                float b = static_cast<float>((p >> 20u) & 0x3FFu) / 1023.0f;
                if (m_eyeIsLinear) {
                    r = LinearToSrgb(r);
                    g = LinearToSrgb(g);
                    b = LinearToSrgb(b);
                }
                dst[x * 4u + 0u] = FloatToByte(b);
                dst[x * 4u + 1u] = FloatToByte(g);
                dst[x * 4u + 2u] = FloatToByte(r);
                dst[x * 4u + 3u] = 255u;
            }
        }
    }

    D3D12_RANGE emptyWrite{ 0, 0 };
    slot.buffer->Unmap(0, &emptyWrite);
}

void DX12VideoRecorder::EncoderThreadMain() {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = (coHr == S_OK || coHr == S_FALSE);
    const HRESULT mfHr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    const bool didInitMf = SUCCEEDED(mfHr);

    std::string outPathCopy;
    uint32_t outW = 0;
    uint32_t outH = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        outPathCopy = m_outputPath;
        outW = m_outWidth;
        outH = m_outHeight;
    }

    if (!didInitMf) {
        LOG_ERROR("[VIDEO-CAP] MFStartup failed (hr=0x%08X).", static_cast<unsigned>(mfHr));
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_encoderInitFailed = true;
        }
        if (didInitCom) CoUninitialize();
        return;
    }

    {
        Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
        DWORD streamIdx = 0;
        HRESULT failHr = S_OK;
        const char* failStage = "";
        const std::wstring widePath = Utf8ToWide(outPathCopy);

        bool writerOk = CreateConfiguredSinkWriter(
            widePath, outW, outH, kTargetFps, kBitrateBps, true, writer, streamIdx, failHr, failStage);
        bool usedHw = writerOk;
        if (!writerOk) {
            LOG_WARN("[VIDEO-CAP] Hardware H.264 MFT init failed (%s hr=0x%08X); falling back to software MFT.",
                     failStage, static_cast<unsigned>(failHr));
            writerOk = CreateConfiguredSinkWriter(
                widePath, outW, outH, kTargetFps, kBitrateBps, false, writer, streamIdx, failHr, failStage);
        }

        if (!writerOk || !writer) {
            LOG_ERROR("[VIDEO-CAP] Failed to initialize Media Foundation MP4 writer (%s hr=0x%08X).",
                      failStage, static_cast<unsigned>(failHr));
            std::lock_guard<std::mutex> lock(m_mutex);
            m_encoderInitFailed = true;
        } else {
            LOG_INFO("[VIDEO-CAP] Media Foundation H.264 encoder ready (mode=%s, %ux%u).",
                     usedHw ? "Hardware-MFT" : "Software-MFT", outW, outH);

            std::vector<uint8_t> bgraScratch;
            bgraScratch.reserve(static_cast<size_t>(outW) * outH * 4u);
            bool hasFirstTs = false;
            int64_t firstTimeUs = 0;
            LONGLONG lastSampleHns = -1;
            const LONGLONG nominalDurHns = 10000000LL / static_cast<LONGLONG>(kTargetFps);

            while (true) {
                int slotIdx = -1;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_cv.wait(lock, [&]() { return !m_encodeQueue.empty() || m_stopRequested; });
                    if (m_encodeQueue.empty()) {
                        if (m_stopRequested) break;
                        continue;
                    }
                    slotIdx = m_encodeQueue.front();
                    m_encodeQueue.pop_front();
                    m_slots[slotIdx].state = SlotState::Encoding;
                }

                const int64_t capUs = m_slots[slotIdx].captureTimeUs;
                ConvertSlotToBgra(m_slots[slotIdx], bgraScratch);

                if (!hasFirstTs) {
                    firstTimeUs = capUs;
                    hasFirstTs = true;
                }
                LONGLONG sampleTimeHns = (std::max)(0LL, static_cast<LONGLONG>(capUs - firstTimeUs) * 10LL);
                if (lastSampleHns >= 0 && sampleTimeHns <= lastSampleHns) {
                    sampleTimeHns = lastSampleHns + 100000LL; // >= 10 ms monotonic step
                }
                const LONGLONG durHns = (lastSampleHns >= 0)
                    ? (std::min)(2000000LL, (std::max)(100000LL, sampleTimeHns - lastSampleHns))
                    : nominalDurHns;
                lastSampleHns = sampleTimeHns;

                const bool wrote = WriteBgraFrameToSinkWriter(
                    writer.Get(), streamIdx, bgraScratch.data(), outW, outH, sampleTimeHns, durHns);

                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_slots[slotIdx].state = SlotState::Free;
                    m_slots[slotIdx].fenceValue = 0;
                    if (wrote) {
                        ++m_framesEncoded;
                    } else {
                        ++m_framesDropped;
                    }
                }
            }

            if (m_framesEncoded > 0) {
                const HRESULT finHr = writer->Finalize();
                if (FAILED(finHr)) {
                    LOG_WARN("[VIDEO-CAP] IMFSinkWriter::Finalize returned hr=0x%08X.", static_cast<unsigned>(finHr));
                }
            }
        }
    }

    MFShutdown();
    if (didInitCom) {
        CoUninitialize();
    }
}

} // namespace vrinject
