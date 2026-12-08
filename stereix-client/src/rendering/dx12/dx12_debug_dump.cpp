#include "rendering/dx12/dx12_debug_dump.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include "core/logger.h"

#include <wincodec.h>
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <vector>

namespace vrinject {

namespace {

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

bool WriteBgraPngWic(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& bgra) {
    if (width == 0 || height == 0 || bgra.size() < static_cast<size_t>(width) * height * 4u) {
        return false;
    }
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInitCom = (coHr == S_OK || coHr == S_FALSE);

    bool ok = false;
    HRESULT failHr = S_OK;
    const char* failStage = "";
    {
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        Microsoft::WRL::ComPtr<IWICStream> stream;
        Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;

        if (FAILED(failHr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            failStage = "CoCreateInstance";
        } else if (FAILED(failHr = factory->CreateStream(&stream))) {
            failStage = "CreateStream";
        } else if (FAILED(failHr = stream->InitializeFromFilename(Utf8ToWide(path).c_str(), GENERIC_WRITE))) {
            failStage = "InitializeFromFilename";
        } else if (FAILED(failHr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) {
            failStage = "CreateEncoder";
        } else if (FAILED(failHr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
            failStage = "EncoderInit";
        } else if (FAILED(failHr = encoder->CreateNewFrame(&frame, nullptr))) {
            failStage = "CreateNewFrame";
        } else if (FAILED(failHr = frame->Initialize(nullptr))) {
            failStage = "FrameInit";
        } else if (FAILED(failHr = frame->SetSize(width, height))) {
            failStage = "SetSize";
        } else if (FAILED(failHr = frame->SetPixelFormat(&fmt))) {
            failStage = "SetPixelFormat";
        } else if (FAILED(failHr = frame->WritePixels(height, width * 4u, static_cast<UINT>(bgra.size()),
                                                       const_cast<BYTE*>(bgra.data())))) {
            failStage = "WritePixels";
        } else if (FAILED(failHr = frame->Commit())) {
            failStage = "FrameCommit";
        } else if (FAILED(failHr = encoder->Commit())) {
            failStage = "EncoderCommit";
        } else {
            ok = true;
        }
    }

    if (!ok) {
        LOG_WARN("[DEBUG-DUMP] WriteBgraPngWic failed (%s hr=0x%08X) path=%s",
                 failStage, static_cast<unsigned>(failHr), ToForwardSlashes(path).c_str());
    }

    if (didInitCom) {
        CoUninitialize();
    }
    return ok;
}

bool DecodeColorPlaneToBgra(
    const DX12DebugDumpCapture::PlaneReadback& plane,
    bool inputIsLinear,
    std::vector<uint8_t>& outBgra)
{
    if (!plane.valid || !plane.buffer || plane.width == 0 || plane.height == 0) {
        return false;
    }
    void* mapped = nullptr;
    D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(plane.totalBytes) };
    HRESULT mapHr = plane.buffer->Map(0, &readRange, &mapped);
    if (FAILED(mapHr) || !mapped) {
        LOG_WARN("[DEBUG-DUMP] Map failed hr=0x%08X bytes=%llu fmt=%d",
                 static_cast<unsigned>(mapHr), static_cast<unsigned long long>(plane.totalBytes),
                 static_cast<int>(plane.originalFormat));
        return false;
    }

    outBgra.resize(static_cast<size_t>(plane.width) * plane.height * 4u);
    const auto* srcBytes = static_cast<const uint8_t*>(mapped);
    const UINT rowPitch = plane.footprint.Footprint.RowPitch;
    const DXGI_FORMAT fmt = plane.originalFormat;

    for (uint32_t y = 0; y < plane.height; ++y) {
        const uint8_t* srcRow = srcBytes + static_cast<size_t>(y) * rowPitch;
        uint8_t* dstRow = outBgra.data() + static_cast<size_t>(y) * plane.width * 4u;

        if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT || fmt == DXGI_FORMAT_R16G16B16A16_TYPELESS) {
            const auto* px = reinterpret_cast<const uint16_t*>(srcRow);
            for (uint32_t x = 0; x < plane.width; ++x) {
                float r = HalfToFloat(px[x * 4 + 0]);
                float g = HalfToFloat(px[x * 4 + 1]);
                float b = HalfToFloat(px[x * 4 + 2]);
                if (inputIsLinear) {
                    r = LinearToSrgb(r);
                    g = LinearToSrgb(g);
                    b = LinearToSrgb(b);
                }
                dstRow[x * 4 + 0] = FloatToByte(b);
                dstRow[x * 4 + 1] = FloatToByte(g);
                dstRow[x * 4 + 2] = FloatToByte(r);
                dstRow[x * 4 + 3] = 255;
            }
        } else if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM || fmt == DXGI_FORMAT_R10G10B10A2_TYPELESS) {
            const auto* px = reinterpret_cast<const uint32_t*>(srcRow);
            for (uint32_t x = 0; x < plane.width; ++x) {
                const uint32_t v = px[x];
                float r = static_cast<float>(v & 0x3FFu) / 1023.0f;
                float g = static_cast<float>((v >> 10u) & 0x3FFu) / 1023.0f;
                float b = static_cast<float>((v >> 20u) & 0x3FFu) / 1023.0f;
                if (inputIsLinear) {
                    r = LinearToSrgb(r);
                    g = LinearToSrgb(g);
                    b = LinearToSrgb(b);
                }
                dstRow[x * 4 + 0] = FloatToByte(b);
                dstRow[x * 4 + 1] = FloatToByte(g);
                dstRow[x * 4 + 2] = FloatToByte(r);
                dstRow[x * 4 + 3] = 255;
            }
        } else if (fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                   fmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) {
            for (uint32_t x = 0; x < plane.width; ++x) {
                float b = srcRow[x * 4 + 0] / 255.0f;
                float g = srcRow[x * 4 + 1] / 255.0f;
                float r = srcRow[x * 4 + 2] / 255.0f;
                if (inputIsLinear && fmt != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
                    r = LinearToSrgb(r);
                    g = LinearToSrgb(g);
                    b = LinearToSrgb(b);
                }
                dstRow[x * 4 + 0] = FloatToByte(b);
                dstRow[x * 4 + 1] = FloatToByte(g);
                dstRow[x * 4 + 2] = FloatToByte(r);
                dstRow[x * 4 + 3] = 255;
            }
        } else {
            // R8G8B8A8_UNORM / _SRGB / _TYPELESS fallback
            for (uint32_t x = 0; x < plane.width; ++x) {
                float r = srcRow[x * 4 + 0] / 255.0f;
                float g = srcRow[x * 4 + 1] / 255.0f;
                float b = srcRow[x * 4 + 2] / 255.0f;
                if (inputIsLinear && fmt != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
                    r = LinearToSrgb(r);
                    g = LinearToSrgb(g);
                    b = LinearToSrgb(b);
                }
                dstRow[x * 4 + 0] = FloatToByte(b);
                dstRow[x * 4 + 1] = FloatToByte(g);
                dstRow[x * 4 + 2] = FloatToByte(r);
                dstRow[x * 4 + 3] = 255;
            }
        }
    }

    D3D12_RANGE written{ 0, 0 };
    plane.buffer->Unmap(0, &written);
    return true;
}

bool DecodeDepthPlaneToBgra(
    const DX12DebugDumpCapture::PlaneReadback& plane,
    bool isReversedZ,
    float nearP,
    float farP,
    std::vector<uint8_t>& outBgra)
{
    if (!plane.valid || !plane.buffer || plane.width == 0 || plane.height == 0) {
        return false;
    }
    void* mapped = nullptr;
    D3D12_RANGE readRange{ 0, static_cast<SIZE_T>(plane.totalBytes) };
    HRESULT mapHr = plane.buffer->Map(0, &readRange, &mapped);
    if (FAILED(mapHr) || !mapped) {
        LOG_WARN("[DEBUG-DUMP] Map failed hr=0x%08X bytes=%llu fmt=%d",
                 static_cast<unsigned>(mapHr), static_cast<unsigned long long>(plane.totalBytes),
                 static_cast<int>(plane.originalFormat));
        return false;
    }

    outBgra.resize(static_cast<size_t>(plane.width) * plane.height * 4u);
    const auto* srcBytes = static_cast<const uint8_t*>(mapped);
    const UINT rowPitch = plane.footprint.Footprint.RowPitch;
    const DXGI_FORMAT fpFmt = plane.footprint.Footprint.Format;

    const float n = (nearP > 0.01f) ? nearP : 0.1f;
    const float f = (farP > n + 1.0f) ? farP : 1000.0f;
    const float invLogRange = 1.0f / std::log(f / n);

    for (uint32_t y = 0; y < plane.height; ++y) {
        const uint8_t* srcRow = srcBytes + static_cast<size_t>(y) * rowPitch;
        uint8_t* dstRow = outBgra.data() + static_cast<size_t>(y) * plane.width * 4u;
        for (uint32_t x = 0; x < plane.width; ++x) {
            float d = 0.0f;
            if (fpFmt == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS ||
                fpFmt == DXGI_FORMAT_R32G8X24_TYPELESS ||
                fpFmt == DXGI_FORMAT_D32_FLOAT_S8X24_UINT) {
                std::memcpy(&d, srcRow + static_cast<size_t>(x) * 8u, sizeof(float));
            } else if (fpFmt == DXGI_FORMAT_R32_FLOAT ||
                       fpFmt == DXGI_FORMAT_R32_TYPELESS ||
                       fpFmt == DXGI_FORMAT_D32_FLOAT) {
                std::memcpy(&d, srcRow + static_cast<size_t>(x) * 4u, sizeof(float));
            } else if (fpFmt == DXGI_FORMAT_R24_UNORM_X8_TYPELESS ||
                       fpFmt == DXGI_FORMAT_R24G8_TYPELESS ||
                       fpFmt == DXGI_FORMAT_D24_UNORM_S8_UINT) {
                uint32_t u = 0;
                std::memcpy(&u, srcRow + static_cast<size_t>(x) * 4u, sizeof(uint32_t));
                d = static_cast<float>(u & 0x00FFFFFFu) / 16777215.0f;
            } else if (fpFmt == DXGI_FORMAT_R16_UNORM ||
                       fpFmt == DXGI_FORMAT_R16_TYPELESS ||
                       fpFmt == DXGI_FORMAT_D16_UNORM) {
                uint16_t u = 0;
                std::memcpy(&u, srcRow + static_cast<size_t>(x) * 2u, sizeof(uint16_t));
                d = static_cast<float>(u) / 65535.0f;
            }

            const float denom = isReversedZ
                ? (std::max)(d * (f - n) + n, 0.0001f)
                : (std::max)(f - d * (f - n), 0.0001f);
            const float z = (std::min)(f, (std::max)(n, (n * f) / denom));
            const float normLog = (std::min)(1.0f, (std::max)(0.0f, std::log(z / n) * invLogRange));
            // Near = bright white (255), Far/Sky = black (0) for clear edge inspection
            const uint8_t v = FloatToByte(1.0f - normLog);
            dstRow[x * 4 + 0] = v;
            dstRow[x * 4 + 1] = v;
            dstRow[x * 4 + 2] = v;
            dstRow[x * 4 + 3] = 255;
        }
    }

    D3D12_RANGE written{ 0, 0 };
    plane.buffer->Unmap(0, &written);
    return true;
}

bool WriteCenterCrop512Png(
    const std::string& path,
    uint32_t srcW,
    uint32_t srcH,
    const std::vector<uint8_t>& srcBgra,
    uint32_t& outCropW,
    uint32_t& outCropH)
{
    if (srcW == 0 || srcH == 0 || srcBgra.size() < static_cast<size_t>(srcW) * srcH * 4u) {
        return false;
    }
    const uint32_t cropW = (std::min)(512u, srcW);
    const uint32_t cropH = (std::min)(512u, srcH);
    const uint32_t startX = (srcW - cropW) / 2u;
    const uint32_t startY = (srcH - cropH) / 2u;

    std::vector<uint8_t> crop(static_cast<size_t>(cropW) * cropH * 4u);
    for (uint32_t y = 0; y < cropH; ++y) {
        const uint8_t* srcRow = srcBgra.data() + (static_cast<size_t>(startY + y) * srcW + startX) * 4u;
        uint8_t* dstRow = crop.data() + static_cast<size_t>(y) * cropW * 4u;
        std::memcpy(dstRow, srcRow, static_cast<size_t>(cropW) * 4u);
    }
    outCropW = cropW;
    outCropH = cropH;
    return WriteBgraPngWic(path, cropW, cropH, crop);
}

} // namespace

bool DX12DebugDumpCapture::PrepareAndRecordCopy(
    ID3D12Device* device,
    ID3D12GraphicsCommandList* cmdList,
    ID3D12Resource* srcResource,
    PlaneReadback& outPlane)
{
    outPlane = PlaneReadback{};
    if (!device || !cmdList || !srcResource) return false;

    D3D12_RESOURCE_DESC desc{};
    if (!dx12_seh::SafeGetResourceDesc(srcResource, desc)) {
        LOG_WARN("[DEBUG-DUMP] PrepareAndRecordCopy: SafeGetResourceDesc failed for %p", srcResource);
        return false;
    }
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        desc.Width == 0 || desc.Height == 0 || desc.SampleDesc.Count != 1u) {
        LOG_WARN("[DEBUG-DUMP] PrepareAndRecordCopy: unsupported desc dim=%d %llu x %u msaa=%u fmt=%d",
                 static_cast<int>(desc.Dimension), static_cast<unsigned long long>(desc.Width),
                 desc.Height, desc.SampleDesc.Count, static_cast<int>(desc.Format));
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0;
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &numRows, &rowSizeInBytes, &totalBytes);
    if (totalBytes == 0 || footprint.Footprint.RowPitch == 0) {
        LOG_WARN("[DEBUG-DUMP] PrepareAndRecordCopy: GetCopyableFootprints zero (fmt=%d %llu x %u total=%llu pitch=%u)",
                 static_cast<int>(desc.Format), static_cast<unsigned long long>(desc.Width),
                 desc.Height, static_cast<unsigned long long>(totalBytes), footprint.Footprint.RowPitch);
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

    HRESULT rbHr = S_OK;
    if (FAILED(rbHr = device->CreateCommittedResource(
            &rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&outPlane.buffer)))) {
        LOG_WARN("[DEBUG-DUMP] PrepareAndRecordCopy: CreateCommittedResource failed hr=0x%08X bytes=%llu fmt=%d",
                 static_cast<unsigned>(rbHr), static_cast<unsigned long long>(totalBytes), static_cast<int>(desc.Format));
        return false;
    }

    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = srcResource;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0; // Plane 0 (Depth for R32G8X24_TYPELESS)

    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = outPlane.buffer.Get();
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dstLoc.PlacedFootprint = footprint;

