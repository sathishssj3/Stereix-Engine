#include "rendering/dx12/dx12_ui_surface_tracker.h"
#include "rendering/dx12/dx12_command_state_tracker.h"
#include "rendering/dx12/dx12_seh_helpers.h"
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace vrinject {
namespace {

thread_local bool t_inInternalUiRtvCreate = false;

int GetRgba8FormatFamily(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return 1;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return 2;
        default:
            return 0;
    }
}

DXGI_FORMAT ResolveConcreteUiFormat(DXGI_FORMAT resFmt, DXGI_FORMAT rtvFmt) {
    const int resFam = GetRgba8FormatFamily(resFmt);
    if (resFam == 0) return DXGI_FORMAT_UNKNOWN;
    // In D3D12, concrete (non-typeless) textures must use their exact resource format for RTVs.
    // Only TYPELESS textures can be viewed as UNORM or UNORM_SRGB via rtvFmt.
    const bool resIsTypeless =
        (resFmt == DXGI_FORMAT_R8G8B8A8_TYPELESS || resFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS);
    if (!resIsTypeless) {
        return resFmt;
    }
    if (GetRgba8FormatFamily(rtvFmt) == resFam &&
        rtvFmt != DXGI_FORMAT_R8G8B8A8_TYPELESS &&
        rtvFmt != DXGI_FORMAT_B8G8R8A8_TYPELESS) {
        return rtvFmt;
    }
    return (resFmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
}

bool IsUiCandidateFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_UNORM:
            return true;
        default:
            return false;
    }
}

bool IsStrictRgba8UiFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return true;
        default:
            return false;
    }
}

bool IsDisplaySdrSceneFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return true;
        default:
            return false;
    }
}

