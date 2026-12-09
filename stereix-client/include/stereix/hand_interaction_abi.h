#pragma once
// STEREIX ENGINE — Additive Versioned Hand-Based Object Interaction C ABI (v1)
//
// Architectural Invariants:
// - Keeps stereix/engine_adapter_abi.h (v1) 100% unchanged and binary-compatible.
// - Pure C99/C++20 POD structs only (no STL, no COM ownership, no engine headers).
// - Separates tracking source, gesture state, visual rig state, and game-confirmed
//   object interaction results so hand tracking NEVER claims fake object control.

#include <stdint.h>
#include "stereix/engine_adapter_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STEREIX_HAND_INTERACTION_ABI_VERSION 1u
#define STEREIX_HAND_JOINT_COUNT 26u
#define STEREIX_EXTERNAL_HAND_MAGIC 0x53545848u // 'STXH'
#define STEREIX_EXTERNAL_HAND_MAP_NAME L"Local\\StereixLayer2HandInteraction_v1"

// Honest source of hand pose data
typedef enum StereixHandTrackingSource {
    STEREIX_HAND_SOURCE_NONE                     = 0,
    STEREIX_HAND_SOURCE_CONTROLLER_POSE_FALLBACK = 1, // OpenXR grip/aim + analog trigger/grip
    STEREIX_HAND_SOURCE_OPENXR_EXT_HAND_TRACKING = 2  // XR_EXT_hand_tracking 26-joint skeleton
} StereixHandTrackingSource;

// Recognized semantic hand gestures (module 2: Gesture Recognition)
typedef enum StereixHandGesture {
    STEREIX_GESTURE_NONE       = 0,
    STEREIX_GESTURE_OPEN_PALM  = 1,
    STEREIX_GESTURE_PINCH      = 2,
    STEREIX_GESTURE_GRAB_FIST  = 3,
    STEREIX_GESTURE_POINT_POKE = 4,
    STEREIX_GESTURE_AMBIGUOUS  = 5
} StereixHandGesture;

// Truthful per-game / per-adapter object interaction capabilities
typedef enum StereixHandInteractionCapBits {
    STEREIX_INTERACT_CAP_NONE               = 0u,
    STEREIX_INTERACT_CAP_OBJECT_QUERY       = (1u << 0), // Can identify targeted game object & ID
    STEREIX_INTERACT_CAP_GRAB_RELEASE       = (1u << 1), // Can attach/detach a valid object to hand
    STEREIX_INTERACT_CAP_MOVE_TRANSFORM     = (1u << 2), // Can move grabbed object safely
    STEREIX_INTERACT_CAP_ROTATE_TRANSFORM   = (1u << 3), // Can rotate grabbed object safely
    STEREIX_INTERACT_CAP_PHYSICS_MANIPULATE = (1u << 4), // Game physics safely driven by hand forces/joints
    STEREIX_INTERACT_CAP_ACTIVATE_USE       = (1u << 5), // Can trigger verified gameplay interact/use action
    STEREIX_INTERACT_CAP_NATIVE_HAND_RENDER = (1u << 6)  // Game renders articulated player hand/arm in world
} StereixHandInteractionCapBits;

// Commands issued from HandObjectInteractionController -> explicit game adapter
typedef enum StereixHandCommandType {
    STEREIX_HAND_CMD_NONE             = 0,
    STEREIX_HAND_CMD_QUERY_TARGET     = 1,
    STEREIX_HAND_CMD_REQUEST_GRAB     = 2,
    STEREIX_HAND_CMD_UPDATE_HELD_POSE = 3,
    STEREIX_HAND_CMD_REQUEST_USE      = 4,
    STEREIX_HAND_CMD_REQUEST_RELEASE  = 5
} StereixHandCommandType;

// Authoritative confirmation codes returned by an explicit game adapter
typedef enum StereixHandInteractResult {
    STEREIX_INTERACT_RESULT_UNSUPPORTED            = 0,
    STEREIX_INTERACT_RESULT_NO_VALID_TARGET        = 1,
    STEREIX_INTERACT_RESULT_REJECTED_AMBIGUOUS     = 2,
    STEREIX_INTERACT_RESULT_CONFIRMED_HOVER        = 3,
    STEREIX_INTERACT_RESULT_CONFIRMED_GRABBED      = 4,
    STEREIX_INTERACT_RESULT_CONFIRMED_MOVED        = 5,
    STEREIX_INTERACT_RESULT_CONFIRMED_USED         = 6,
    STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED     = 7,
    STEREIX_INTERACT_RESULT_INVALID_OBJECT         = 8,
    STEREIX_INTERACT_RESULT_PHYSICS_UNSAFE_BLOCKED = 9,
    STEREIX_INTERACT_RESULT_TRACKING_LOST_ABORTED  = 10
} StereixHandInteractResult;