    if (!dx12_seh::SafeCopyTextureRegion(cmdList, &dstLoc, 0, 0, 0, &srcLoc, nullptr)) {
        LOG_WARN("[DEBUG-DUMP] PrepareAndRecordCopy: SafeCopyTextureRegion faulted fmt=%d %llu x %u",
                 static_cast<int>(desc.Format), static_cast<unsigned long long>(desc.Width), desc.Height);
        outPlane.buffer.Reset();
        return false;
    }

    outPlane.footprint = footprint;
    outPlane.totalBytes = totalBytes;
    outPlane.originalFormat = desc.Format;
    outPlane.width = static_cast<uint32_t>(desc.Width);
    outPlane.height = desc.Height;
    outPlane.valid = true;
    return true;
}

bool DX12DebugDumpCapture::SaveAllPngs(
    const std::string& dumpDir,
    bool eyesAreLinear,
    bool depthIsReversedZ,
    float nearPlane,
    float farPlane)
{
    if (!EnsureDirectoryTree(dumpDir)) {
        LOG_WARN("[DEBUG-DUMP] Failed to create dump directory: %s", ToForwardSlashes(dumpDir).c_str());
        return false;
    }

    std::time_t now = std::time(nullptr);
    std::tm tmNow{};
    localtime_s(&tmNow, &now);
    char tsBuf[32]{};
    std::snprintf(tsBuf, sizeof(tsBuf), "%04d%02d%02d_%02d%02d%02d",
                  tmNow.tm_year + 1900, tmNow.tm_mon + 1, tmNow.tm_mday,
                  tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);
    const std::string ts(tsBuf);

    LOG_INFO("[DEBUG-DUMP] SaveAllPngs status: left=%d(%ux%u fmt=%d) right=%d(%ux%u fmt=%d) color=%d(%ux%u fmt=%d) depth=%d(%ux%u fmt=%d) linearEyes=%d",
             leftEye.valid ? 1 : 0, leftEye.width, leftEye.height, static_cast<int>(leftEye.originalFormat),
             rightEye.valid ? 1 : 0, rightEye.width, rightEye.height, static_cast<int>(rightEye.originalFormat),
             gameColor.valid ? 1 : 0, gameColor.width, gameColor.height, static_cast<int>(gameColor.originalFormat),
             gameDepth.valid ? 1 : 0, gameDepth.width, gameDepth.height, static_cast<int>(gameDepth.originalFormat),
             eyesAreLinear ? 1 : 0);

    bool anySaved = false;
    std::vector<uint8_t> bgra;

    if (leftEye.valid && DecodeColorPlaneToBgra(leftEye, eyesAreLinear, bgra)) {
        const std::string p = dumpDir + "\\left_eye_" + ts + ".png";
        if (WriteBgraPngWic(p, leftEye.width, leftEye.height, bgra)) {
            anySaved = true;
            LOG_INFO("[DEBUG-DUMP] Saved left_eye (%ux%u fmt=%d linear=%d): %s",
                     leftEye.width, leftEye.height, static_cast<int>(leftEye.originalFormat),
                     eyesAreLinear ? 1 : 0, ToForwardSlashes(p).c_str());
        }
        uint32_t cw = 0, ch = 0;
        const std::string pc = dumpDir + "\\left_eye_crop512_" + ts + ".png";
        if (WriteCenterCrop512Png(pc, leftEye.width, leftEye.height, bgra, cw, ch)) {
            LOG_INFO("[DEBUG-DUMP] Saved left_eye_crop512 (%ux%u 1:1 center): %s",
                     cw, ch, ToForwardSlashes(pc).c_str());
        }
    }

    if (rightEye.valid && DecodeColorPlaneToBgra(rightEye, eyesAreLinear, bgra)) {
        const std::string p = dumpDir + "\\right_eye_" + ts + ".png";
        if (WriteBgraPngWic(p, rightEye.width, rightEye.height, bgra)) {
            anySaved = true;
            LOG_INFO("[DEBUG-DUMP] Saved right_eye (%ux%u fmt=%d linear=%d): %s",
                     rightEye.width, rightEye.height, static_cast<int>(rightEye.originalFormat),
                     eyesAreLinear ? 1 : 0, ToForwardSlashes(p).c_str());
        }
    }

    if (gameColor.valid) {
        const bool colorIsLinear = (gameColor.originalFormat == DXGI_FORMAT_R16G16B16A16_FLOAT);
        if (DecodeColorPlaneToBgra(gameColor, colorIsLinear, bgra)) {
            const std::string p = dumpDir + "\\game_color_" + ts + ".png";
            if (WriteBgraPngWic(p, gameColor.width, gameColor.height, bgra)) {
                anySaved = true;
                LOG_INFO("[DEBUG-DUMP] Saved game_color (%ux%u fmt=%d): %s",
                         gameColor.width, gameColor.height, static_cast<int>(gameColor.originalFormat),
                         ToForwardSlashes(p).c_str());
            }
            uint32_t cw = 0, ch = 0;
            const std::string pc = dumpDir + "\\game_color_crop512_" + ts + ".png";
            if (WriteCenterCrop512Png(pc, gameColor.width, gameColor.height, bgra, cw, ch)) {
                LOG_INFO("[DEBUG-DUMP] Saved game_color_crop512 (%ux%u 1:1 center): %s",
                         cw, ch, ToForwardSlashes(pc).c_str());
            }
        }
    }

    if (gameDepth.valid && DecodeDepthPlaneToBgra(gameDepth, depthIsReversedZ, nearPlane, farPlane, bgra)) {
        const std::string p = dumpDir + "\\depth_vis_" + ts + ".png";
        if (WriteBgraPngWic(p, gameDepth.width, gameDepth.height, bgra)) {
            anySaved = true;
            LOG_INFO("[DEBUG-DUMP] Saved depth_vis (%ux%u fmt=%d revZ=%d): %s",
                     gameDepth.width, gameDepth.height, static_cast<int>(gameDepth.originalFormat),
                     depthIsReversedZ ? 1 : 0, ToForwardSlashes(p).c_str());
        }
    }

    // Immediately release temporary system-RAM readback buffers
    leftEye.buffer.Reset();
    rightEye.buffer.Reset();
    gameColor.buffer.Reset();
    gameDepth.buffer.Reset();
    return anySaved;
}

} // namespace vrinject
