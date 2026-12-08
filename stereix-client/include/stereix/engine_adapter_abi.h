#pragma once
// STEREIX ENGINE — Stable Versioned Engine Adapter C ABI (v1)
// Layer 1 Universal Core <-> Layer 2 Engine Adapters (RE Engine, Unreal, Unity, etc.)
//
// Architectural Invariants:
// - Pure C99/C++20 POD structs only (no STL, no COM ownership, no engine headers).
// - Layer 1 Universal Core NEVER depends on any game-specific offset or third-party mod framework.
// - Every capability is negotiated independently; any UNAVAILABLE capability degrades cleanly to Layer 1.

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STEREIX_ADAPTER_ABI_VERSION 1u

// Explicit 5-step Stereo Rendering Hierarchy (locked architecture order)
typedef enum StereixStereoTier {
    STEREIX_STEREO_TIER_5_MONO_THEATER   = 0, // Monoscopic / 2D virtual theater fallback
    STEREIX_STEREO_TIER_4_DEPTH_REPROJ   = 1, // Universal depth-based reprojection (compatibility fallback)
    STEREIX_STEREO_TIER_3_OSR            = 2, // Optimized Stereo Reconstruction (reconstructed, not native)
    STEREIX_STEREO_TIER_2_AER            = 3, // Alternate-Eye Rendering (alternating engine eye renders)
    STEREIX_STEREO_TIER_1_NATIVE_DUAL    = 4  // Native Simultaneous Dual-Eye Stereo (ultimate quality target)
} StereixStereoTier;

// Truthful active camera control state (HMD 6DOF tracking != in-game 6DOF camera)
typedef enum StereixCameraControlMode {
    STEREIX_CAMERA_MODE_THEATER_2D       = 0,
    STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY  = 1, // HMD tracked 6DOF; game driven via mouse/input fallback only
    STEREIX_CAMERA_MODE_NATIVE_6DOF_TPP  = 2, // Verified Layer 2 6DOF third-person camera write
    STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP  = 3  // Verified Layer 2 6DOF first-person camera write
} StereixCameraControlMode;

// Independently probed Layer 2 capability bitmask
typedef enum StereixAdapterCapabilityBits {
    STEREIX_CAP_NONE                     = 0u,
    STEREIX_CAP_CAMERA_READ              = (1u << 0),
    STEREIX_CAP_CAMERA_WRITE_6DOF        = (1u << 1),
    STEREIX_CAP_FIRST_PERSON_ATTACH      = (1u << 2),
    STEREIX_CAP_DUAL_EYE_NATIVE          = (1u << 3),
    STEREIX_CAP_AER_EYE_ALTERNATE        = (1u << 4),
    STEREIX_CAP_SKELETON_JOINT_WRITE     = (1u << 5),
    STEREIX_CAP_HUD_SELECTIVE_ISOLATION  = (1u << 6), // Must also support 100% verified restoration
    STEREIX_CAP_SCENE_STATE_SIGNALS      = (1u << 7),
    STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE  = (1u << 8), // Set when an optional external interop bridge is active
    STEREIX_CAP_SYNC_SEQUENTIAL          = (1u << 9)  // Adapter supports synchronized sequential two-eye pass
} StereixAdapterCapabilityBits;

// Authoritative Layer 2 scene classification hint
typedef enum StereixAdapterSceneHint {
    STEREIX_SCENE_HINT_UNKNOWN           = 0,
    STEREIX_SCENE_HINT_GAMEPLAY          = 1,
    STEREIX_SCENE_HINT_MAIN_MENU         = 2,
    STEREIX_SCENE_HINT_PAUSE_OR_SETTINGS = 3,
    STEREIX_SCENE_HINT_LOADING           = 4,
    STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE = 5
} StereixAdapterSceneHint;

typedef struct StereixPose6DOF {
    float qx, qy, qz, qw;   // Unit orientation quaternion (OpenXR right-handed: +X right, +Y up, -Z forward)
    float px, py, pz;       // Position in meters in tracking reference space
    uint32_t validFlags;    // bit 0: orientation valid, bit 1: position valid
} StereixPose6DOF;

typedef struct StereixFovTangents {
    float tanLeft;
    float tanRight;
    float tanDown;
    float tanUp;
} StereixFovTangents;

