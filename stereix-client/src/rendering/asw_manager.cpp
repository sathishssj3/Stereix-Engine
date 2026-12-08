#include "rendering/asw_manager.h"

namespace vrinject {

AswManager::AswManager() {
    lastRealFrameTime_ = clock::now();
    lastSubmitTime_ = clock::now();
}

bool AswManager::ShouldSynthesizeFrame(uint32_t targetFps) {
    if (targetFps == 0u || externalWarpMask_ != 0u) {
        return false;
    }

    auto now = clock::now();
    double targetFrameTimeMs = 1000.0 / targetFps;
    
    // If it's been longer than the target frame time since we last submitted ANY frame, we need a frame
    auto msSinceLastSubmit = std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(now - lastSubmitTime_).count();
    
    // Check if the game is falling behind the target frame rate
    auto msSinceLastReal = std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(now - lastRealFrameTime_).count();
    
    // Allow a tiny margin of error (e.g. 1ms)
    if (msSinceLastSubmit >= (targetFrameTimeMs - 1.0) && msSinceLastReal > targetFrameTimeMs) {
        return true;
    }
    
    return false;
}

void AswManager::OnRealFrameSubmitted() {
    auto now = clock::now();
    lastRealFrameTime_ = now;
    lastSubmitTime_ = now;
}

void AswManager::OnSyntheticFrameSubmitted() {
    lastSubmitTime_ = clock::now();
}

void AswManager::SetExternalWarpActive(ExternalWarpSource source, bool active) {
    const uint32_t bit = static_cast<uint32_t>(source);
    if (bit == 0u) {
        if (!active) {
            externalWarpMask_ = 0u;
        }
        return;
    }
    if (active) {
        externalWarpMask_ |= bit;
    } else {
        externalWarpMask_ &= ~bit;
    }
}

const char* AswManager::GetStatusString() const {
    if (externalWarpMask_ == 0u) {
        return "Stereix_ASW_Ready";
    }
    if (externalWarpMask_ & static_cast<uint32_t>(ExternalWarpSource::OfxrBridge)) {
        return "Suppressed_OFXR_Bridge";
    }
    if (externalWarpMask_ & static_cast<uint32_t>(ExternalWarpSource::OpenXrSpaceWarp)) {
        return "Suppressed_OpenXR_SpaceWarp";
    }
    if (externalWarpMask_ & static_cast<uint32_t>(ExternalWarpSource::OculusAsw)) {
        return "Suppressed_Oculus_ASW";
    }
    if (externalWarpMask_ & static_cast<uint32_t>(ExternalWarpSource::VdxrSsw)) {
        return "Suppressed_VDXR_SSW";
    }
    if (externalWarpMask_ & static_cast<uint32_t>(ExternalWarpSource::SteamVrMotionSmoothing)) {
        return "Suppressed_SteamVR_MotionSmoothing";
    }
    return "Suppressed_External_Warp";
}

} // namespace vrinject