typedef struct StereixHandJointPose {
    StereixPose6DOF pose;
    float radiusMeters;
} StereixHandJointPose;

typedef struct StereixTrackedHandSnapshot {
    uint32_t handIndex;          // 0 = left, 1 = right
    uint32_t trackingSource;     // StereixHandTrackingSource
    uint32_t isTracked;          // 1 only when valid, finite tracking pose is active
    float    confidence;         // [0..1] tracking confidence
    uint32_t trackingLostFrames; // Consecutive frames without valid tracking
    StereixPose6DOF palmPose;
    StereixPose6DOF aimPose;
    StereixPose6DOF pinchPose;
    float    triggerAnalog;      // [0..1]
    float    gripAnalog;         // [0..1]
    float    thumbAnalog;        // [0..1]
    uint32_t hasJoints;          // 1 when 26-joint OpenXR skeleton is populated
    StereixHandJointPose joints[STEREIX_HAND_JOINT_COUNT];
} StereixTrackedHandSnapshot;

typedef struct StereixHandInteractionDescriptor {
    uint32_t structSize;
    uint32_t abiVersion;
    char     adapterName[64];
    char     engineFamily[32];
    uint32_t supportedCapabilities; // Bitmask of StereixHandInteractionCapBits
} StereixHandInteractionDescriptor;

typedef struct StereixHandInteractionCommand {
    uint32_t structSize;
    uint32_t abiVersion;
    uint64_t frameIndex;
    uint32_t handIndex;          // 0 = left, 1 = right
    uint32_t commandType;        // StereixHandCommandType
    uint32_t gesture;            // StereixHandGesture
    uint32_t trackingSource;     // StereixHandTrackingSource
    uint32_t trackingValid;      // 1 if tracking is currently healthy
    float    gestureConfidence;  // [0..1]
    StereixPose6DOF handPose;    // Palm/pinch pose in tracking space
    StereixPose6DOF aimPose;     // Index ray aim pose in tracking space
    uint64_t targetObjectId;     // Active/held game object ID (0 if none)
} StereixHandInteractionCommand;

typedef struct StereixHandInteractionResponse {
    uint32_t structSize;
    uint32_t abiVersion;
    uint32_t resultCode;           // StereixHandInteractResult
    uint64_t confirmedObjectId;    // Non-zero ONLY when adapter confirmed a valid target/hold
    uint32_t supportedActionsMask; // Capabilities confirmed for this object/scene
    uint32_t sceneAllowsInteraction; // 1 when gameplay permits interaction (0 in menu/cutscene)
    char     targetName[64];
    char     reason[64];
} StereixHandInteractionResponse;

typedef struct IStereixHandInteractionAdapter {
    uint32_t structSize;
    uint32_t abiVersion;
    void*    userContext;

    // Read-only probe: reports truthful per-game object interaction capabilities.
    int  (*ProbeCapabilities)(void* userContext, StereixHandInteractionDescriptor* outDesc);

    // Executes one bounded interaction step and returns game-confirmed state.
    int  (*ExecuteHandCommand)(
        void* userContext,
        const StereixHandInteractionCommand* cmd,
        StereixHandInteractionResponse* outResp);

    // Releases any held interaction lock or override cleanly (tracking loss, menu, shutdown).
    void (*ResetSafeState)(void* userContext);

    void (*Shutdown)(void* userContext);
} IStereixHandInteractionAdapter;

// Shared-memory IPC contract allowing an out-of-binary Layer 2 companion plugin
// (e.g., stereix_re_bridge.dll) to advertise & service hand interactions safely.
typedef struct StereixExternalHandInteractionShared_v1 {
    uint32_t magic;
    uint32_t abiVersion;
    uint32_t structSize;
    volatile uint32_t hostHeartbeat;
    volatile uint32_t pluginHeartbeat;
    StereixHandInteractionDescriptor descriptor;
    StereixHandInteractionCommand    commands[2];  // 0 = left, 1 = right
    StereixHandInteractionResponse   responses[2]; // 0 = left, 1 = right
} StereixExternalHandInteractionShared_v1;

#ifdef __cplusplus
} // extern "C"
#endif
