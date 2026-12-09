#include "heuristics/depth_validator.h"
#include <cmath>

namespace vrinject {

void DepthValidator::Validate(DepthCandidate& candidate, uint32_t swapchainWidth, uint32_t swapchainHeight) {
    if (!candidate.valid) return;

    // 1. Resolution & aspect checks
    // Modern upscalers (DLSS/FSR/XeSS Ultra Performance = 33.3%, e.g. 640x360 on 1080p,
    // plus dynamic resolution scaling down to ~22%, e.g. 428x240) render the main scene
    // depth buffer at an exact swapchain-aspect sub-resolution. Square shadow maps (e.g.
    // 512x512, 768x768, 1024x1024) do NOT match widescreen swapchain aspect and are rejected.
    if (swapchainWidth > 0 && swapchainHeight > 0) {
        if (candidate.identity.width == 0 || candidate.identity.height == 0) {
            candidate.valid = false;
            candidate.rejectionReason = "zero_res";
            return;
        }

        const float swapAspect = static_cast<float>(swapchainWidth) / static_cast<float>(swapchainHeight);
        const float candAspect = static_cast<float>(candidate.identity.width) / static_cast<float>(candidate.identity.height);
        const bool isWidescreenSwap = (swapAspect > 1.25f || swapAspect < 0.80f);
        const bool isSquareCand = (candidate.identity.width == candidate.identity.height);
        const bool aspectMatched = (std::fabs(candAspect - swapAspect) / swapAspect) <= 0.20f;

        if (isWidescreenSwap && isSquareCand) {
            candidate.valid = false;
            candidate.rejectionReason = "square_shadow_map";
            return;
        }

        const float widthRatio = static_cast<float>(candidate.identity.width) / static_cast<float>(swapchainWidth);
        const float heightRatio = static_cast<float>(candidate.identity.height) / static_cast<float>(swapchainHeight);

        if (aspectMatched) {
            // Allow aspect-matched upscaled / dynamic-resolution scene depth down to 20%
            // (with hard floor 384x216 so tiny thumbnails/bloom/UI targets remain excluded)
            if (widthRatio < 0.20f || heightRatio < 0.20f ||
                candidate.identity.width < 384u || candidate.identity.height < 216u) {
                candidate.valid = false;
                candidate.rejectionReason = "too_small_res";
                return;
            }
        } else {
            // Non-aspect-matched textures must be at least 50% of swapchain dimensions
            if (widthRatio < 0.50f || heightRatio < 0.50f) {
                candidate.valid = false;
                candidate.rejectionReason = "too_small_res";
                return;
            }
        }

        // Resolution match score (strictly prefers native > high-upscaled > ultra-perf > DRS)
        if (candidate.identity.width == swapchainWidth && candidate.identity.height == swapchainHeight) {
            candidate.resolutionScore = 1.0f;
        } else if (aspectMatched && widthRatio >= 0.50f && heightRatio >= 0.50f) {
            candidate.resolutionScore = 0.85f;
        } else if (aspectMatched && widthRatio >= 0.30f && heightRatio >= 0.30f) {
            candidate.resolutionScore = 0.72f;
        } else if (aspectMatched) {
            candidate.resolutionScore = 0.55f;
        } else {
            candidate.resolutionScore = 0.25f;
        }
    }

    // 2. Texture type checks
    // Cubemaps usually have arraySize == 6 and are used for reflections or point light shadows
    if (candidate.identity.arraySize == 6) {
        candidate.valid = false;
        candidate.rejectionReason = "cubemap_array6";
        return;
    }
    
    // Array textures used for shadow cascades
    if (candidate.identity.arraySize > 1 && candidate.identity.arraySize != 2) { // 2 might be stereo
        candidate.valid = false;
        candidate.rejectionReason = "shadow_cascade_array";
        return;
    }

    // 3. Usage checks
    // Reject if it was never cleared AND only bound a few times (transient or UI)
    if (candidate.clearCount == 0 && candidate.bindCount <= 1) {
        // We require at least some consistent usage or clearing for a main depth buffer
        // Note: deferred renderers might not clear depth if they overwrite entirely, 
        // but they will bind it many times for G-buffer and lighting passes.
        candidate.valid = false;
        candidate.rejectionReason = "low_bind_no_clear";
        return;
    }
}

} // namespace vrinject
