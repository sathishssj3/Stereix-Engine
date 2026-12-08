#pragma once
// HandObjectInteractionController — Module 4: Game-Specific Object Interaction Only
//
// Responsibilities:
// - Evaluates opt-in settings, tracking health, gesture recognition outputs, and explicit
//   IStereixHandInteractionAdapter capabilities before issuing object commands.
// - Enforces strict truthfulness: NEVER transitions to GrabbedConfirmed unless an explicit
//   game adapter confirms STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED with confirmedObjectId != 0.
// - Releases held objects immediately on tracking loss, cutscene/menu transitions, invalid object
//   responses, or physics safety blocks, while preserving normal controller fallback.

#include <cstdint>
#include <string>
#include "stereix/hand_interaction_abi.h"
#include "vr/hand_gesture_recognizer.h"

namespace vrinject {

struct HandInteractionConfig {
    bool enabled = false;                    // Opt-in gate (default OFF)
    bool allowControllerFallback = true;     // Preserve normal gamepad / XInput controls
    bool allowInputActivateFallback = false; // Optional poke/pinch -> Use pulse fallback (NEVER claims grab)
};

enum class HandInteractionState : uint8_t {
    Disabled = 0,
    UnsupportedGame = 1,
    Idle = 2,
    HoveringConfirmed = 3,
    GrabbedConfirmed = 4,
    TrackingLostAbort = 5
};

struct HandInteractionStatus {
    HandInteractionState state = HandInteractionState::Disabled;
    StereixHandInteractResult lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
    uint32_t supportedCapabilities = STEREIX_INTERACT_CAP_NONE;
    uint64_t hoveredObjectId = 0u;
    uint64_t heldObjectId = 0u;
    bool inputActivatePulseTriggered = false;
    bool controllerFallbackActive = true;
    std::string adapterName = "None";
    std::string targetName;
    std::string statusReason = "disabled";
};

class HandObjectInteractionController {
public:
    HandObjectInteractionController() = default;
    ~HandObjectInteractionController();

    bool RegisterAdapter(const IStereixHandInteractionAdapter* adapter);
    void UnregisterAdapter();

    bool HasAdapter() const { return m_hasAdapter; }
    uint32_t GetSupportedCapabilities() const { return m_hasAdapter ? m_desc.supportedCapabilities : STEREIX_INTERACT_CAP_NONE; }

    void Update(
        uint64_t frameIndex,
        const HandInteractionConfig& cfg,
        bool sceneAllowsGameplayInteraction,
        const StereixTrackedHandSnapshot hands[2],
        const RecognizedHandGesture gestures[2],
        HandInteractionStatus outStatus[2]);

    // Consumes rising-edge verified activate/use action (adapter-confirmed OR explicit opt-in input fallback)
    bool ConsumeVerifiedActivateInputPulse();

    static const char* StateName(HandInteractionState s);
    static const char* ResultName(StereixHandInteractResult r);

private:
    struct HandHoldState {
        uint64_t hoveredObjectId = 0u;
        uint64_t heldObjectId = 0u;
        std::string targetName;
    };

    int ExecuteAdapterCommand(
        uint64_t frameIndex,
        uint32_t handIndex,
        StereixHandCommandType cmdType,
        const StereixTrackedHandSnapshot& hand,
        const RecognizedHandGesture& gesture,
        uint64_t targetObjectId,
        StereixHandInteractionResponse& outResp);

    void ReleaseHandObject(
        uint64_t frameIndex,
        uint32_t handIndex,
        const StereixTrackedHandSnapshot& hand,
        const RecognizedHandGesture& gesture);

    IStereixHandInteractionAdapter m_adapter{};
    StereixHandInteractionDescriptor m_desc{};
    bool m_hasAdapter = false;
    bool m_pendingActivatePulse = false;
    HandHoldState m_hands[2]{};
};

} // namespace vrinject