typedef struct StereixAdapterFrameInput {
    uint32_t structSize;
    uint32_t abiVersion;
    uint64_t frameIndex;
    int64_t  predictedDisplayTimeNs;
    StereixPose6DOF headPose;
    StereixPose6DOF eyePose[2];
    StereixFovTangents eyeFov[2];
    StereixPose6DOF handGripPose[2];
    StereixPose6DOF handAimPose[2];
    uint32_t targetEyeIndex;        // 0 = left, 1 = right (used for Tier 2 AER)
    uint32_t requestFirstPerson;    // 1 = request FPP camera attach when available
    uint32_t requestHideOriginalHud;// 1 = hide original PC HUD ONLY if selective isolation+restore is verified
    uint64_t framePoseId;            // Monotonic Pose Ledger ID matching headPose/eyePose/eyeFov
} StereixAdapterFrameInput;

typedef struct StereixAdapterFrameOutput {
    uint32_t structSize;
    uint32_t abiVersion;
    uint32_t activeCapabilities;    // Bitmask of StereixAdapterCapabilityBits currently healthy
    uint32_t sceneHint;             // StereixAdapterSceneHint
    uint32_t originalHudSafelyHidden; // 1 ONLY when selective hide + restoration guarantee succeeded
    uint32_t cameraWriteApplied;    // 1 when 6DOF eye pose was actually applied to the engine camera
    uint32_t activeCameraMode;      // StereixCameraControlMode
    uint64_t renderedPoseId;         // Echoed framePoseId used when engine camera was written (0 if not HMD-driven)
    uint32_t hasAuthoritativeCamera; // 1 when viewMatrix & projection params below are valid for this frame
    uint32_t cameraReversedZ;        // 1 = reverse-Z (1 near, 0 far), 0 = standard-Z
    uint32_t cameraLeftHanded;       // 1 = LH (+Z fwd), 0 = RH (-Z fwd)
    uint32_t cameraFovIsVertical;    // 1 = cameraFovDeg is vertical FOV, 0 = horizontal FOV
    float    cameraFovDeg;           // Effective camera FOV in degrees
    float    cameraNearPlane;        // Effective camera near clip plane in meters
    float    cameraFarPlane;         // Effective camera far clip plane in meters
    float    cameraAspectHint;       // Optional aspect hint (0 = use swapchain width/height)
    float    viewMatrix[16];         // Canonical row-major 4x4 camera View matrix (world -> camera)
} StereixAdapterFrameOutput;

typedef struct StereixAdapterDescriptor {
    uint32_t structSize;
    uint32_t abiVersion;
    char     adapterName[64];
    char     engineFamily[32];      // e.g. "REEngine", "UnrealEngine", "Unity"
    uint32_t supportedCapabilities; // Bitmask of StereixAdapterCapabilityBits
} StereixAdapterDescriptor;

typedef struct IStereixEngineAdapter {
    uint32_t structSize;
    uint32_t abiVersion;
    void*    userContext;

    // Read-only probe: MUST NOT mutate protected executable code or crash host on failure.
    // Returns 1 if adapter is compatible and ready, 0 otherwise.
    int  (*ProbeCapabilities)(void* userContext, StereixAdapterDescriptor* outDesc);

    // Per-frame update invoked from Layer 1 orchestrator. Returns 1 on success.
    int  (*OnFrameUpdate)(void* userContext, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);

    // Mandatory safe restoration hook (restores original HUD, camera, and bones on disable/error/exit).
    void (*RestoreOriginalState)(void* userContext);

    void (*Shutdown)(void* userContext);
} IStereixEngineAdapter;

// Additive C ABI v2 (zero-breakage migration alongside v1 shim & 3-fault session circuit breaker)
#define STEREIX_ADAPTER_ABI_MAJOR 2u
#define STEREIX_ADAPTER_ABI_MINOR 0u
#define STEREIX_IFACE_ENGINE_ADAPTER_V2 "stereix.engine_adapter"

typedef struct StereixInterfaceHeader {
    uint32_t struct_size;
    uint32_t abi_major;
    uint32_t abi_minor;
} StereixInterfaceHeader;

typedef int (*StereixGetInterfaceFn)(const char* id, uint32_t major, uint32_t minor, void** out_iface);

typedef struct IStereixEngineAdapterV2 {
    StereixInterfaceHeader header;
    void* userContext;

    int  (*ProbeCapabilities)(void* userContext, StereixAdapterDescriptor* outDesc);
    int  (*OnFrameUpdate)(void* userContext, const StereixAdapterFrameInput* input, StereixAdapterFrameOutput* output);
    void (*RestoreOriginalState)(void* userContext);
    void (*Shutdown)(void* userContext);

    // Optional synchronized sequential stereo eye callback (freezeSimulation=1 during eye 0 -> eye 1)
    int  (*OnSyncSequentialEyePass)(void* userContext, uint32_t eyeIndex, uint32_t freezeSimulation);
} IStereixEngineAdapterV2;

#ifdef __cplusplus
} // extern "C"
#endif
