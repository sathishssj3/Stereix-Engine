#pragma once

#include "openxr/openxr_types.h"
#include "openxr/openxr_health_monitor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <d3d11.h>
#include <d3d12.h>
#include <vector>
#include "core/graphics_types.h"

namespace vrinject {
namespace openxr {

enum class GpuVramTier : uint8_t {
    Unknown = 0,
    Tight,
    Mid,
    High
};

struct AdaptiveSwapchainPlan {
    GpuVramTier tier = GpuVramTier::Unknown;
    bool preferFp16 = false;
    uint32_t width = 0;
    uint32_t height = 0;
    float appliedScale = 1.0f;
};

class OpenXRSwapchainManager {
public:
    OpenXRSwapchainManager(OpenXRHealthMonitor* healthMonitor);
    ~OpenXRSwapchainManager();

    static const char* GpuVramTierName(GpuVramTier tier) {
        switch (tier) {
            case GpuVramTier::Tight: return "Tight";
            case GpuVramTier::Mid:   return "Mid";
            case GpuVramTier::High:  return "High";
            case GpuVramTier::Unknown:
            default:                 return "Unknown";
        }
    }

    static GpuVramTier ClassifyGpuVramBudget(uint64_t dedicatedBudgetBytes) {
        if (dedicatedBudgetBytes == 0ULL) {
            return GpuVramTier::Unknown;
        }
        constexpr uint64_t kGiB = 1024ULL * 1024ULL * 1024ULL;
        if (dedicatedBudgetBytes < 6ULL * kGiB) {
            return GpuVramTier::Tight;
        }
        if (dedicatedBudgetBytes < 10ULL * kGiB) {
            return GpuVramTier::Mid;
        }
        return GpuVramTier::High;
    }

    /// Computes universal GPU-tier and aspect-preserving eye swapchain size & format.
    static AdaptiveSwapchainPlan ComputeAdaptiveEyeSwapchainPlan(
        uint32_t baseWidth,
        uint32_t baseHeight,
        float userResolutionScale,
        uint64_t dedicatedBudgetBytes,
        bool isDx12,
        bool gameIsHdr) {
        AdaptiveSwapchainPlan plan{};
        plan.tier = ClassifyGpuVramBudget(dedicatedBudgetBytes);
        plan.preferFp16 = isDx12 &&
                          (plan.tier == GpuVramTier::High ||
                           (plan.tier == GpuVramTier::Mid && gameIsHdr) ||
                           (plan.tier == GpuVramTier::Unknown && gameIsHdr));

        const float clampedUser = std::isfinite(userResolutionScale)
            ? (std::min)(1.50f, (std::max)(0.50f, userResolutionScale))
            : 1.0f;
        float effScale = clampedUser;
        if (plan.tier == GpuVramTier::Tight && clampedUser >= 0.95f && clampedUser <= 1.05f) {
            const float budgetGiB = static_cast<float>(dedicatedBudgetBytes) / 1073741824.0f;
            const float autoScale = (std::min)(1.0f, (std::max)(0.72f, std::sqrt(budgetGiB / 5.2f)));
            effScale = clampedUser * autoScale;
        }
        plan.appliedScale = effScale;

        const uint32_t safeBaseW = (baseWidth > 0u) ? baseWidth : 1280u;
        const uint32_t safeBaseH = (baseHeight > 0u) ? baseHeight : 720u;
        double w = static_cast<double>(safeBaseW) * static_cast<double>(effScale);
        double h = static_cast<double>(safeBaseH) * static_cast<double>(effScale);

        const double maxDim = (std::max)(w, h);
        if (maxDim > 4096.0) {
            const double f = 4096.0 / maxDim;
            w *= f;
            h *= f;
        }
        const double minDim = (std::min)(w, h);
        const double minFloor = (safeBaseW >= 640u && safeBaseH >= 640u) ? 640.0 : 256.0;
        if (minDim < minFloor && minDim > 1.0) {
            const double g = minFloor / minDim;
            w *= g;
            h *= g;
            const double clampedMax = (std::max)(w, h);
            if (clampedMax > 4096.0) {
                const double f = 4096.0 / clampedMax;
                w *= f;
                h *= f;
            }
        }

        auto align8 = [](double v) -> uint32_t {
            const uint32_t iv = static_cast<uint32_t>(std::floor(v + 1e-6));
            return (std::max)(256u, (std::min)(4096u, (iv / 8u) * 8u));
        };
        plan.width = align8(w);
        plan.height = align8(h);
        return plan;
    }

