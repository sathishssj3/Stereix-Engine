#pragma once
#include <chrono>
#include <cstdint>

namespace vrinject {

enum class ExternalWarpSource : uint32_t {
    None = 0u,
    OculusAsw = 1u << 0,
    SteamVrMotionSmoothing = 1u << 1,
    VdxrSsw = 1u << 2,
    OfxrBridge = 1u << 3,
    OpenXrSpaceWarp = 1u << 4,
};

class AswManager {
public:
    AswManager();

    // Evaluate if we should synthesize a frame based on the target FPS and time since last frame.
    // Automatically suppresses synthesis (returns false) whenever an external runtime/layer warp is active.
    bool ShouldSynthesizeFrame(uint32_t targetFps);

    // Call when the game provides a real new frame
    void OnRealFrameSubmitted();

    // Call when a synthetic frame is submitted
    void OnSyntheticFrameSubmitted();

    // Anti-double-warp control (M4.3)
    void SetExternalWarpActive(ExternalWarpSource source, bool active);
    bool IsSuppressedByExternalWarp() const { return externalWarpMask_ != 0u; }
    uint32_t GetExternalWarpMask() const { return externalWarpMask_; }
    const char* GetStatusString() const;

private:
    using clock = std::chrono::steady_clock;
    clock::time_point lastRealFrameTime_;
    clock::time_point lastSubmitTime_;
    uint32_t externalWarpMask_ = 0u;
};

} // namespace vrinject