bool SafeQueryTextureDesc(ID3D12Resource* res, D3D12_RESOURCE_DESC& outDesc) {
    if (!res) return false;
    __try {
        outDesc = res->GetDesc();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct RtvRecord {
    ID3D12Resource* resource = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool shaderReadable = false;
};

struct FrameUiActivity {
    uint32_t width = 0;
    uint32_t height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool shaderReadable = false;
    uint32_t depthlessBinds = 0;
    uint32_t transparentClears = 0;
    uint32_t lastBindOrder = 0;
};

class UiSurfaceState {
public:
    void RegisterRtv(
        ID3D12Device* ownerDevice,
        D3D12_CPU_DESCRIPTOR_HANDLE destHandle,
        ID3D12Resource* resource,
        const D3D12_RENDER_TARGET_VIEW_DESC* pDesc)
    {
        if (t_inInternalUiRtvCreate) return;
        if (!resource || destHandle.ptr == 0) return;

        D3D12_RESOURCE_DESC desc{};
        if (!SafeQueryTextureDesc(resource, desc)) return;

        // Filter upfront to 2D single-sample non-array RT surfaces >= 640x360 (CyberpunkVR hud_rt_signature)
        const bool eligible =
            desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
            desc.SampleDesc.Count == 1 &&
            desc.DepthOrArraySize == 1 &&
            desc.Width >= 640u && desc.Height >= 360u &&
            (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0 &&
            IsUiCandidateFormat(desc.Format);

        std::lock_guard<std::mutex> lock(m_mutex);
        if (ownerDevice != nullptr) {
            if (m_ownerDevice != nullptr && m_ownerDevice != ownerDevice) {
                ClearLocked();
            }
            m_ownerDevice = ownerDevice;
        }

        if (!eligible) {
            m_rtvMap.erase(destHandle.ptr);
            return;
        }

        RtvRecord rec{};
        rec.resource = resource;
        rec.width = static_cast<uint32_t>(desc.Width);
        rec.height = static_cast<uint32_t>(desc.Height);
        rec.format = (pDesc && pDesc->Format != DXGI_FORMAT_UNKNOWN) ? pDesc->Format : desc.Format;
        rec.shaderReadable = ((desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) == 0);

        if (m_rtvMap.size() >= kMaxRtvDescriptors && m_rtvMap.find(destHandle.ptr) == m_rtvMap.end()) {
            m_rtvMap.clear();
        }
        m_rtvMap[destHandle.ptr] = rec;
        ++m_registerCalls;
    }

    void CopyRtv(D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_rtvMap.find(src.ptr);
        if (it != m_rtvMap.end()) {
            m_rtvMap[dst.ptr] = it->second;
        } else {
            m_rtvMap.erase(dst.ptr);
        }
    }

    void OnClearRtv(D3D12_CPU_DESCRIPTOR_HANDLE h, const float colorRgba[4]) {
        if (!colorRgba || h.ptr == 0) return;
        if (colorRgba[3] > 0.01f) return; // Only track transparent-alpha clears

        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_rtvMap.find(h.ptr);
        if (it == m_rtvMap.end()) return;

        auto& act = TouchActivityLocked(it->second);
        ++act.transparentClears;
        ++m_transparentClearsTotal;
    }

    void OnDepthlessBind(
        UINT numRtvs,
        const D3D12_CPU_DESCRIPTOR_HANDLE* rtvHandles,
        bool singleHandleToRange,
        SIZE_T rtvIncrement)
    {
        if (numRtvs == 0 || !rtvHandles) return;
        const UINT count = (std::min)(numRtvs, 4u);

        std::lock_guard<std::mutex> lock(m_mutex);
        for (UINT i = 0; i < count; ++i) {
            D3D12_CPU_DESCRIPTOR_HANDLE h = singleHandleToRange
                ? D3D12_CPU_DESCRIPTOR_HANDLE{ rtvHandles[0].ptr + static_cast<SIZE_T>(i) * rtvIncrement }
                : rtvHandles[i];
            if (h.ptr == 0) continue;
            auto it = m_rtvMap.find(h.ptr);
            if (it == m_rtvMap.end()) continue;

            auto& act = TouchActivityLocked(it->second);
            ++act.depthlessBinds;
            act.lastBindOrder = ++m_frameBindOrder;
            ++m_depthlessBindsTotal;
        }
    }

    void OnRenderPassTarget(D3D12_CPU_DESCRIPTOR_HANDLE h, bool hasDepth, bool clearedTransparent) {
        if (h.ptr == 0) return;
        if (hasDepth && !clearedTransparent) return;

        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_rtvMap.find(h.ptr);
        if (it == m_rtvMap.end()) return;

        auto& act = TouchActivityLocked(it->second);
        if (clearedTransparent) {
            ++act.transparentClears;
            ++m_transparentClearsTotal;
        }
        if (!hasDepth) {
            ++act.depthlessBinds;
            act.lastBindOrder = ++m_frameBindOrder;
            ++m_depthlessBindsTotal;
        }
    }

    bool ConsumeFrame(
        ID3D12Resource* currentBackBuffer,
        uint32_t swapW,
        uint32_t swapH,
        DX12UiSurfaceCandidate& outBest,
        DX12UiSurfaceStats& outStats)
    {
        outBest = {};
        outStats = {};

        std::unordered_map<ID3D12Resource*, FrameUiActivity> frameSnapshot;
        std::unordered_set<ID3D12Resource*> knownBackBuffers;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (currentBackBuffer) {
                if (m_knownBackBuffers.size() > 16) m_knownBackBuffers.clear();
                m_knownBackBuffers.insert(currentBackBuffer);
            }
            knownBackBuffers = m_knownBackBuffers;
            frameSnapshot.swap(m_frameActivity);
            m_frameBindOrder = 0;

            outStats.rtvRegisterCalls = m_registerCalls;
            outStats.rtvTrackedCount = m_rtvMap.size();
            outStats.transparentClearsTotal = m_transparentClearsTotal;
            outStats.depthlessBindsTotal = m_depthlessBindsTotal;
        }

        struct Scored {
            DX12UiSurfaceCandidate cand{};
            int score = 0;
            DX12TrackedStateStatus barrierStatus = DX12TrackedStateStatus::NotTracked;
            D3D12_RESOURCE_STATES barrierState = D3D12_RESOURCE_STATE_COMMON;
        };

        std::vector<Scored> ranked;
        ranked.reserve(frameSnapshot.size());

        const float swapAspect = (swapW > 0 && swapH > 0)
            ? (static_cast<float>(swapW) / static_cast<float>(swapH))
            : (16.0f / 9.0f);

        for (const auto& kv : frameSnapshot) {
            ID3D12Resource* res = kv.first;
            const FrameUiActivity& act = kv.second;
            if (!res || knownBackBuffers.count(res) > 0) continue;

            // Validate resource is still alive
            D3D12_RESOURCE_DESC liveDesc{};
            if (!SafeQueryTextureDesc(res, liveDesc) ||
                liveDesc.Width != act.width || liveDesc.Height != act.height) {
                continue;
            }

            D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COMMON;
            const DX12TrackedStateStatus bs = DX12BarrierBridge::QueryTrackedResourceState(res, 0, st);

            const float candAspect = static_cast<float>(act.width) / static_cast<float>(act.height);
            const bool aspectMatched = std::fabs(candAspect - swapAspect) / swapAspect <= 0.15f;
            const bool exactSwapRes = (swapW > 0 && swapH > 0 && act.width == swapW && act.height == swapH);
            const bool rgba8 = IsStrictRgba8UiFormat(act.format);

            int score = 0;
            if (act.transparentClears > 0) score += 100;
            if (act.depthlessBinds > 0) score += 50;
            // Real multi-pass HUD/Menu UI RTs (e.g. RE Engine 1280x720/f29 with dBnd=2..22) bind
            // repeatedly per frame, whereas auxiliary/overlay RTs (e.g. 1920x1080/f87 with dBnd=1)
            // bind at most once and must never hijack the primary UI RT slot.
            if (act.depthlessBinds >= 2) score += 30;
            if (act.depthlessBinds >= 4) score += 10;
            if (rgba8) score += 40;
            if (act.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                act.format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                act.format == DXGI_FORMAT_R8G8B8A8_TYPELESS) {
                score += 5;
            }
            if (exactSwapRes) score += 22;
            else if (aspectMatched) score += 15;
            if (bs == DX12TrackedStateStatus::Known) score += 20;
            if (act.shaderReadable) score += 10;

            Scored s{};
            s.cand.resource = res;
            s.cand.width = act.width;
            s.cand.height = act.height;
            s.cand.format = act.format;
            s.cand.depthlessBinds = act.depthlessBinds;
            s.cand.transparentClears = act.transparentClears;
            s.cand.lastBindOrder = act.lastBindOrder;
            // Accept both swapchain-native (e.g. 1920x1080) and aspect-matched dedicated UI RTs (e.g. RE Engine 1280x720 f29)
            s.cand.isSwapchainSizedRgba8 = ((exactSwapRes || (aspectMatched && act.width >= 960u && act.height >= 540u)) &&
                                            rgba8 && act.shaderReadable && bs == DX12TrackedStateStatus::Known);
            s.score = score;
            s.barrierStatus = bs;
            s.barrierState = st;
            ranked.push_back(s);
        }

        outStats.activeFrameCandidates = ranked.size();
        std::sort(ranked.begin(), ranked.end(), [](const Scored& a, const Scored& b) {
            if (a.score != b.score) return a.score > b.score;
            return a.cand.lastBindOrder > b.cand.lastBindOrder;
        });

        // Build compact top-3 diagnostic summary
        const size_t showN = (std::min)(ranked.size(), static_cast<size_t>(3));
        for (size_t i = 0; i < showN; ++i) {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%ux%u/f%d/aClr%u/dBnd%u/ord%u/%s(0x%X)",
                          ranked[i].cand.width, ranked[i].cand.height,
                          static_cast<int>(ranked[i].cand.format),
                          ranked[i].cand.transparentClears,
                          ranked[i].cand.depthlessBinds,
                          ranked[i].cand.lastBindOrder,
                          DX12BarrierBridge::StatusName(ranked[i].barrierStatus),
                          static_cast<unsigned>(ranked[i].barrierState));
            if (!outStats.topCandidatesSummary.empty()) outStats.topCandidatesSummary += ", ";
            outStats.topCandidatesSummary += buf;
        }

        // Strict promotion gate (CyberpunkVR hud_rt_signature):
        // ONLY promote to OpenXR HUD Quad when a swapchain-aspect RGBA8/BGRA8 RT was cleared
        // to transparent alpha (0.0), bound depthless this frame, is shader-readable, and has Known barrier state!
        for (const auto& s : ranked) {
            if (s.cand.isSwapchainSizedRgba8 && s.cand.transparentClears > 0 && s.cand.depthlessBinds > 0) {
                outBest = s.cand;

                // Companion pre-UI 3D scene discovery:
                // Find the final display-ready SDR UNORM scene RT rendered strictly BEFORE the UI RT
                // (opaque clear, depthless tonemap/post pass, Known barrier, aspect-matched display res).
                // Supports DLSS/FSR/render-scale titles where the 3D scene renders at e.g. 1280x720/f24
                // while UI renders at native 1920x1080/f87 (preferring exact resolution match when available).
                int bestPreUiScore = -1;
                uint32_t bestPreUiOrder = 0;
                for (const auto& pre : ranked) {
                    if (pre.cand.resource == nullptr || pre.cand.resource == outBest.resource) continue;
                    if (pre.barrierStatus != DX12TrackedStateStatus::Known) continue;
                    if (pre.cand.transparentClears > 0 || pre.cand.depthlessBinds == 0) continue;
                    if (pre.cand.lastBindOrder == 0 || pre.cand.lastBindOrder >= outBest.lastBindOrder) continue;
                    if (!IsDisplaySdrSceneFormat(pre.cand.format)) continue;
                    const bool exactMatch =
                        (pre.cand.width == outBest.width && pre.cand.height == outBest.height) ||
                        (swapW > 0 && swapH > 0 && pre.cand.width == swapW && pre.cand.height == swapH);
                    const float preAspect = (pre.cand.height > 0)
                        ? (static_cast<float>(pre.cand.width) / static_cast<float>(pre.cand.height))
                        : 0.0f;
                    const bool scaledAspectMatch =
                        (pre.cand.width >= 960u && pre.cand.height >= 540u &&
                         std::fabs(preAspect - swapAspect) / swapAspect <= 0.15f);
                    if (!exactMatch && !scaledAspectMatch) continue;
                    const int preScore = exactMatch ? 2 : 1;
                    if (preScore > bestPreUiScore ||
                        (preScore == bestPreUiScore && pre.cand.lastBindOrder >= bestPreUiOrder)) {
                        bestPreUiScore = preScore;
                        bestPreUiOrder = pre.cand.lastBindOrder;
                        outBest.preUiSceneResource = pre.cand.resource;
                        outBest.preUiSceneWidth = pre.cand.width;
                        outBest.preUiSceneHeight = pre.cand.height;
                        outBest.preUiSceneFormat = pre.cand.format;
                    }
                }
                return true;
            }
        }
        return false;
    }

    void ConfigureMidFrameUiCapture(
        ID3D12Device* device,
        ID3D12Resource* activeUiResource,
        DXGI_FORMAT rtvFormat,
        bool enableSnapshot,
        bool suppressGameComposite)
    {
        std::lock_guard<std::mutex> capLock(m_captureMutex);
        if (!enableSnapshot || !device || !activeUiResource) {
            m_captureActive.store(false, std::memory_order_release);
            m_suppressGameComposite = false;
            return;
        }
        if (m_captureDevice != nullptr && m_captureDevice != device) {
            ReleaseOwnedGpuResourcesLocked();
        }
        m_captureDevice = device;
        m_captureRtvFormat = rtvFormat;
        m_suppressGameComposite = suppressGameComposite;

        // Track up to 4 recent UI resource pointers matching the same (w,h,fmt) so pooled/double-buffered
        // UI RTs are always matched cleanly without resetting on alternate frames.
        D3D12_RESOURCE_DESC desc{};
        if (SafeQueryTextureDesc(activeUiResource, desc)) {
            if (desc.Width != m_activeUiWidth || desc.Height != m_activeUiHeight || desc.Format != m_activeUiResFormat) {
                for (auto& slot : m_activeUiTargets) {
                    slot.store(nullptr, std::memory_order_release);
                }
                m_activeUiWriteIdx = 0;
                m_activeUiWidth = static_cast<uint32_t>(desc.Width);
                m_activeUiHeight = desc.Height;
                m_activeUiResFormat = desc.Format;
                m_expectedRtToSrvHits = 1u;
                m_highRtToSrvHitStreak = 0u;
            }
        }
        bool alreadyTracked = false;
        for (const auto& slot : m_activeUiTargets) {
            if (slot.load(std::memory_order_acquire) == activeUiResource) {
                alreadyTracked = true;
                break;
            }
        }
        if (!alreadyTracked) {
            m_activeUiTargets[m_activeUiWriteIdx % kMaxActiveUiTargets].store(activeUiResource, std::memory_order_release);
            ++m_activeUiWriteIdx;
        }
        m_captureActive.store(true, std::memory_order_release);
    }

    void OnPreResourceBarriers(
        ID3D12GraphicsCommandList* cmdList,
        UINT numBarriers,
        const D3D12_RESOURCE_BARRIER* barriers,
        DX12ResourceBarrierFn origResourceBarrier,
        DX12ClearRenderTargetViewFn origClearRtv)
    {
        if (!m_captureActive.load(std::memory_order_acquire)) return;
        if (!cmdList || numBarriers == 0 || !barriers || !origResourceBarrier) return;

        ID3D12Resource* matchedUiRes = nullptr;
        for (UINT i = 0; i < numBarriers; ++i) {
            const D3D12_RESOURCE_BARRIER& b = barriers[i];
            if (b.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
            if (b.Flags != D3D12_RESOURCE_BARRIER_FLAG_NONE) continue;
            if (!b.Transition.pResource) continue;
            if (b.Transition.Subresource != 0u &&
                b.Transition.Subresource != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) continue;
            if (b.Transition.StateBefore != D3D12_RESOURCE_STATE_RENDER_TARGET) continue;
            if ((b.Transition.StateAfter &
                 (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) == 0) {
                continue;
            }
            if (MatchesActiveTargetFast(b.Transition.pResource)) {
                matchedUiRes = b.Transition.pResource;
                break;
            }
        }
        if (!matchedUiRes) return;
        D3D12_COMMAND_LIST_TYPE clType = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        if (!dx12_seh::SafeCommandListGetType(cmdList, clType) || clType != D3D12_COMMAND_LIST_TYPE_DIRECT) return;

        std::lock_guard<std::mutex> capLock(m_captureMutex);
        if (!m_captureActive.load(std::memory_order_relaxed) || !m_captureDevice) return;
        if (!MatchesActiveTargetFast(matchedUiRes)) return;

        D3D12_RESOURCE_DESC srcDesc{};
        if (!SafeQueryTextureDesc(matchedUiRes, srcDesc) ||
            srcDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            srcDesc.SampleDesc.Count != 1u ||
            srcDesc.Width < 16u || srcDesc.Height < 16u) {
            return;
        }
        const DXGI_FORMAT snapFmt = ResolveConcreteUiFormat(srcDesc.Format, m_captureRtvFormat);
        if (snapFmt == DXGI_FORMAT_UNKNOWN) return;

        // Ensure owned snapshot texture matches mip-0 dimensions and concrete format (resting state: SRV_BOTH).
        constexpr D3D12_RESOURCE_STATES kSrvBoth =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (!m_snapshotTex ||
            m_snapshotWidth != static_cast<uint32_t>(srcDesc.Width) ||
            m_snapshotHeight != srcDesc.Height ||
            m_snapshotFormat != snapFmt) {
            if (m_snapshotTex) {
                if (m_retiredSnapshots.size() < 8u) {
                    m_retiredSnapshots.push_back(m_snapshotTex);
                }
                m_snapshotTex.Reset();
            }
            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC snapDesc{};
            snapDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            snapDesc.Width = srcDesc.Width;
            snapDesc.Height = srcDesc.Height;
            snapDesc.DepthOrArraySize = 1;
            snapDesc.MipLevels = 1;
            snapDesc.Format = snapFmt;
            snapDesc.SampleDesc.Count = 1;
            snapDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            snapDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
            if (FAILED(m_captureDevice->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &snapDesc, kSrvBoth, nullptr,
                    IID_PPV_ARGS(&m_snapshotTex))) || !m_snapshotTex) {
                m_snapshotTex.Reset();
                m_snapshotWidth = 0;
                m_snapshotHeight = 0;
                m_snapshotFormat = DXGI_FORMAT_UNKNOWN;
                return;
            }
            m_snapshotTex->SetName(L"Stereix_CleanUiSnapshot");
            m_snapshotWidth = static_cast<uint32_t>(srcDesc.Width);
            m_snapshotHeight = srcDesc.Height;
            m_snapshotFormat = snapFmt;
        }

        // 1. Copy mip 0 of game's finished UI RT into our owned snapshot texture
        D3D12_RESOURCE_BARRIER preCopy[2]{};
        preCopy[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        preCopy[0].Transition.pResource = matchedUiRes;
        preCopy[0].Transition.Subresource = 0;
        preCopy[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        preCopy[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;

        preCopy[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        preCopy[1].Transition.pResource = m_snapshotTex.Get();
        preCopy[1].Transition.Subresource = 0;
        preCopy[1].Transition.StateBefore = kSrvBoth;
        preCopy[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        origResourceBarrier(cmdList, 2, preCopy);

        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource = m_snapshotTex.Get();
        dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = 0;

        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource = matchedUiRes;
        srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        srcLoc.SubresourceIndex = 0;
        cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

        D3D12_RESOURCE_BARRIER postCopy[2]{};
        postCopy[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        postCopy[0].Transition.pResource = matchedUiRes;
        postCopy[0].Transition.Subresource = 0;
        postCopy[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        postCopy[0].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;

        postCopy[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        postCopy[1].Transition.pResource = m_snapshotTex.Get();
        postCopy[1].Transition.Subresource = 0;
        postCopy[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        postCopy[1].Transition.StateAfter = kSrvBoth;
        origResourceBarrier(cmdList, 2, postCopy);

        m_capturedThisFrame = true;
        const uint32_t hitIdx = ++m_curFrameRtToSrvHits;

        // 2. On the FINAL RT->SRV transition of the frame, clear the game's UI RT to transparent (0,0,0,0)
        //    so the game's own composite pass leaves the full-res 3D backbuffer 100% HUD-free!
        if (m_suppressGameComposite && origClearRtv != nullptr &&
            hitIdx >= m_expectedRtToSrvHits) {
            if (!m_clearRtvHeap) {
                D3D12_DESCRIPTOR_HEAP_DESC hd{};
                hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                hd.NumDescriptors = 1;
                hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
                if (FAILED(m_captureDevice->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_clearRtvHeap)))) {
                    m_clearRtvHeap.Reset();
                }
            }
            if (m_clearRtvHeap) {
                struct ScopedInternalRtv {
                    ScopedInternalRtv() { t_inInternalUiRtvCreate = true; }
                    ~ScopedInternalRtv() { t_inInternalUiRtvCreate = false; }
                } guard;

                D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
                rtvDesc.Format = snapFmt;
                rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                rtvDesc.Texture2D.MipSlice = 0;
                rtvDesc.Texture2D.PlaneSlice = 0;

                const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_clearRtvHeap->GetCPUDescriptorHandleForHeapStart();
                m_captureDevice->CreateRenderTargetView(matchedUiRes, &rtvDesc, rtvHandle);
                static constexpr float kZeroRgba[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                origClearRtv(cmdList, rtvHandle, kZeroRgba, 0, nullptr);
                m_clearedGameUiThisFrame = true;
            }
        }
    }

    bool ConsumeUiSnapshotState(DX12UiSnapshotState& outState) {
        outState = {};
        std::lock_guard<std::mutex> capLock(m_captureMutex);
        if (m_curFrameRtToSrvHits > 0u) {
            if (m_curFrameRtToSrvHits < m_expectedRtToSrvHits) {
                m_expectedRtToSrvHits = (std::max)(1u, m_curFrameRtToSrvHits);
                m_highRtToSrvHitStreak = 0u;
            } else if (m_curFrameRtToSrvHits > m_expectedRtToSrvHits) {
                if (++m_highRtToSrvHitStreak >= 8u) {
                    m_expectedRtToSrvHits = (std::min)(4u, m_curFrameRtToSrvHits);
                    m_highRtToSrvHitStreak = 0u;
                }
            } else {
                m_highRtToSrvHitStreak = 0u;
            }
        }
        outState.snapshotResource = m_snapshotTex.Get();
        outState.format = m_snapshotFormat;
        outState.width = m_snapshotWidth;
        outState.height = m_snapshotHeight;
        outState.capturedThisFrame = m_capturedThisFrame;
        outState.clearedGameUiThisFrame = m_clearedGameUiThisFrame;
        outState.rtToSrvHitsThisFrame = m_curFrameRtToSrvHits;
        outState.rtToSrvTargetCount = m_expectedRtToSrvHits;

        m_capturedThisFrame = false;
        m_clearedGameUiThisFrame = false;
        m_curFrameRtToSrvHits = 0u;
        return (outState.snapshotResource != nullptr && outState.capturedThisFrame);
    }

    void ResetPerFrameCounters() {
        {
            std::lock_guard<std::mutex> capLock(m_captureMutex);
            m_capturedThisFrame = false;
            m_clearedGameUiThisFrame = false;
            m_curFrameRtToSrvHits = 0u;
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_frameActivity.clear();
            m_frameBindOrder = 0;
        }
    }

    bool IsOwnedUiSnapshotResource(ID3D12Resource* res) {
        if (!res) return false;
        std::lock_guard<std::mutex> capLock(m_captureMutex);
        return (res == m_snapshotTex.Get());
    }

    void ReleaseOwnedGpuResources() {
        std::lock_guard<std::mutex> capLock(m_captureMutex);
        ReleaseOwnedGpuResourcesLocked();
    }

    bool ClearIfDeviceChanged(ID3D12Device* currentDevice) {
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (currentDevice != nullptr && m_ownerDevice != nullptr && currentDevice != m_ownerDevice) {
                ClearLocked();
                m_ownerDevice = currentDevice;
                changed = true;
            } else if (m_ownerDevice == nullptr && currentDevice != nullptr) {
                m_ownerDevice = currentDevice;
            }
        }
        if (changed) {
            ReleaseOwnedGpuResources();
        }
        return changed;
    }

    void OnResourceReleased(ID3D12Resource* resource) {
        if (!resource) return;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto it = m_rtvMap.begin(); it != m_rtvMap.end(); ) {
                if (it->second.resource == resource) {
                    it = m_rtvMap.erase(it);
                } else {
                    ++it;
                }
            }
            m_frameActivity.erase(resource);
            m_knownBackBuffers.erase(resource);
        }
        {
            std::lock_guard<std::mutex> capLock(m_captureMutex);
            for (auto& slot : m_activeUiTargets) {
                ID3D12Resource* expected = resource;
                slot.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
            }
        }
    }

    void Clear() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            ClearLocked();
            m_ownerDevice = nullptr;
        }
        ReleaseOwnedGpuResources();
    }

private:
    bool MatchesActiveTargetFast(ID3D12Resource* res) const {
        if (!res) return false;
        for (size_t i = 0; i < kMaxActiveUiTargets; ++i) {
            if (m_activeUiTargets[i].load(std::memory_order_acquire) == res) {
                return true;
            }
        }
        return false;
    }

    void ReleaseOwnedGpuResourcesLocked() {
        m_captureActive.store(false, std::memory_order_release);
        m_suppressGameComposite = false;
        for (auto& slot : m_activeUiTargets) {
            slot.store(nullptr, std::memory_order_release);
        }
        m_activeUiWriteIdx = 0;
        m_activeUiWidth = 0;
        m_activeUiHeight = 0;
        m_activeUiResFormat = DXGI_FORMAT_UNKNOWN;
        m_captureDevice = nullptr;
        m_captureRtvFormat = DXGI_FORMAT_UNKNOWN;
        m_snapshotTex.Reset();
        m_retiredSnapshots.clear();
        m_clearRtvHeap.Reset();
        m_snapshotWidth = 0;
        m_snapshotHeight = 0;
        m_snapshotFormat = DXGI_FORMAT_UNKNOWN;
        m_capturedThisFrame = false;
        m_clearedGameUiThisFrame = false;
        m_curFrameRtToSrvHits = 0;
        m_expectedRtToSrvHits = 1u;
        m_highRtToSrvHitStreak = 0u;
    }

    FrameUiActivity& TouchActivityLocked(const RtvRecord& rec) {
        if (m_frameActivity.size() >= kMaxFrameActivities &&
            m_frameActivity.find(rec.resource) == m_frameActivity.end()) {
            m_frameActivity.clear();
        }
        auto& act = m_frameActivity[rec.resource];
        act.width = rec.width;
        act.height = rec.height;
        act.format = rec.format;
        act.shaderReadable = rec.shaderReadable;
        return act;
    }

    void ClearLocked() {
        m_rtvMap.clear();
        m_frameActivity.clear();
        m_knownBackBuffers.clear();
        m_frameBindOrder = 0;
    }

    static constexpr size_t kMaxRtvDescriptors = 4096;
    static constexpr size_t kMaxFrameActivities = 256;
    static constexpr size_t kMaxActiveUiTargets = 4;

    std::mutex m_mutex;
    ID3D12Device* m_ownerDevice = nullptr;
    std::unordered_map<SIZE_T, RtvRecord> m_rtvMap;
    std::unordered_map<ID3D12Resource*, FrameUiActivity> m_frameActivity;
    std::unordered_set<ID3D12Resource*> m_knownBackBuffers;
    uint32_t m_frameBindOrder = 0;
    uint64_t m_registerCalls = 0;
    uint64_t m_transparentClearsTotal = 0;
    uint64_t m_depthlessBindsTotal = 0;

    // Dedicated mid-frame UI snapshot & composite-suppression state (separate mutex so RTV/OM hooks never contend)
    std::atomic<bool> m_captureActive{ false };
    std::atomic<ID3D12Resource*> m_activeUiTargets[kMaxActiveUiTargets]{ nullptr, nullptr, nullptr, nullptr };
    std::mutex m_captureMutex;
    ID3D12Device* m_captureDevice = nullptr;
    DXGI_FORMAT m_captureRtvFormat = DXGI_FORMAT_UNKNOWN;
    uint32_t m_activeUiWriteIdx = 0;
    uint32_t m_activeUiWidth = 0;
    uint32_t m_activeUiHeight = 0;
    DXGI_FORMAT m_activeUiResFormat = DXGI_FORMAT_UNKNOWN;
    bool m_suppressGameComposite = false;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_snapshotTex;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_retiredSnapshots;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_clearRtvHeap;
    uint32_t m_snapshotWidth = 0;
    uint32_t m_snapshotHeight = 0;
    DXGI_FORMAT m_snapshotFormat = DXGI_FORMAT_UNKNOWN;
    bool m_capturedThisFrame = false;
    bool m_clearedGameUiThisFrame = false;
    uint32_t m_curFrameRtToSrvHits = 0;
    uint32_t m_expectedRtToSrvHits = 1u;
    uint32_t m_highRtToSrvHitStreak = 0u;
};

UiSurfaceState g_uiSurfaceState;

} // namespace

namespace DX12UiSurfaceBridge {

void RegisterRtvDescriptor(
    ID3D12Device* ownerDevice,
    D3D12_CPU_DESCRIPTOR_HANDLE destHandle,
    ID3D12Resource* resource,
    const D3D12_RENDER_TARGET_VIEW_DESC* pDesc)
{
    g_uiSurfaceState.RegisterRtv(ownerDevice, destHandle, resource, pDesc);
}

void CopyRtvDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, D3D12_CPU_DESCRIPTOR_HANDLE srcHandle) {
    g_uiSurfaceState.CopyRtv(destHandle, srcHandle);
}

void OnClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle, const float colorRgba[4]) {
    g_uiSurfaceState.OnClearRtv(rtvHandle, colorRgba);
}

void OnDepthlessRenderTargetBound(
    UINT numRtvs,
    const D3D12_CPU_DESCRIPTOR_HANDLE* rtvHandles,
    bool singleHandleToRange,
    SIZE_T rtvIncrement)
{
    g_uiSurfaceState.OnDepthlessBind(numRtvs, rtvHandles, singleHandleToRange, rtvIncrement);
}

void OnRenderPassTargetBound(D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle, bool hasDepth, bool clearedTransparent) {
    g_uiSurfaceState.OnRenderPassTarget(rtvHandle, hasDepth, clearedTransparent);
}

void OnPreResourceBarriers(
    ID3D12GraphicsCommandList* cmdList,
    UINT numBarriers,
    const D3D12_RESOURCE_BARRIER* barriers,
    DX12ResourceBarrierFn origResourceBarrier,
    DX12ClearRenderTargetViewFn origClearRtv)
{
    g_uiSurfaceState.OnPreResourceBarriers(cmdList, numBarriers, barriers, origResourceBarrier, origClearRtv);
}

void ConfigureMidFrameUiCapture(
    ID3D12Device* device,
    ID3D12Resource* activeUiResource,
    DXGI_FORMAT rtvFormat,
    bool enableSnapshot,
    bool suppressGameComposite)
{
    g_uiSurfaceState.ConfigureMidFrameUiCapture(device, activeUiResource, rtvFormat, enableSnapshot, suppressGameComposite);
}

bool ConsumeUiSnapshotState(DX12UiSnapshotState& outState) {
    return g_uiSurfaceState.ConsumeUiSnapshotState(outState);
}

bool IsOwnedUiSnapshotResource(ID3D12Resource* res) {
    return g_uiSurfaceState.IsOwnedUiSnapshotResource(res);
}

void ReleaseOwnedGpuResources() {
    g_uiSurfaceState.ReleaseOwnedGpuResources();
}

void ResetPerFrameCounters() {
    g_uiSurfaceState.ResetPerFrameCounters();
}

bool ConsumeFrameUiSurface(
    ID3D12Resource* currentBackBuffer,
    uint32_t swapchainWidth,
    uint32_t swapchainHeight,
    DX12UiSurfaceCandidate& outBestSurface,
    DX12UiSurfaceStats& outStats)
{
    return g_uiSurfaceState.ConsumeFrame(currentBackBuffer, swapchainWidth, swapchainHeight, outBestSurface, outStats);
}

bool ClearIfDeviceChanged(ID3D12Device* currentDevice) {
    return g_uiSurfaceState.ClearIfDeviceChanged(currentDevice);
}

void OnResourceReleased(ID3D12Resource* resource) {
    g_uiSurfaceState.OnResourceReleased(resource);
}

void Clear() {
    g_uiSurfaceState.Clear();
}

} // namespace DX12UiSurfaceBridge
} // namespace vrinject