    static int64_t SelectOptimalFormat(XrSession session, GraphicsBackend backendAPI, int64_t gameFormat, bool preferHighPrecision = false);

    bool Initialize(XrSession session, int64_t format, uint32_t width, uint32_t height, GraphicsBackend backendAPI);
    void Shutdown();

    bool AcquireImages(uint32_t& outLeftIndex, uint32_t& outRightIndex);
    bool WaitImages();
    bool ReleaseImages();
    void ReleaseImagesIfAcquired();
    bool HasAcquiredImages() const { return leftAcquired_ || rightAcquired_; }

    // Floating HUD Quad Swapchain
    bool CreateHudSwapchain(XrSession session, int64_t format, uint32_t width, uint32_t height, GraphicsBackend backendAPI);
    XrSwapchain GetHudSwapchain() const { return hudSwapchain_; }
    uint32_t GetHudWidth() const { return hudWidth_; }
    uint32_t GetHudHeight() const { return hudHeight_; }
    bool AcquireHudImage(uint32_t& outIndex);
    bool WaitHudImage();
    bool ReleaseHudImage();
    void ReleaseHudImageIfAcquired();
    bool HasAcquiredHudImage() const { return hudAcquired_; }

    ID3D11Texture2D* GetLeftSwapchainImage(uint32_t index) const;
    ID3D11Texture2D* GetRightSwapchainImage(uint32_t index) const;
    ID3D11Texture2D* GetHudSwapchainImageD3D11(uint32_t index) const;

    ID3D12Resource* GetLeftSwapchainImageDX12(uint32_t index) const;
    ID3D12Resource* GetRightSwapchainImageDX12(uint32_t index) const;
    ID3D12Resource* GetHudSwapchainImageDX12(uint32_t index) const;

    VkImage GetLeftSwapchainImageVulkan(uint32_t index) const;
    VkImage GetRightSwapchainImageVulkan(uint32_t index) const;
    VkImage GetHudSwapchainImageVulkan(uint32_t index) const;

    XrSwapchain GetLeftSwapchain() const { return leftSwapchain_; }
    XrSwapchain GetRightSwapchain() const { return rightSwapchain_; }

    uint32_t GetWidth() const { return width_; }
    uint32_t GetHeight() const { return height_; }

    int64_t GetFormat() const { return format_; }
    bool IsSrgb() const { return format_ == 29 || format_ == 91 || format_ == 43 || format_ == 50; }

private:
    bool CreateSwapchain(XrSession session, int64_t format, uint32_t width, uint32_t height, XrSwapchain& outSwapchain, GraphicsBackend backendAPI, bool isLeft);

    OpenXRHealthMonitor* healthMonitor_ = nullptr;
    int64_t format_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    
    XrSwapchain leftSwapchain_ = XR_NULL_HANDLE;
    XrSwapchain rightSwapchain_ = XR_NULL_HANDLE;
    bool leftAcquired_ = false;
    bool rightAcquired_ = false;

    // HUD Quad Swapchain handles
    XrSwapchain hudSwapchain_ = XR_NULL_HANDLE;
    bool hudAcquired_ = false;
    uint32_t hudWidth_ = 0;
    uint32_t hudHeight_ = 0;
    std::vector<XrSwapchainImageD3D11KHR> hudImagesD3D11_;
    std::vector<XrSwapchainImageD3D12KHR> hudImagesD3D12_;
    std::vector<XrSwapchainImageVulkanKHR> hudImagesVulkan_;

    std::vector<XrSwapchainImageD3D11KHR> leftImagesD3D11_;
    std::vector<XrSwapchainImageD3D11KHR> rightImagesD3D11_;
    std::vector<XrSwapchainImageD3D12KHR> leftImagesD3D12_;
    std::vector<XrSwapchainImageD3D12KHR> rightImagesD3D12_;
    std::vector<XrSwapchainImageVulkanKHR> leftImagesVulkan_;
    std::vector<XrSwapchainImageVulkanKHR> rightImagesVulkan_;
};

} // namespace openxr
} // namespace vrinject
