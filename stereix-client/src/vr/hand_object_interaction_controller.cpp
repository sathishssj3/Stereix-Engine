#include "vr/hand_object_interaction_controller.h"
#include "core/logger.h"
#include <cstring>

namespace vrinject {

namespace {

std::string SafeFixedString(const char* buf, size_t maxLen) {
    if (!buf) return {};
    size_t len = 0u;
    while (len < maxLen && buf[len] != '\0') {
        ++len;
    }
    return std::string(buf, len);
}

} // namespace

HandObjectInteractionController::~HandObjectInteractionController() {
    UnregisterAdapter();
}

const char* HandObjectInteractionController::StateName(HandInteractionState s) {
    switch (s) {
        case HandInteractionState::Disabled:          return "Disabled";
        case HandInteractionState::UnsupportedGame:   return "UnsupportedGame";
        case HandInteractionState::Idle:              return "Idle";
        case HandInteractionState::HoveringConfirmed: return "HoveringConfirmed";
        case HandInteractionState::GrabbedConfirmed:  return "GrabbedConfirmed";
        case HandInteractionState::TrackingLostAbort: return "TrackingLostAbort";
        default:                                      return "Unknown";
    }
}

const char* HandObjectInteractionController::ResultName(StereixHandInteractResult r) {
    switch (r) {
        case STEREIX_INTERACT_RESULT_UNSUPPORTED:            return "UNSUPPORTED";
        case STEREIX_INTERACT_RESULT_NO_VALID_TARGET:        return "NO_VALID_TARGET";
        case STEREIX_INTERACT_RESULT_REJECTED_AMBIGUOUS:     return "REJECTED_AMBIGUOUS";
        case STEREIX_INTERACT_RESULT_CONFIRMED_HOVER:        return "CONFIRMED_HOVER";
        case STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED:      return "CONFIRMED_GRABBED";
        case STEREIX_INTERACT_RESULT_CONFIRMED_MOVED:        return "CONFIRMED_MOVED";
        case STEREIX_INTERACT_RESULT_CONFIRMED_USED:         return "CONFIRMED_USED";
        case STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED:     return "CONFIRMED_RELEASED";
        case STEREIX_INTERACT_RESULT_INVALID_OBJECT:         return "INVALID_OBJECT";
        case STEREIX_INTERACT_RESULT_PHYSICS_UNSAFE_BLOCKED: return "PHYSICS_UNSAFE_BLOCKED";
        case STEREIX_INTERACT_RESULT_TRACKING_LOST_ABORTED:  return "TRACKING_LOST_ABORTED";
        default:                                             return "UNKNOWN";
    }
}

bool HandObjectInteractionController::RegisterAdapter(const IStereixHandInteractionAdapter* adapter) {
    UnregisterAdapter();
    if (!adapter ||
        adapter->structSize != sizeof(IStereixHandInteractionAdapter) ||
        adapter->abiVersion != STEREIX_HAND_INTERACTION_ABI_VERSION ||
        !adapter->ProbeCapabilities ||
        !adapter->ExecuteHandCommand) {
        return false;
    }

    StereixHandInteractionDescriptor desc{};
    desc.structSize = sizeof(StereixHandInteractionDescriptor);
    desc.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    if (adapter->ProbeCapabilities(adapter->userContext, &desc) != 1) {
        return false;
    }

    m_adapter = *adapter;
    m_desc = desc;
    m_hasAdapter = true;
    m_hands[0] = {};
    m_hands[1] = {};
    m_pendingActivatePulse = false;
    return true;
}

void HandObjectInteractionController::UnregisterAdapter() {
    if (m_hasAdapter) {
        if (m_adapter.ResetSafeState) {
            m_adapter.ResetSafeState(m_adapter.userContext);
        }
        if (m_adapter.Shutdown) {
            m_adapter.Shutdown(m_adapter.userContext);
        }
    }
    m_adapter = {};
    m_desc = {};
    m_hasAdapter = false;
    m_hands[0] = {};
    m_hands[1] = {};
    m_pendingActivatePulse = false;
}

bool HandObjectInteractionController::ConsumeVerifiedActivateInputPulse() {
    const bool pulsed = m_pendingActivatePulse;
    m_pendingActivatePulse = false;
    return pulsed;
}

int HandObjectInteractionController::ExecuteAdapterCommand(
    uint64_t frameIndex,
    uint32_t handIndex,
    StereixHandCommandType cmdType,
    const StereixTrackedHandSnapshot& hand,
    const RecognizedHandGesture& gesture,
    uint64_t targetObjectId,
    StereixHandInteractionResponse& outResp)
{
    if (!m_hasAdapter || !m_adapter.ExecuteHandCommand) {
        return 0;
    }
    StereixHandInteractionCommand cmd{};
    cmd.structSize = sizeof(StereixHandInteractionCommand);
    cmd.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    cmd.frameIndex = frameIndex;
    cmd.handIndex = (handIndex == 1u) ? 1u : 0u;
    cmd.commandType = static_cast<uint32_t>(cmdType);
    cmd.gesture = static_cast<uint32_t>(gesture.gesture);
    cmd.trackingSource = hand.trackingSource;
    cmd.trackingValid = hand.isTracked;
    cmd.gestureConfidence = gesture.confidence;
    cmd.handPose = hand.palmPose;
    cmd.aimPose = hand.aimPose;
    cmd.targetObjectId = targetObjectId;

    outResp = {};
    outResp.structSize = sizeof(StereixHandInteractionResponse);
    outResp.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
    return m_adapter.ExecuteHandCommand(m_adapter.userContext, &cmd, &outResp);
}

void HandObjectInteractionController::ReleaseHandObject(
    uint64_t frameIndex,
    uint32_t handIndex,
    const StereixTrackedHandSnapshot& hand,
    const RecognizedHandGesture& gesture)
{
    const uint32_t idx = (handIndex == 1u) ? 1u : 0u;
    if (m_hands[idx].heldObjectId != 0u && m_hasAdapter) {
        StereixHandInteractionResponse resp{};
        ExecuteAdapterCommand(
            frameIndex, idx, STEREIX_HAND_CMD_REQUEST_RELEASE,
            hand, gesture, m_hands[idx].heldObjectId, resp);
    }
    m_hands[idx].heldObjectId = 0u;
    m_hands[idx].hoveredObjectId = 0u;
    m_hands[idx].targetName.clear();
}

void HandObjectInteractionController::Update(
    uint64_t frameIndex,
    const HandInteractionConfig& cfg,
    bool sceneAllowsGameplayInteraction,
    const StereixTrackedHandSnapshot hands[2],
    const RecognizedHandGesture gestures[2],
    HandInteractionStatus outStatus[2])
{
    for (uint32_t i = 0u; i < 2u; ++i) {
        HandInteractionStatus& st = outStatus[i];
        st = {};
        st.controllerFallbackActive = cfg.allowControllerFallback;
        st.supportedCapabilities = GetSupportedCapabilities();
        st.adapterName = m_hasAdapter ? SafeFixedString(m_desc.adapterName, sizeof(m_desc.adapterName)) : "None";

        const StereixTrackedHandSnapshot& h = hands[i];
        const RecognizedHandGesture& g = gestures[i];

        if (!cfg.enabled) {
            ReleaseHandObject(frameIndex, i, h, g);
            if (i == 0u) m_pendingActivatePulse = false;
            st.state = HandInteractionState::Disabled;
            st.lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
            st.statusReason = "hand_interaction_disabled_opt_in";
            continue;
        }

        const bool trackingHealthy = (h.isTracked != 0u) && !g.trackingLostAbort;
        if (!trackingHealthy) {
            const bool wasHolding = (m_hands[i].heldObjectId != 0u);
            ReleaseHandObject(frameIndex, i, h, g);
            if (!m_hasAdapter) {
                st.state = HandInteractionState::UnsupportedGame;
                st.lastResult = g.trackingLostAbort
                    ? STEREIX_INTERACT_RESULT_TRACKING_LOST_ABORTED
                    : STEREIX_INTERACT_RESULT_UNSUPPORTED;
                st.statusReason = wasHolding ? "tracking_lost_aborted" : "no_verified_game_adapter";
            } else {
                st.state = HandInteractionState::TrackingLostAbort;
                st.lastResult = STEREIX_INTERACT_RESULT_TRACKING_LOST_ABORTED;
                st.statusReason = wasHolding ? "tracking_lost_aborted_held_object" : "hand_tracking_lost";
            }
            continue;
        }

        if (!sceneAllowsGameplayInteraction) {
            ReleaseHandObject(frameIndex, i, h, g);
            st.state = m_hasAdapter ? HandInteractionState::Idle : HandInteractionState::UnsupportedGame;
            st.lastResult = STEREIX_INTERACT_RESULT_NO_VALID_TARGET;
            st.statusReason = "scene_blocks_gameplay_interaction";
            continue;
        }

        // No explicit interaction adapter -> NEVER fake grab/move/physics
        if (!m_hasAdapter || m_desc.supportedCapabilities == STEREIX_INTERACT_CAP_NONE) {
            m_hands[i] = {};
            st.state = HandInteractionState::UnsupportedGame;
            st.lastResult = g.ambiguous ? STEREIX_INTERACT_RESULT_REJECTED_AMBIGUOUS : STEREIX_INTERACT_RESULT_UNSUPPORTED;
            st.statusReason = "no_verified_game_adapter";
            if (!g.ambiguous && cfg.allowInputActivateFallback && (g.pokeJustPressed || g.pinchJustPressed)) {
                st.inputActivatePulseTriggered = true;
                m_pendingActivatePulse = true;
                st.statusReason = "input_activate_fallback_no_grab";
            }
            continue;
        }

        const uint32_t caps = m_desc.supportedCapabilities;

        // If currently holding a confirmed object: either release, update pose safely, or abort on error
        if (m_hands[i].heldObjectId != 0u) {
            const bool wantRelease = (!g.grabHeld && !g.pinchHeld) || g.ambiguous || g.grabJustReleased || g.pinchJustReleased;
            if (wantRelease) {
                ReleaseHandObject(frameIndex, i, h, g);
                st.state = HandInteractionState::Idle;
                st.lastResult = STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED;
                st.statusReason = g.ambiguous ? "released_on_ambiguous_gesture" : "confirmed_released";
                continue;
            }

            const bool canTransform =
                (caps & (STEREIX_INTERACT_CAP_MOVE_TRANSFORM |
                         STEREIX_INTERACT_CAP_ROTATE_TRANSFORM |
                         STEREIX_INTERACT_CAP_PHYSICS_MANIPULATE)) != 0u;
            if (!canTransform) {
                ReleaseHandObject(frameIndex, i, h, g);
                st.state = HandInteractionState::Idle;
                st.lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
                st.statusReason = "move_rotate_physics_unsupported";
                continue;
            }

            StereixHandInteractionResponse resp{};
            const int ok = ExecuteAdapterCommand(
                frameIndex, i, STEREIX_HAND_CMD_UPDATE_HELD_POSE,
                h, g, m_hands[i].heldObjectId, resp);
            const auto code = static_cast<StereixHandInteractResult>(resp.resultCode);
            const bool holdStillValid =
                (ok == 1) &&
                (resp.sceneAllowsInteraction != 0u) &&
                (code == STEREIX_INTERACT_RESULT_CONFIRMED_MOVED || code == STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED) &&
                (resp.confirmedObjectId == m_hands[i].heldObjectId);
            if (!holdStillValid) {
                ReleaseHandObject(frameIndex, i, h, g);
                st.state = HandInteractionState::Idle;
                st.lastResult = (ok == 1) ? code : STEREIX_INTERACT_RESULT_INVALID_OBJECT;
                st.statusReason = SafeFixedString(resp.reason, sizeof(resp.reason));
                if (st.statusReason.empty()) st.statusReason = "held_object_invalid_or_blocked";
                continue;
            }

            st.state = HandInteractionState::GrabbedConfirmed;
            st.lastResult = code;
            st.heldObjectId = m_hands[i].heldObjectId;
            st.targetName = SafeFixedString(resp.targetName, sizeof(resp.targetName));
            if (st.targetName.empty()) st.targetName = m_hands[i].targetName;
            st.statusReason = "confirmed_held_pose_updated";
            continue;
        }

        // Not holding any object: reject ambiguous frames immediately
        if (g.ambiguous || g.gesture == STEREIX_GESTURE_AMBIGUOUS) {
            st.state = HandInteractionState::Idle;
            st.lastResult = STEREIX_INTERACT_RESULT_REJECTED_AMBIGUOUS;
            st.statusReason = "ambiguous_gesture_rejected";
            continue;
        }

        // Probe hovered target if adapter supports object identification
        if ((caps & STEREIX_INTERACT_CAP_OBJECT_QUERY) != 0u) {
            StereixHandInteractionResponse qResp{};
            if (ExecuteAdapterCommand(frameIndex, i, STEREIX_HAND_CMD_QUERY_TARGET, h, g, 0u, qResp) == 1 &&
                qResp.sceneAllowsInteraction != 0u &&
                qResp.resultCode == STEREIX_INTERACT_RESULT_CONFIRMED_HOVER &&
                qResp.confirmedObjectId != 0u) {
                m_hands[i].hoveredObjectId = qResp.confirmedObjectId;
                m_hands[i].targetName = SafeFixedString(qResp.targetName, sizeof(qResp.targetName));
            } else {
                m_hands[i].hoveredObjectId = 0u;
                m_hands[i].targetName.clear();
            }
        } else {
            m_hands[i].hoveredObjectId = 0u;
            m_hands[i].targetName.clear();
        }

        // 1. Grab request path
        if (g.grabJustPressed || (g.pinchJustPressed && (caps & STEREIX_INTERACT_CAP_GRAB_RELEASE) != 0u)) {
            if ((caps & STEREIX_INTERACT_CAP_GRAB_RELEASE) == 0u) {
                st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
                st.hoveredObjectId = m_hands[i].hoveredObjectId;
                st.targetName = m_hands[i].targetName;
                st.lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
                st.statusReason = "adapter_lacks_grab_release";
                continue;
            }

            StereixHandInteractionResponse gResp{};
            const int ok = ExecuteAdapterCommand(
                frameIndex, i, STEREIX_HAND_CMD_REQUEST_GRAB,
                h, g, m_hands[i].hoveredObjectId, gResp);
            const auto code = static_cast<StereixHandInteractResult>(gResp.resultCode);
            if (ok == 1 &&
                gResp.sceneAllowsInteraction != 0u &&
                code == STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED &&
                gResp.confirmedObjectId != 0u) {
                m_hands[i].heldObjectId = gResp.confirmedObjectId;
                m_hands[i].targetName = SafeFixedString(gResp.targetName, sizeof(gResp.targetName));
                st.state = HandInteractionState::GrabbedConfirmed;
                st.lastResult = STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED;
                st.heldObjectId = m_hands[i].heldObjectId;
                st.targetName = m_hands[i].targetName;
                st.statusReason = "confirmed_grabbed";
                continue;
            }

            // Adapter denied grab -> NEVER claim GrabbedConfirmed
            m_hands[i].heldObjectId = 0u;
            st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
            st.hoveredObjectId = m_hands[i].hoveredObjectId;
            st.lastResult = (ok == 1) ? code : STEREIX_INTERACT_RESULT_UNSUPPORTED;
            st.statusReason = SafeFixedString(gResp.reason, sizeof(gResp.reason));
            if (st.statusReason.empty()) st.statusReason = "grab_not_confirmed_by_adapter";
            continue;
        }

        // 2. Activate / Use request path (poke or pinch when not grabbing)
        if (g.pokeJustPressed || g.pinchJustPressed) {
            if ((caps & STEREIX_INTERACT_CAP_ACTIVATE_USE) != 0u) {
                StereixHandInteractionResponse uResp{};
                const int ok = ExecuteAdapterCommand(
                    frameIndex, i, STEREIX_HAND_CMD_REQUEST_USE,
                    h, g, m_hands[i].hoveredObjectId, uResp);
                const auto code = static_cast<StereixHandInteractResult>(uResp.resultCode);
                if (ok == 1 &&
                    uResp.sceneAllowsInteraction != 0u &&
                    code == STEREIX_INTERACT_RESULT_CONFIRMED_USED) {
                    st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
                    st.hoveredObjectId = m_hands[i].hoveredObjectId;
                    st.targetName = SafeFixedString(uResp.targetName, sizeof(uResp.targetName));
                    st.lastResult = STEREIX_INTERACT_RESULT_CONFIRMED_USED;
                    st.inputActivatePulseTriggered = true;
                    m_pendingActivatePulse = true;
                    st.statusReason = SafeFixedString(uResp.reason, sizeof(uResp.reason));
                    if (st.statusReason.empty()) st.statusReason = "confirmed_activate_use";
                    continue;
                }
                st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
                st.lastResult = (ok == 1) ? code : STEREIX_INTERACT_RESULT_NO_VALID_TARGET;
                st.statusReason = SafeFixedString(uResp.reason, sizeof(uResp.reason));
                if (st.statusReason.empty()) st.statusReason = "activate_use_not_confirmed";
                continue;
            }

            if (cfg.allowInputActivateFallback) {
                st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
                st.lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
                st.inputActivatePulseTriggered = true;
                m_pendingActivatePulse = true;
                st.statusReason = "input_activate_fallback_no_grab";
                continue;
            }

            st.state = (m_hands[i].hoveredObjectId != 0u) ? HandInteractionState::HoveringConfirmed : HandInteractionState::Idle;
            st.lastResult = STEREIX_INTERACT_RESULT_UNSUPPORTED;
            st.statusReason = "adapter_lacks_activate_use";
            continue;
        }

        // 3. Steady idle / confirmed hover
        if (m_hands[i].hoveredObjectId != 0u) {
            st.state = HandInteractionState::HoveringConfirmed;
            st.lastResult = STEREIX_INTERACT_RESULT_CONFIRMED_HOVER;
            st.hoveredObjectId = m_hands[i].hoveredObjectId;
            st.targetName = m_hands[i].targetName;
            st.statusReason = "confirmed_hover_target";
        } else {
            st.state = HandInteractionState::Idle;
            st.lastResult = ((caps & STEREIX_INTERACT_CAP_OBJECT_QUERY) != 0u)
                ? STEREIX_INTERACT_RESULT_NO_VALID_TARGET
                : STEREIX_INTERACT_RESULT_CONFIRMED_HOVER;
            st.statusReason = "ready_no_active_grab";
        }
    }
}

} // namespace vrinject
