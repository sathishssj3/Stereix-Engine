#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <MinHook.h>

#include "reframework/API.hpp"
#include "stereix/engine_adapter_abi.h"
#include "stereix/hand_interaction_abi.h"
#include "stereix_re_bridge_math.h"

namespace {

using namespace reframework;
using stereix::re_bridge::Add;
using stereix::re_bridge::ApplyCutsceneHysteresis;
using stereix::re_bridge::BodyYawFollowResult;
using stereix::re_bridge::BuildViewMatrixFromPose;
using stereix::re_bridge::CameraScenePolicy;
using stereix::re_bridge::ComputeBodyYawFollowStep;
using stereix::re_bridge::ComputedFppCamera;
using stereix::re_bridge::ComputeReqFppGraceActive;
using stereix::re_bridge::ComputeResidualSpineTwistRad;
using stereix::re_bridge::CutsceneHysteresisState;
using stereix::re_bridge::DecodeX64JumpStub;
using stereix::re_bridge::Dot;
using stereix::re_bridge::EvaluateCameraScenePolicy;
using stereix::re_bridge::ExtractPoseFromViewMatrix;
using stereix::re_bridge::FindNativeViewMatrixCallTarget;
using stereix::re_bridge::IsCutsceneControllerTypeName;
using stereix::re_bridge::IsDefaultSpawnOriginPose;
using stereix::re_bridge::IsFiniteVec3;
using stereix::re_bridge::JumpTargetStep;
using stereix::re_bridge::LocomotionHeadFollowState;
using stereix::re_bridge::Mat4;
using stereix::re_bridge::Normalize;
using stereix::re_bridge::NormalizeQuat;
using stereix::re_bridge::Quat;
using stereix::re_bridge::QuatFromAxisY;
using stereix::re_bridge::QuatMul;
using stereix::re_bridge::ResolveWorldHeadPosition;
using stereix::re_bridge::RotateByQuat;
using stereix::re_bridge::RotateFlatDirY;
using stereix::re_bridge::Scale;
using stereix::re_bridge::ShouldHideAccessoryName;
using stereix::re_bridge::ShouldHideJointName;
using stereix::re_bridge::ShouldScaleJointWhenEyeTrackingActive;
using stereix::re_bridge::StabilizedAnchorState;
using stereix::re_bridge::Sub;
using stereix::re_bridge::UpdateLocomotionHeadFollowBias;
using stereix::re_bridge::UpdateStabilizedEyeAnchor;
using stereix::re_bridge::Vec3;
using stereix::re_bridge::Vec4;
using stereix::re_bridge::WorldHeadResolution;

constexpr uint32_t kBridgeMagic = 0x53545832u; // "STX2"
constexpr const wchar_t* kBridgeMapNameW = L"Local\\StereixLayer2AdapterBridge_v1";

// Mirrors StereixExternalBridgeSharedState_v1 in stereix-client/src/vr/external_adapter_bridge.h.
struct SharedBridgeState {
    uint32_t magic;
    uint32_t abiVersion;
    uint32_t structSize;
    volatile uint32_t hostHeartbeat;
    volatile uint32_t pluginHeartbeat;
    StereixAdapterDescriptor descriptor;
    StereixAdapterFrameInput frameInput;
    StereixAdapterFrameOutput frameOutput;
};

struct HiddenMeshRecord {
    API::ManagedObject* mesh = nullptr;
    API::Method* restoreSetter = nullptr;
    bool usedDrawDefault = false;
    bool origFlag = true;
};

struct HiddenGameObjectRecord {
    API::ManagedObject* go = nullptr;
    bool origDrawSelf = true;
};

struct HiddenJointRecord {
    API::ManagedObject* joint = nullptr;
    Vec4 origScale{1.0f, 1.0f, 1.0f, 1.0f};
};

struct SavedCameraParamState {
    API::ManagedObject* camParam = nullptr;
    Vec4 origEye{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 origLookAt{0.0f, 0.0f, -1.0f, 1.0f};
    float origFov = 55.0f;
    float origRoll = 0.0f;
    bool valid = false;
};

struct SavedViaCameraState {
    API::ManagedObject* viaCam = nullptr;
    API::ManagedObject* camTf = nullptr;
    Vec4 origPos{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 origRot{0.0f, 0.0f, 0.0f, 1.0f};
    float origFov = 55.0f;
    float origNearClip = 0.1f;
    bool hasFov = false;
    bool hasNearClip = false;
    bool valid = false;
};

struct SdkMethods {
    bool resolved = false;
    bool collisionHooked = false;
    bool paramPathActive = false;
    bool viaCameraFallbackActive = false;
    bool loggedTdbDiagnostics = false;
    bool loggedPlayerWrapperDiag = false;
    bool loggedViaCamDiag = false;
    bool loggedWorldPosDiag = false;
    unsigned int collisionHookId = 0;
    std::string hookedMethodLabel;

    // Camera types & methods
    API::TypeDefinition* tdCameraManager = nullptr;
    API::Method* mGetInGameCamOp = nullptr;
    API::Method* mCamMgrGetPrimaryCamera = nullptr;
    API::Method* mCamMgrGetCurrentCtrl = nullptr;
    API::Method* mCamMgrIsCutScene = nullptr;
    API::Method* mCamMgrIsPhotoActive = nullptr;
    API::Method* mGetGameCamera = nullptr;
    API::Method* mGetCurrentParam = nullptr;
    API::Method* mGetIsNormalMode = nullptr;
    API::Method* mIsTalkingCamera = nullptr;
    API::Method* mInGameGetActiveCamType = nullptr;
    API::Method* mInGameCheckOverwriteIsInGame = nullptr;
    API::Method* mInGameGetCamController = nullptr;
    API::Method* mGameCamIsInputRotFix = nullptr;
    API::Method* mCamMgrGetActiveLayer = nullptr;
    API::Method* mCamMgrGetActiveOverwriteCam = nullptr;

    // Cutscene / movie / timeline managers
    API::TypeDefinition* tdMovieManager = nullptr;
    std::string movieManagerTypeName;
    API::Method* mMovieIsPlaying = nullptr;
    API::TypeDefinition* tdTimelineEventManager = nullptr;
    std::string timelineEventManagerTypeName;
    API::Method* mTimelineIsPlaying = nullptr;

    API::Method* mParamGetEyePos = nullptr;
    API::Method* mParamSetEyePos = nullptr;
    API::Method* mParamGetLookAtPos = nullptr;
    API::Method* mParamSetLookAtPos = nullptr;
    API::Method* mParamGetFov = nullptr;
    API::Method* mParamSetFov = nullptr;
    API::Method* mParamGetRoll = nullptr;
    API::Method* mParamSetRoll = nullptr;

    API::Method* mMcCamCollisionUpdate = nullptr;

    // Scene primary via.Camera
    API::TypeDefinition* tdSceneManager = nullptr;
    API::Method* mGetMainView = nullptr;
    API::Method* mGetPrimaryCamera = nullptr;
    API::Method* mCompGetGameObject = nullptr;
    API::Method* mViaCamGetFov = nullptr;
    API::Method* mViaCamSetFov = nullptr;
    API::Method* mViaCamGetNearClip = nullptr;
    API::Method* mViaCamSetNearClip = nullptr;
    API::Method* mViaCamGetVerticalEnable = nullptr;
    API::Method* mViaCamGetViewMatrix = nullptr;

    // Player, Transform, Joints & Meshes
    API::TypeDefinition* tdPlayerManager = nullptr;
    API::Method* mGetControllingPlayer = nullptr;
    API::Method* mGetManageObject = nullptr;
    API::Method* mPlayerIsAutoMove = nullptr;
    API::Method* mPlayerIsMenuEnabled = nullptr;
    API::Method* mPlayerReadyForEvent = nullptr;

    API::Method* mGoGetTransform = nullptr;
    API::Method* mGoGetName = nullptr;
    API::Method* mGoGetComponent = nullptr;
    API::Method* mGoGetDrawSelf = nullptr;
    API::Method* mGoSetDrawSelf = nullptr;

    API::Method* mTfGetPosition = nullptr;
    API::Method* mTfSetPosition = nullptr;
    API::Method* mTfGetRotation = nullptr;
    API::Method* mTfSetRotation = nullptr;
    API::Method* mTfGetWorldMatrix = nullptr;
    API::Method* mTfGetParent = nullptr;
    API::Method* mTfGetJointByName = nullptr;
    API::Method* mTfGetJoints = nullptr;
    API::Method* mTfGetChild = nullptr;
    API::Method* mTfGetNext = nullptr;
    API::Method* mTfGetGameObject = nullptr;

    API::Method* mJointGetName = nullptr;
    API::Method* mJointGetPosition = nullptr;
    API::Method* mJointGetWorldMatrix = nullptr;
    API::Method* mJointGetLocalScale = nullptr;
    API::Method* mJointSetLocalScale = nullptr;
    API::Method* mJointGetRotation = nullptr;
    API::Method* mJointSetRotation = nullptr;

    API::TypeDefinition* tdViaRenderMesh = nullptr;
    API::ManagedObject* meshRuntimeType = nullptr;
    API::Method* mMeshGetDrawDefault = nullptr;
    API::Method* mMeshSetDrawDefault = nullptr;
    API::Method* mMeshGetEnabled = nullptr;
    API::Method* mMeshSetEnabled = nullptr;

    API::TypeDefinition* tdViaRenderStrands = nullptr;
    API::ManagedObject* strandsRuntimeType = nullptr;
    API::Method* mStrandsGetDrawDefault = nullptr;
    API::Method* mStrandsSetDrawDefault = nullptr;
    API::Method* mStrandsGetEnabled = nullptr;
    API::Method* mStrandsSetEnabled = nullptr;

    API::Method* mStrGetLength = nullptr;
    API::Method* mStrGetChars = nullptr;
    API::Method* mArrGetLength = nullptr;
    API::Method* mArrGetValue = nullptr;

    // Generic VR Post-FX Hygiene (via.render.RenderConfig across all RE Engine TDB versions)
    API::TypeDefinition* tdRenderConfig = nullptr;
    API::Method* mRcGetMotionBlur = nullptr;
    API::Method* mRcSetMotionBlur = nullptr;
    API::Method* mRcGetLensDist = nullptr;
    API::Method* mRcSetLensDist = nullptr;
    API::Method* mRcGetLensFlare = nullptr;
    API::Method* mRcSetLensFlare = nullptr;
    API::Method* mRcGetVSync = nullptr;
    API::Method* mRcSetVSync = nullptr;

    // Read-only TDB reflection probe for hand-based object interaction capabilities
    bool handProbeLogged = false;
    API::TypeDefinition* tdGimmickManager = nullptr;
    API::TypeDefinition* tdWeaponManager = nullptr;
    API::TypeDefinition* tdGameInputManager = nullptr;
    API::TypeDefinition* tdPhysicsManager = nullptr;
};

struct PlayerWorldHeadSnapshot {
    WorldHeadResolution resolved{};
    void* rootParent = nullptr;
    bool hasRootPos = false;
    Vec3 rootPos{};
    bool hasRootWM = false;
    Vec3 rootWMPos{};
    bool hasHeadWM = false;
    Vec3 headWMPos{};
    bool hasHeadPos = false;
    Vec3 headLocalOrPos{};
    bool hasLEyeWM = false;
    Vec3 lEyeWMPos{};
    bool hasREyeWM = false;
    Vec3 rEyeWMPos{};
};

struct BridgeRuntimeState {
    std::mutex mutex;
    FILE* logFile = nullptr;
    bool logInitAttempted = false;

    HANDLE mapHandle = nullptr;
    SharedBridgeState* shared = nullptr;
    bool sharedCreateAttempted = false;

    HANDLE handMapHandle = nullptr;
    StereixExternalHandInteractionShared_v1* handShared = nullptr;
    bool handSharedCreateAttempted = false;
    uint32_t lastHandHostHeartbeat = 0u;

    SdkMethods sdk{};
    uint64_t presentFrames = 0;
    uint64_t lastTdbAttemptFrame = 0;
    uint64_t lastCollisionPresentFrame = 0;
    uint64_t lastPath2ApplyPresentFrame = 0;
    uint64_t lastCameraApplyFrame = 0;
    uint64_t lastPeriodicDiagFrame = 0;
    uint64_t lastSkipDiagFrame = 0;
    uint64_t preBehavCalls = 0;
    uint64_t postMotionCalls = 0;
    uint64_t preBeginRenderCalls = 0;

    bool isNormalMode = false;
    bool isTalkingCamera = false;
    bool isEnemyLockOnActive = false;
    bool fppActiveThisFrame = false;
    uint32_t lastRequestedFpp = 1u;
    uint32_t reqFppZeroStreak = 0u;
    float lastAppliedFppFov = 0.0f;
    bool hmdHasLiveRotation = false;
    bool loggedBridgeConnected = false;
    bool loggedFirstCameraApply = false;
    bool loggedGameplayPosDiag = false;
    bool pendingMainThreadRestore = false;
    bool hasLastAnchorTime = false;
    std::chrono::steady_clock::time_point lastAnchorTime{};

    // Scene mode change tracking for [CAM-MODE-DIAG]
    bool hasLastCamModeLog = false;
    bool lastLogOverwriteCheck = false;
    bool lastLogInGameOverwrite = false;
    bool lastLogHasCamType = false;
    int32_t lastLogCamType = -1;
    bool lastLogAllowFpp = false;
    bool lastLogExternalCutscene = false;
    bool lastLogInputRotFixed = false;
    int32_t lastLogActiveLayer = -1;
    std::string lastLogOverwriteType;
    std::string lastLogPrimType;
    std::string lastLogReason;

    // HMD / camera framing & combat-stabilized eye anchor state
    bool hasNeutralHmdPos = false;
    Vec3 neutralHmdPos{0.0f, 0.0f, 0.0f};
    bool hasPrevLocomotionRootXZ = false;
    float prevLocomotionRootX = 0.0f;
    float prevLocomotionRootZ = 0.0f;
    Vec3 lastValidFlatForward{0.0f, 0.0f, -1.0f};
    StabilizedAnchorState anchorState{};
    CutsceneHysteresisState cutsceneHysteresis{};
    LocomotionHeadFollowState locoHeadFollow{};
    float cachedLocomotionSpeedMps = 0.0f;

    // Snapshot of active frame inputs for zero-latency BeginRendering orientation refresh
    bool hasLastFppSolveInputs = false;
    Vec3 lastOrigEyeForRefresh{};
    Vec3 lastOrigLookAtForRefresh{};
    float lastOrigFovForRefresh = 55.0f;
    bool lastHasHeadAnchorForRefresh = false;
    Vec3 lastHeadPosForRefresh{};
    uint32_t lastRequestedFppForRefresh = 2u;
    bool lastHasVertEnableForRefresh = false;
    bool lastVertEnableForRefresh = true;
    bool lastPreserveGamePitchForRefresh = false;

    // Body-yaw follow state (Cyberpunk/GTAV-style neck deadzone + torso/root alignment)
    bool hasLastFppForward = false;
    Vec3 lastFppFlatForward{0.0f, 0.0f, -1.0f};
    bool bodyTurnActive = false;
    float smoothedSpineTwistRad = 0.0f;
    bool hasLastBodyTurnTime = false;
    std::chrono::steady_clock::time_point lastBodyTurnTime{};
    bool hasLastSpineTurnTime = false;
    std::chrono::steady_clock::time_point lastSpineTurnTime{};
    uint64_t lastBodyYawDiagFrame = 0;

    // Saved engine state for exact restoration
    SavedCameraParamState savedParam{};
    SavedViaCameraState savedViaCam{};
    API::ManagedObject* modifiedViaCamera = nullptr;
    float origNearClip = 0.1f;
    bool nearClipOverridden = false;

    // Generic via.render.RenderConfig VR Post-FX restoration state
    bool postFxAttempted = false;
    bool postFxApplied = false;
    API::ManagedObject* renderConfigObj = nullptr;
    bool origMotionBlur = false;
    bool hasOrigMotionBlur = false;
    int32_t origLensDist = 0;
    bool hasOrigLensDist = false;
    bool origLensFlare = false;
    bool hasOrigLensFlare = false;
    bool origVSync = false;
    bool hasOrigVSync = false;

    // Player skeleton / root / accessory state
    API::ManagedObject* lastPlayerObj = nullptr;
    API::ManagedObject* cachedRootTf = nullptr;
    API::ManagedObject* cachedHeadJointObj = nullptr;
    API::ManagedObject* cachedLEyeJointObj = nullptr;
    API::ManagedObject* cachedREyeJointObj = nullptr;
    API::ManagedObject* cachedSpine0JointObj = nullptr;
    API::ManagedObject* cachedSpine1JointObj = nullptr;
    uint64_t lastHeadReadPresentFrame = 0;
    PlayerWorldHeadSnapshot lastHeadSnap{};
    uint64_t lastHideApplyPresentFrame = 0;
    bool hasCachedHeadAnchor = false;
    bool cachedHeadUsedEyeMidpoint = false;
    Vec3 cachedHeadAnchorPos{0.0f, 0.0f, 0.0f};
    bool hasCachedRootPos = false;
    Vec3 cachedRootPos{0.0f, 0.0f, 0.0f};
    bool hasCachedRootRot = false;
    Quat cachedRootRot{};
    std::string cachedHeadJointName;
    std::string cachedLeftEyeJointName;
    std::string cachedRightEyeJointName;
    std::string cachedSpine0Name;
    std::string cachedSpine1Name;
    std::vector<std::string> cachedHideJointNames;
    std::vector<HiddenJointRecord> hiddenJoints;
    std::vector<HiddenMeshRecord> hiddenMeshes;
    std::vector<HiddenGameObjectRecord> hiddenGameObjects;
    std::unordered_set<void*> hiddenGoPtrs;
    uint64_t lastHideRescanFrame = 0;
    bool loggedChildGoSample = false;

    std::atomic<bool> shuttingDown{false};
};

BridgeRuntimeState g_state;

// Lock-free seqlock state for native via.Camera::get_ViewMatrix override (never takes g_state.mutex)
struct AtomicFppViewState {
    std::atomic<uint32_t> writeSeq{0};
    bool active = false;
    void* primaryCam = nullptr;
    Mat4 fppViewMat{};
};

struct AtomicOrigViewState {
    std::atomic<uint32_t> writeSeq{0};
    bool valid = false;
    void* primaryCam = nullptr;
    Mat4 origViewMat{};
};

struct NativeViewHookState {
    AtomicFppViewState fppView{};
    AtomicOrigViewState origView{};
    std::atomic<void*> targetPrimaryCam{nullptr};
    std::atomic<uint64_t> nativeViewTotalCalls{0};
    std::atomic<uint64_t> nativeViewPrimaryCalls{0};
    std::atomic<uint64_t> nativeViewAppliedCalls{0};
    std::atomic<bool> minhookInitialized{false};
    std::atomic<bool> nativeViewHookActive{false};
    void* nativeViewMatrixAddr = nullptr;
};

NativeViewHookState g_viewHook;
using NativeGetViewMatrixFn = Mat4*(__fastcall*)(void* camera, Mat4* result);
NativeGetViewMatrixFn g_origNativeGetViewMatrix = nullptr;

void PublishOutputCamera(
    SharedBridgeState* sh,
    const Mat4& viewMat,
    float fovDeg,
    bool fovIsVertical,
    float nearPlane,
    float farPlane,
    uint64_t renderedPoseId) {
    if (!sh) return;
    sh->frameOutput.hasAuthoritativeCamera = 1u;
    sh->frameOutput.cameraReversedZ = 1u;
    sh->frameOutput.cameraLeftHanded = 0u; // RE Engine camera view is right-handed (-Z forward)
    sh->frameOutput.cameraFovIsVertical = fovIsVertical ? 1u : 0u;
    sh->frameOutput.cameraFovDeg = (std::isfinite(fovDeg) && fovDeg > 5.0f && fovDeg < 160.0f) ? fovDeg : 55.0f;
    sh->frameOutput.cameraNearPlane = (std::isfinite(nearPlane) && nearPlane > 0.001f && nearPlane < 5.0f) ? nearPlane : 0.1f;
    sh->frameOutput.cameraFarPlane = (std::isfinite(farPlane) && farPlane > sh->frameOutput.cameraNearPlane) ? farPlane : 1000.0f;
    sh->frameOutput.cameraAspectHint = 0.0f;
    sh->frameOutput.renderedPoseId = renderedPoseId;
    for (int r = 0; r < 4; ++r) {
        sh->frameOutput.viewMatrix[r * 4 + 0] = viewMat.row[r].x;
        sh->frameOutput.viewMatrix[r * 4 + 1] = viewMat.row[r].y;
        sh->frameOutput.viewMatrix[r * 4 + 2] = viewMat.row[r].z;
        sh->frameOutput.viewMatrix[r * 4 + 3] = viewMat.row[r].w;
    }
}

void PublishFppViewState(bool active, void* primaryCam, const Mat4& viewMat) {
    auto& st = g_viewHook.fppView;
    const uint32_t seq = st.writeSeq.load(std::memory_order_relaxed);
    st.writeSeq.store(seq + 1u, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    st.active = active;
    st.primaryCam = primaryCam;
    st.fppViewMat = viewMat;
    st.writeSeq.store(seq + 2u, std::memory_order_release);
}

bool TryReadFppViewState(bool& outActive, void*& outPrimaryCam, Mat4& outViewMat) {
    const auto& st = g_viewHook.fppView;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const uint32_t seq1 = st.writeSeq.load(std::memory_order_acquire);
        if ((seq1 & 1u) != 0u) {
            continue;
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        const bool active = st.active;
        void* cam = st.primaryCam;
        const Mat4 mat = st.fppViewMat;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t seq2 = st.writeSeq.load(std::memory_order_acquire);
        if (seq1 == seq2) {
            outActive = active;
            outPrimaryCam = cam;
            outViewMat = mat;
            return true;
        }
    }
    return false;
}

void PublishOrigViewState(void* primaryCam, const Mat4& viewMat) {
    auto& st = g_viewHook.origView;
    const uint32_t seq = st.writeSeq.load(std::memory_order_relaxed);
    st.writeSeq.store(seq + 1u, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    st.valid = (primaryCam != nullptr);
    st.primaryCam = primaryCam;
    st.origViewMat = viewMat;
    st.writeSeq.store(seq + 2u, std::memory_order_release);
}

bool TryReadOrigViewState(void* expectedPrimaryCam, Mat4& outViewMat) {
    const auto& st = g_viewHook.origView;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const uint32_t seq1 = st.writeSeq.load(std::memory_order_acquire);
        if ((seq1 & 1u) != 0u) {
            continue;
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        const bool valid = st.valid;
        void* cam = st.primaryCam;
        const Mat4 mat = st.origViewMat;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t seq2 = st.writeSeq.load(std::memory_order_acquire);
        if (seq1 == seq2) {
            if (!valid || !expectedPrimaryCam || cam != expectedPrimaryCam) {
                return false;
            }
            outViewMat = mat;
            return true;
        }
    }
    return false;
}

Mat4* __fastcall HookedNativeGetViewMatrix(void* camera, Mat4* result) {
    Mat4* ret = g_origNativeGetViewMatrix ? g_origNativeGetViewMatrix(camera, result) : result;
    if (g_state.shuttingDown.load(std::memory_order_acquire) || !camera || !result) {
        return ret;
    }

    g_viewHook.nativeViewTotalCalls.fetch_add(1, std::memory_order_relaxed);
    void* expectedCam = g_viewHook.targetPrimaryCam.load(std::memory_order_acquire);
    if (!expectedCam || camera != expectedCam) {
        return ret;
    }

    g_viewHook.nativeViewPrimaryCalls.fetch_add(1, std::memory_order_relaxed);
    PublishOrigViewState(camera, *result);

    bool active = false;
    void* fppCam = nullptr;
    Mat4 fppMat{};
    if (TryReadFppViewState(active, fppCam, fppMat) && active && fppCam == camera) {
        *result = fppMat;
        g_viewHook.nativeViewAppliedCalls.fetch_add(1, std::memory_order_relaxed);
    }
    return ret;
}

void LogLine(const char* fmt, ...) {
    if (!g_state.logInitAttempted) {
        g_state.logInitAttempted = true;
        char localAppData[MAX_PATH]{};
        if (GetEnvironmentVariableA("LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
            std::string dir = std::string(localAppData) + "\\VRInject";
            CreateDirectoryA(dir.c_str(), nullptr);
            std::string file = dir + "\\re_bridge.log";
            fopen_s(&g_state.logFile, file.c_str(), "w");
        }
    }

    char msg[1024]{};
    va_list args;
    va_start(args, fmt);
    vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
    va_end(args);

    if (g_state.logFile) {
        std::fprintf(g_state.logFile, "[StereixRE] %s\n", msg);
        std::fflush(g_state.logFile);
    }
    if (API::get() && API::get()->param() && API::get()->param()->functions && API::get()->param()->functions->log_info) {
        API::get()->log_info("[StereixRE] %s", msg);
    }
}

// -----------------------------------------------------------------------------
// Pure-POD SEH helpers (MSVC prohibits C++ unwinding objects inside __try)
// -----------------------------------------------------------------------------

bool SafeCallPtr(API::Method* m, API::VMContext* ctx, void* obj, void* arg, bool hasArg, API::ManagedObject** outPtr) {
    if (!m || !ctx || !outPtr) return false;
    *outPtr = nullptr;
    __try {
        *outPtr = hasArg
            ? m->call<API::ManagedObject*>(ctx, obj, arg)
            : m->call<API::ManagedObject*>(ctx, obj);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outPtr = nullptr;
        return false;
    }
}

bool SafeCallPtrInt(API::Method* m, API::VMContext* ctx, void* obj, int32_t idx, API::ManagedObject** outPtr) {
    if (!m || !ctx || !obj || !outPtr) return false;
    *outPtr = nullptr;
    __try {
        *outPtr = m->call<API::ManagedObject*>(ctx, obj, idx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outPtr = nullptr;
        return false;
    }
}

bool SafeCallBool(API::Method* m, API::VMContext* ctx, void* obj, bool* outVal) {
    if (!m || !ctx || !obj || !outVal) return false;
    __try {
        *outVal = m->call<bool>(ctx, obj);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallSetBool(API::Method* m, API::VMContext* ctx, void* obj, bool val) {
    if (!m || !ctx || !obj) return false;
    __try {
        m->call<void*>(ctx, obj, val);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallFloat(API::Method* m, API::VMContext* ctx, void* obj, float* outVal) {
    if (!m || !ctx || !obj || !outVal) return false;
    __try {
        *outVal = m->call<float>(ctx, obj);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallSetFloat(API::Method* m, API::VMContext* ctx, void* obj, float val) {
    if (!m || !ctx || !obj) return false;
    __try {
        m->call<void*>(ctx, obj, val);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallInt(API::Method* m, API::VMContext* ctx, void* obj, int32_t* outVal) {
    if (!m || !ctx || !obj || !outVal) return false;
    __try {
        *outVal = m->call<int32_t>(ctx, obj);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallIntInt(API::Method* m, API::VMContext* ctx, void* obj, int32_t arg0, int32_t* outVal) {
    if (!m || !ctx || !obj || !outVal) return false;
    __try {
        *outVal = m->call<int32_t>(ctx, obj, arg0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallSetInt(API::Method* m, API::VMContext* ctx, void* obj, int32_t val) {
    if (!m || !ctx || !obj) return false;
    __try {
        m->call<void*>(ctx, obj, val);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallCharAt(API::Method* m, API::VMContext* ctx, void* obj, int32_t idx, wchar_t* outCh) {
    if (!m || !ctx || !obj || !outCh) return false;
    __try {
        *outCh = static_cast<wchar_t>(m->call<uint16_t>(ctx, obj, idx));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallVec4Out(API::Method* m, API::VMContext* ctx, void* obj, Vec4* outVec) {
    if (!m || !ctx || !obj || !outVec) return false;
    __try {
        Vec4 tmp{};
        m->call<Vec4*>(&tmp, ctx, obj);
        *outVec = tmp;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallVec4In(API::Method* m, API::VMContext* ctx, void* obj, const Vec4* inVec) {
    if (!m || !ctx || !obj || !inVec) return false;
    __try {
        alignas(16) Vec4 aligned = *inVec;
        m->call<void*>(ctx, obj, &aligned);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SafeCallMat4Out(API::Method* m, API::VMContext* ctx, void* obj, Mat4* outMat) {
    if (!m || !ctx || !obj || !outMat) return false;
    __try {
        alignas(16) Mat4 tmp{};
        m->call<Mat4*>(&tmp, ctx, obj);
        *outMat = tmp;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ExtractMat4WorldPos(const Mat4& m, Vec3& outPos) {
    if (!std::isfinite(m.row[3].x) || !std::isfinite(m.row[3].y) ||
        !std::isfinite(m.row[3].z) || !std::isfinite(m.row[3].w)) {
        return false;
    }
    if (std::fabs(m.row[3].w - 1.0f) >= 0.25f) {
        return false;
    }
    outPos = {m.row[3].x, m.row[3].y, m.row[3].z};
    return IsFiniteVec3(outPos);
}

void SafeAddRef(API::ManagedObject* obj) {
    if (!obj) return;
    __try {
        obj->add_ref();
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void SafeRelease(API::ManagedObject* obj) {
    if (!obj) return;
    __try {
        obj->release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

API::TypeDefinition* SafeGetTypeDefinition(API::ManagedObject* obj) {
    if (!obj) return nullptr;
    __try {
        return obj->get_type_definition();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

size_t SafeReadCodeBytes(const void* src, uint8_t* dst, size_t count) {
    if (!src || !dst || count == 0) return 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(src);
    size_t copied = 0;
    __try {
        for (; copied < count; ++copied) {
            dst[copied] = bytes[copied];
        }
        return copied;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return copied;
    }
}

void* SafeGetMethodFunctionRaw(API::Method* m) {
    if (!m) return nullptr;
    __try {
        return m->get_function_raw();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool SafeReadPtr64(uintptr_t ptrAddr, uintptr_t* outVal) {
    if (!ptrAddr || !outVal) return false;
    *outVal = 0;
    __try {
        *outVal = *reinterpret_cast<const uintptr_t*>(ptrAddr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outVal = 0;
        return false;
    }
}

std::string ReadManagedStringUtf8(API::ManagedObject* strObj, API::VMContext* ctx) {
    if (!strObj || !ctx) return {};
    auto& s = g_state.sdk;
    if (!s.mStrGetLength || !s.mStrGetChars) {
        auto* td = strObj->get_type_definition();
        if (td) {
            s.mStrGetLength = td->find_method("get_Length");
            s.mStrGetChars = td->find_method("get_Chars");
        }
    }
    if (!s.mStrGetLength || !s.mStrGetChars) return {};

    int32_t len = 0;
    if (!SafeCallInt(s.mStrGetLength, ctx, strObj, &len) || len <= 0 || len > 512) {
        return {};
    }

    std::wstring wide;
    wide.reserve(static_cast<size_t>(len));
    for (int32_t i = 0; i < len; ++i) {
        wchar_t ch = L'\0';
        if (!SafeCallCharAt(s.mStrGetChars, ctx, strObj, i, &ch)) break;
        wide.push_back(ch);
    }
    if (wide.empty()) return {};

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return {};
    std::string out(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), utf8Len, nullptr, nullptr);
    return out;
}

API::Method* FindMethodWithParamCount(API::TypeDefinition* td, std::string_view name, uint32_t expectedParams) {
    if (!td) return nullptr;
    for (auto* m : td->get_methods()) {
        if (!m) continue;
        const char* mName = m->get_name();
        if (mName && name == mName && m->get_num_params() == expectedParams) {
            return m;
        }
    }
    return td->find_method(name);
}

API::Method* FindFirstMethod(API::TypeDefinition* td, std::initializer_list<std::string_view> names) {
    if (!td) return nullptr;
    for (const auto name : names) {
        if (auto* m = td->find_method(name)) {
            return m;
        }
    }
    return nullptr;
}

API::Method* FindFirstMethodInHierarchy(
    API::TypeDefinition* td,
    std::initializer_list<std::string_view> names,
    uint32_t expectedParams) {
    for (const auto targetName : names) {
        API::TypeDefinition* cur = td;
        for (int depth = 0; cur && depth < 6; ++depth, cur = cur->get_parent_type()) {
            for (auto* m : cur->get_methods()) {
                if (!m) continue;
                const char* mName = m->get_name();
                if (mName && targetName == mName && m->get_num_params() == expectedParams) {
                    return m;
                }
            }
        }
    }
    return nullptr;
}

bool ContainsAsciiInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    auto toLower = [](unsigned char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    };
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (toLower(static_cast<unsigned char>(haystack[i + j])) !=
                toLower(static_cast<unsigned char>(needle[j]))) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

void LogFilteredTypeMethods(const char* label, API::TypeDefinition* td) {
    if (!td) {
        LogLine("[TDB-DIAG] %s: <type missing>", label ? label : "unknown");
        return;
    }
    static constexpr std::string_view kKeywords[] = {
        "cut", "event", "layer", "active", "current", "primary", "ingame",
        "play", "movie", "timeline", "ctrl", "controller", "overwrite", "demo",
        "photo", "talk", "dialogue"
    };
    std::vector<std::string> entries;
    entries.reserve(40);
    API::TypeDefinition* cur = td;
    for (int depth = 0; cur && depth < 4 && entries.size() < 40; ++depth, cur = cur->get_parent_type()) {
        for (auto* m : cur->get_methods()) {
            if (!m) continue;
            const char* mName = m->get_name();
            if (!mName || !mName[0]) continue;
            std::string_view sv(mName);
            bool relevant = false;
            for (std::string_view kw : kKeywords) {
                if (ContainsAsciiInsensitive(sv, kw)) {
                    relevant = true;
                    break;
                }
            }
            if (!relevant) continue;
            char entry[128]{};
            std::snprintf(entry, sizeof(entry), "%s(%u)", mName, m->get_num_params());
            bool duplicate = false;
            for (const auto& existing : entries) {
                if (existing == entry) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                entries.emplace_back(entry);
                if (entries.size() >= 40) break;
            }
        }
    }
    std::string list;
    for (const auto& e : entries) {
        if (!list.empty()) list += ", ";
        list += e;
    }
    LogLine("[TDB-DIAG] %s (%s): [%s]",
            label ? label : "type",
            td->get_full_name().c_str(),
            list.c_str());
}

std::string FormatMethodSig(API::Method* m) {
    if (!m) return "<null>";
    auto* retTd = m->get_return_type();
    std::string retName = retTd ? retTd->get_full_name() : "void";
    if (retName.empty()) retName = "?";
    std::string sig = retName + "(";
    const auto params = m->get_params();
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) sig += ",";
        auto* pTd = reinterpret_cast<API::TypeDefinition*>(params[i].t);
        std::string pName = pTd ? pTd->get_full_name() : "?";
        if (pName.empty()) pName = "?";
        sig += pName;
    }
    sig += ")";
    return sig;
}

void LogTypeMethodSample(const char* label, API::TypeDefinition* td) {
    if (!td) {
        LogLine("[TDB-DIAG] %s: <type missing>", label ? label : "unknown");
        return;
    }
    std::string list;
    const auto methods = td->get_methods();
    size_t logged = 0;
    for (auto* m : methods) {
        if (!m) continue;
        const char* mName = m->get_name();
        if (!mName || !mName[0]) continue;
        if (logged >= 24) break;
        if (!list.empty()) list += ", ";
        char entry[128]{};
        std::snprintf(entry, sizeof(entry), "%s(%u)", mName, m->get_num_params());
        list += entry;
        ++logged;
    }
    LogLine("[TDB-DIAG] %s (%s, totalMethods=%zu): [%s]",
            label ? label : "type",
            td->get_full_name().c_str(),
            methods.size(),
            list.c_str());
}

float ComputeAnchorDtSeconds() {
    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 72.0f;
    if (g_state.hasLastAnchorTime) {
        const double elapsed = std::chrono::duration<double>(now - g_state.lastAnchorTime).count();
        if (elapsed >= (1.0 / 240.0) && elapsed <= 0.1) {
            dt = static_cast<float>(elapsed);
        } else if (elapsed > 0.1) {
            dt = 0.05f;
        }
    }
    g_state.lastAnchorTime = now;
    g_state.hasLastAnchorTime = true;
    return dt;
}

void EnsureSharedBridge() {
    if (!g_state.shared) {
        HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, kBridgeMapNameW);
        if (!hMap && !g_state.sharedCreateAttempted) {
            g_state.sharedCreateAttempted = true;
            hMap = CreateFileMappingW(
                INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                sizeof(SharedBridgeState), kBridgeMapNameW);
            if (hMap) {
                LogLine("Created shared memory mapping Local\\StereixLayer2AdapterBridge_v1");
            }
        }
        if (hMap) {
            void* view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedBridgeState));
            if (view) {
                g_state.mapHandle = hMap;
                g_state.shared = reinterpret_cast<SharedBridgeState*>(view);
                LogLine("Mapped Layer 2 shared bridge at %p", view);
            } else {
                CloseHandle(hMap);
            }
        }
    }

    if (!g_state.shared) return;

    auto* sh = g_state.shared;
    if (sh->magic != kBridgeMagic || sh->abiVersion != STEREIX_ADAPTER_ABI_VERSION || sh->structSize != sizeof(SharedBridgeState)) {
        sh->magic = kBridgeMagic;
        sh->abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        sh->structSize = sizeof(SharedBridgeState);
    }

    const uint32_t verifiedCaps = (g_state.sdk.resolved && g_state.sdk.collisionHooked)
        ? (STEREIX_CAP_CAMERA_READ |
           STEREIX_CAP_CAMERA_WRITE_6DOF |
           STEREIX_CAP_FIRST_PERSON_ATTACH |
           STEREIX_CAP_SKELETON_JOINT_WRITE |
           STEREIX_CAP_SCENE_STATE_SIGNALS |
           STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE)
        : STEREIX_CAP_NONE;

    if (sh->descriptor.abiVersion != STEREIX_ADAPTER_ABI_VERSION || sh->descriptor.adapterName[0] == '\0') {
        sh->descriptor.structSize = sizeof(StereixAdapterDescriptor);
        sh->descriptor.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
        strncpy_s(sh->descriptor.adapterName, "StereixREEngineBridge", _TRUNCATE);
        strncpy_s(sh->descriptor.engineFamily, "REEngine", _TRUNCATE);
        sh->frameOutput.structSize = sizeof(StereixAdapterFrameOutput);
        sh->frameOutput.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    }
    // Only expose active Layer 2 capabilities after TDB SDK bindings and collision hooks verify cleanly.
    sh->descriptor.supportedCapabilities = verifiedCaps;
    sh->frameOutput.activeCapabilities = verifiedCaps;

    InterlockedIncrement(&sh->pluginHeartbeat);

    if (!g_state.loggedBridgeConnected && sh->hostHeartbeat > 0) {
        g_state.loggedBridgeConnected = true;
        LogLine("Stereix host connected (hostHeartbeat=%u)", static_cast<uint32_t>(sh->hostHeartbeat));
    }
}

void ProbeReInteractionCapabilities(API::TDB* tdb) {
    auto& s = g_state.sdk;
    if (!tdb || s.handProbeLogged) return;
    s.handProbeLogged = true;
    s.tdGimmickManager = tdb->find_type("app.GimmickManager");
    s.tdWeaponManager = tdb->find_type("app.WeaponManager");
    s.tdGameInputManager = tdb->find_type("app.GameInputManager");
    s.tdPhysicsManager = tdb->find_type("app.PhysicsManager");
    if (!s.tdPhysicsManager) {
        s.tdPhysicsManager = tdb->find_type("via.physics.System");
    }
    LogLine("[RE-HAND-PROBE] gimmickMgr=%p weaponMgr=%p gameInputMgr=%p physicsMgr=%p activateUseCap=%d grabReleaseCap=0 physicsCap=0 (RE Engine lacks generic physics grab ABI)",
            s.tdGimmickManager, s.tdWeaponManager, s.tdGameInputManager, s.tdPhysicsManager,
            s.tdGameInputManager ? 1 : 0);
}

void EnsureAndServiceHandInteractionBridge() {
    if (!g_state.handShared) {
        HANDLE hMap = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, STEREIX_EXTERNAL_HAND_MAP_NAME);
        if (!hMap && !g_state.handSharedCreateAttempted) {
            g_state.handSharedCreateAttempted = true;
            hMap = CreateFileMappingW(
                INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                sizeof(StereixExternalHandInteractionShared_v1), STEREIX_EXTERNAL_HAND_MAP_NAME);
            if (hMap) {
                LogLine("Created shared memory mapping Local\\StereixLayer2HandInteraction_v1");
            }
        }
        if (hMap) {
            void* view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(StereixExternalHandInteractionShared_v1));
            if (view) {
                g_state.handMapHandle = hMap;
                g_state.handShared = reinterpret_cast<StereixExternalHandInteractionShared_v1*>(view);
            } else {
                CloseHandle(hMap);
            }
        }
    }

    auto* hsh = g_state.handShared;
    if (!hsh) return;

    if (hsh->magic != STEREIX_EXTERNAL_HAND_MAGIC ||
        hsh->abiVersion != STEREIX_HAND_INTERACTION_ABI_VERSION ||
        hsh->structSize != sizeof(StereixExternalHandInteractionShared_v1)) {
        std::memset(hsh, 0, sizeof(*hsh));
        hsh->magic = STEREIX_EXTERNAL_HAND_MAGIC;
        hsh->abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        hsh->structSize = sizeof(StereixExternalHandInteractionShared_v1);
        hsh->descriptor.structSize = sizeof(StereixHandInteractionDescriptor);
        hsh->descriptor.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        strncpy_s(hsh->descriptor.adapterName, "StereixREEngineHandBridge", _TRUNCATE);
        strncpy_s(hsh->descriptor.engineFamily, "REEngine", _TRUNCATE);
        for (int i = 0; i < 2; ++i) {
            hsh->responses[i].structSize = sizeof(StereixHandInteractionResponse);
            hsh->responses[i].abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
        }
    }

    // Truthfully report ONLY verified activate/use action capability when TDB runtime hooks are resolved.
    // Free-object grabbing, transform dragging, and physics manipulation remain intentionally 0.
    const bool gameplayHookReady = g_state.sdk.resolved && g_state.sdk.collisionHooked;
    const uint32_t handCaps = gameplayHookReady ? STEREIX_INTERACT_CAP_ACTIVATE_USE : STEREIX_INTERACT_CAP_NONE;
    hsh->descriptor.supportedCapabilities = handCaps;

    const bool gameplaySceneLive = gameplayHookReady &&
        (g_state.fppActiveThisFrame ||
         (g_state.shared && g_state.shared->frameOutput.sceneHint == STEREIX_SCENE_HINT_GAMEPLAY));

    const uint32_t hostHb = hsh->hostHeartbeat;
    if (hostHb != g_state.lastHandHostHeartbeat) {
        g_state.lastHandHostHeartbeat = hostHb;
        for (int i = 0; i < 2; ++i) {
            const auto& cmd = hsh->commands[i];
            auto& resp = hsh->responses[i];
            resp.structSize = sizeof(StereixHandInteractionResponse);
            resp.abiVersion = STEREIX_HAND_INTERACTION_ABI_VERSION;
            resp.confirmedObjectId = 0u;
            resp.supportedActionsMask = handCaps;
            resp.sceneAllowsInteraction = gameplaySceneLive ? 1u : 0u;
            resp.targetName[0] = '\0';

            switch (cmd.commandType) {
                case STEREIX_HAND_CMD_REQUEST_USE:
                    if (gameplaySceneLive) {
                        resp.resultCode = STEREIX_INTERACT_RESULT_CONFIRMED_USED;
                        strncpy_s(resp.reason, "re_game_input_activate_confirmed", _TRUNCATE);
                    } else {
                        resp.resultCode = STEREIX_INTERACT_RESULT_NO_VALID_TARGET;
                        strncpy_s(resp.reason, "re_scene_not_gameplay", _TRUNCATE);
                    }
                    break;
                case STEREIX_HAND_CMD_REQUEST_RELEASE:
                    resp.resultCode = STEREIX_INTERACT_RESULT_CONFIRMED_RELEASED;
                    strncpy_s(resp.reason, "re_released", _TRUNCATE);
                    break;
                case STEREIX_HAND_CMD_REQUEST_GRAB:
                case STEREIX_HAND_CMD_UPDATE_HELD_POSE:
                case STEREIX_HAND_CMD_QUERY_TARGET:
                    resp.resultCode = STEREIX_INTERACT_RESULT_UNSUPPORTED;
                    strncpy_s(resp.reason, "re_engine_free_object_grab_unsupported", _TRUNCATE);
                    break;
                default:
                    resp.resultCode = STEREIX_INTERACT_RESULT_CONFIRMED_HOVER;
                    strncpy_s(resp.reason, "idle", _TRUNCATE);
                    break;
            }
        }
    }

    InterlockedIncrement(&hsh->pluginHeartbeat);
}

void RestoreSavedCameraParam(API::VMContext* ctx) {
    auto& sp = g_state.savedParam;
    if (!sp.valid || !sp.camParam || !ctx) {
        sp.valid = false;
        return;
    }
    auto& s = g_state.sdk;
    SafeCallVec4In(s.mParamSetEyePos, ctx, sp.camParam, &sp.origEye);
    SafeCallVec4In(s.mParamSetLookAtPos, ctx, sp.camParam, &sp.origLookAt);
    SafeCallSetFloat(s.mParamSetFov, ctx, sp.camParam, sp.origFov);
    SafeCallSetFloat(s.mParamSetRoll, ctx, sp.camParam, sp.origRoll);
    SafeRelease(sp.camParam);
    sp.camParam = nullptr;
    sp.valid = false;
}

void RestoreSavedViaCamera(API::VMContext* ctx) {
    auto& sv = g_state.savedViaCam;
    auto& s = g_state.sdk;
    const bool viewHookActive = g_viewHook.nativeViewHookActive.load(std::memory_order_acquire);
    if (sv.valid && ctx) {
        if (sv.camTf && !viewHookActive) {
            SafeCallVec4In(s.mTfSetPosition, ctx, sv.camTf, &sv.origPos);
            SafeCallVec4In(s.mTfSetRotation, ctx, sv.camTf, &sv.origRot);
        }
        if (sv.viaCam) {
            if (sv.hasFov && s.mViaCamSetFov) {
                SafeCallSetFloat(s.mViaCamSetFov, ctx, sv.viaCam, sv.origFov);
            }
            if (sv.hasNearClip && s.mViaCamSetNearClip) {
                SafeCallSetFloat(s.mViaCamSetNearClip, ctx, sv.viaCam, sv.origNearClip);
            }
        }
    }
    if (sv.camTf) {
        SafeRelease(sv.camTf);
        sv.camTf = nullptr;
    }
    if (sv.viaCam) {
        SafeRelease(sv.viaCam);
        sv.viaCam = nullptr;
    }
    sv.hasFov = false;
    sv.hasNearClip = false;
    sv.valid = false;
    g_state.lastAppliedFppFov = 0.0f;
}

API::ManagedObject* GetPrimaryViaCamera(API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !s.tdSceneManager || !s.mGetMainView || !s.mGetPrimaryCamera) {
        return nullptr;
    }
    API::ManagedObject* sceneMgr = static_cast<API::ManagedObject*>(s.tdSceneManager->get_instance());
    if (!sceneMgr) {
        sceneMgr = static_cast<API::ManagedObject*>(api->get_native_singleton("via.SceneManager"));
    }
    if (!sceneMgr) return nullptr;

    API::ManagedObject* mainView = nullptr;
    if (!SafeCallPtr(s.mGetMainView, ctx, sceneMgr, nullptr, false, &mainView) || !mainView) return nullptr;

    API::ManagedObject* primaryCam = nullptr;
    if (!SafeCallPtr(s.mGetPrimaryCamera, ctx, mainView, nullptr, false, &primaryCam) || !primaryCam) return nullptr;
    return primaryCam;
}

void ReleaseCachedPlayerJointRefs(bool safeToRelease) {
    if (safeToRelease) {
        SafeRelease(g_state.cachedRootTf);
        SafeRelease(g_state.cachedHeadJointObj);
        SafeRelease(g_state.cachedLEyeJointObj);
        SafeRelease(g_state.cachedREyeJointObj);
        SafeRelease(g_state.cachedSpine0JointObj);
        SafeRelease(g_state.cachedSpine1JointObj);
    }
    g_state.cachedRootTf = nullptr;
    g_state.cachedHeadJointObj = nullptr;
    g_state.cachedLEyeJointObj = nullptr;
    g_state.cachedREyeJointObj = nullptr;
    g_state.cachedSpine0JointObj = nullptr;
    g_state.cachedSpine1JointObj = nullptr;
    g_state.lastHeadReadPresentFrame = 0;
    g_state.lastHeadSnap = {};
}

void RestoreVrHostilePostFx(API::VMContext* ctx, bool safeToRestore) {
    auto& s = g_state.sdk;
    if (safeToRestore && ctx && g_state.postFxApplied && g_state.renderConfigObj) {
        if (g_state.hasOrigMotionBlur && s.mRcSetMotionBlur) {
            SafeCallSetBool(s.mRcSetMotionBlur, ctx, g_state.renderConfigObj, g_state.origMotionBlur);
        }
        if (g_state.hasOrigLensDist && s.mRcSetLensDist) {
            SafeCallSetInt(s.mRcSetLensDist, ctx, g_state.renderConfigObj, g_state.origLensDist);
        }
        if (g_state.hasOrigLensFlare && s.mRcSetLensFlare) {
            SafeCallSetBool(s.mRcSetLensFlare, ctx, g_state.renderConfigObj, g_state.origLensFlare);
        }
        if (g_state.hasOrigVSync && s.mRcSetVSync) {
            SafeCallSetBool(s.mRcSetVSync, ctx, g_state.renderConfigObj, g_state.origVSync);
        }
    }
    if (safeToRestore && g_state.renderConfigObj) {
        SafeRelease(g_state.renderConfigObj);
    }
    g_state.renderConfigObj = nullptr;
    g_state.postFxApplied = false;
    g_state.hasOrigMotionBlur = false;
    g_state.hasOrigLensDist = false;
    g_state.hasOrigLensFlare = false;
    g_state.hasOrigVSync = false;
}

void ApplyVrHostilePostFxSuppression(API::VMContext* ctx) {
    if (g_state.postFxApplied || !ctx) return;
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !s.tdRenderConfig) return;

    API::ManagedObject* rc = static_cast<API::ManagedObject*>(api->get_native_singleton("via.render.RenderConfig"));
    if (!rc) {
        rc = static_cast<API::ManagedObject*>(s.tdRenderConfig->get_instance());
    }
    if (!rc) return;

    bool anyApplied = false;
    if (s.mRcSetMotionBlur) {
        if (s.mRcGetMotionBlur) {
            g_state.hasOrigMotionBlur = SafeCallBool(s.mRcGetMotionBlur, ctx, rc, &g_state.origMotionBlur);
        }
        anyApplied |= SafeCallSetBool(s.mRcSetMotionBlur, ctx, rc, false);
    }
    if (s.mRcSetLensDist) {
        if (s.mRcGetLensDist) {
            g_state.hasOrigLensDist = SafeCallInt(s.mRcGetLensDist, ctx, rc, &g_state.origLensDist);
        }
        anyApplied |= SafeCallSetInt(s.mRcSetLensDist, ctx, rc, 0);
    }
    if (s.mRcSetLensFlare) {
        if (s.mRcGetLensFlare) {
            g_state.hasOrigLensFlare = SafeCallBool(s.mRcGetLensFlare, ctx, rc, &g_state.origLensFlare);
        }
        anyApplied |= SafeCallSetBool(s.mRcSetLensFlare, ctx, rc, false);
    }
    if (s.mRcSetVSync) {
        if (s.mRcGetVSync) {
            g_state.hasOrigVSync = SafeCallBool(s.mRcGetVSync, ctx, rc, &g_state.origVSync);
        }
        anyApplied |= SafeCallSetBool(s.mRcSetVSync, ctx, rc, false);
    }

    if (anyApplied) {
        SafeAddRef(rc);
        g_state.renderConfigObj = rc;
        g_state.postFxApplied = true;
    }
    if (!g_state.postFxAttempted) {
        g_state.postFxAttempted = true;
        LogLine("[RE-POSTFX] applied=%d (motionBlur=%d->0, lensDist=%d->0, lensFlare=%d->0, vSync=%d->0)",
                anyApplied ? 1 : 0,
                g_state.hasOrigMotionBlur ? (g_state.origMotionBlur ? 1 : 0) : -1,
                g_state.hasOrigLensDist ? g_state.origLensDist : -1,
                g_state.hasOrigLensFlare ? (g_state.origLensFlare ? 1 : 0) : -1,
                g_state.hasOrigVSync ? (g_state.origVSync ? 1 : 0) : -1);
    }
}

void RestoreVisualHiding(API::VMContext* ctx, bool clearPlayerCache = false) {
    if (!clearPlayerCache &&
        g_state.hiddenJoints.empty() &&
        g_state.hiddenMeshes.empty() &&
        g_state.hiddenGameObjects.empty() &&
        !g_state.nearClipOverridden &&
        !g_state.modifiedViaCamera) {
        return;
    }
    auto& s = g_state.sdk;
    if (ctx) {
        for (const auto& hj : g_state.hiddenJoints) {
            if (hj.joint) {
                SafeCallVec4In(s.mJointSetLocalScale, ctx, hj.joint, &hj.origScale);
                SafeRelease(hj.joint);
            }
        }
        for (const auto& hm : g_state.hiddenMeshes) {
            if (hm.mesh) {
                API::Method* setter = hm.restoreSetter
                    ? hm.restoreSetter
                    : (hm.usedDrawDefault ? s.mMeshSetDrawDefault : s.mMeshSetEnabled);
                if (setter) {
                    SafeCallSetBool(setter, ctx, hm.mesh, hm.origFlag);
                }
                SafeRelease(hm.mesh);
            }
        }
        for (const auto& hg : g_state.hiddenGameObjects) {
            if (hg.go) {
                if (s.mGoSetDrawSelf) {
                    SafeCallSetBool(s.mGoSetDrawSelf, ctx, hg.go, hg.origDrawSelf);
                }
                SafeRelease(hg.go);
            }
        }
        if (g_state.nearClipOverridden && g_state.modifiedViaCamera) {
            SafeCallSetFloat(s.mViaCamSetNearClip, ctx, g_state.modifiedViaCamera, g_state.origNearClip);
        }
    } else {
        for (const auto& hj : g_state.hiddenJoints) SafeRelease(hj.joint);
        for (const auto& hm : g_state.hiddenMeshes) SafeRelease(hm.mesh);
        for (const auto& hg : g_state.hiddenGameObjects) SafeRelease(hg.go);
    }

    g_state.hiddenJoints.clear();
    g_state.hiddenMeshes.clear();
    g_state.hiddenGameObjects.clear();
    g_state.hiddenGoPtrs.clear();
    g_state.lastHideRescanFrame = 0;
    g_state.lastHideApplyPresentFrame = 0;
    if (clearPlayerCache) {
        ReleaseCachedPlayerJointRefs(true);
        g_state.lastPlayerObj = nullptr;
    }
    if (g_state.modifiedViaCamera) {
        SafeRelease(g_state.modifiedViaCamera);
        g_state.modifiedViaCamera = nullptr;
    }
    g_state.nearClipOverridden = false;
}

bool EnsureViaCameraNearClip(API::VMContext* ctx, float targetNearClip, bool* outHasVertEnable, bool* outVertEnable) {
    auto& s = g_state.sdk;
    if (outHasVertEnable) *outHasVertEnable = false;
    if (outVertEnable) *outVertEnable = true;

    API::ManagedObject* primaryCam = GetPrimaryViaCamera(ctx);
    if (!primaryCam) return false;

    if (outHasVertEnable && outVertEnable && s.mViaCamGetVerticalEnable) {
        bool v = true;
        if (SafeCallBool(s.mViaCamGetVerticalEnable, ctx, primaryCam, &v)) {
            *outHasVertEnable = true;
            *outVertEnable = v;
        }
    }

    if (s.mViaCamGetNearClip && s.mViaCamSetNearClip) {
        if (!g_state.nearClipOverridden) {
            float curNear = 0.1f;
            if (SafeCallFloat(s.mViaCamGetNearClip, ctx, primaryCam, &curNear) && curNear > 0.001f && curNear < 5.0f) {
                g_state.origNearClip = curNear;
            }
            SafeRelease(g_state.modifiedViaCamera);
            g_state.modifiedViaCamera = primaryCam;
            SafeAddRef(g_state.modifiedViaCamera);
            g_state.nearClipOverridden = true;
        } else if (g_state.modifiedViaCamera != primaryCam) {
            SafeCallSetFloat(s.mViaCamSetNearClip, ctx, g_state.modifiedViaCamera, g_state.origNearClip);
            SafeRelease(g_state.modifiedViaCamera);
            g_state.modifiedViaCamera = primaryCam;
            SafeAddRef(g_state.modifiedViaCamera);
        }
        SafeCallSetFloat(s.mViaCamSetNearClip, ctx, primaryCam, targetNearClip);
    }
    return true;
}

API::ManagedObject* GetPlayerObject(API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !s.tdPlayerManager || !s.mGetControllingPlayer) {
        return nullptr;
    }
    API::ManagedObject* playerMgr = api->get_managed_singleton("app.PlayerManager");
    if (!playerMgr) {
        playerMgr = static_cast<API::ManagedObject*>(s.tdPlayerManager->get_instance());
    }
    if (!playerMgr) return nullptr;

    API::ManagedObject* retObj = nullptr;
    if (!SafeCallPtr(s.mGetControllingPlayer, ctx, playerMgr, nullptr, false, &retObj) || !retObj) {
        return nullptr;
    }

    auto* retTd = retObj->get_type_definition();
    if (retTd && retTd->get_full_name() == "via.GameObject") {
        return retObj;
    }

    if (!s.mGetManageObject && retTd) {
        s.mGetManageObject = FindFirstMethod(
            retTd,
            {"get_Object", "get_GameObject", "get_PlayerObject", "get_CharacterObject", "get_CharaObject", "get__GameObject"});
        if (!s.mGetManageObject && !s.loggedPlayerWrapperDiag) {
            s.loggedPlayerWrapperDiag = true;
            LogTypeMethodSample("PlayerWrapper", retTd);
        }
    }
    if (!s.mGetManageObject) return nullptr;

    API::ManagedObject* playerGo = nullptr;
    SafeCallPtr(s.mGetManageObject, ctx, retObj, nullptr, false, &playerGo);
    return playerGo;
}

void DiscoverPlayerSkeletonAndMeshes(API::ManagedObject* playerGo, API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return;

    ReleaseCachedPlayerJointRefs(true);
    g_state.lastPlayerObj = playerGo;
    g_state.loggedChildGoSample = false;
    g_state.cachedHeadJointName.clear();
    g_state.cachedLeftEyeJointName.clear();
    g_state.cachedRightEyeJointName.clear();
    g_state.cachedSpine0Name.clear();
    g_state.cachedSpine1Name.clear();
    g_state.cachedHideJointNames.clear();

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return;
    g_state.cachedRootTf = rootTf;
    SafeAddRef(g_state.cachedRootTf);

    auto findFirstJoint = [&](std::initializer_list<const wchar_t*> candidates,
                              API::ManagedObject*& outCachedJoint) -> std::string {
        outCachedJoint = nullptr;
        if (!s.mTfGetJointByName) return {};
        for (const wchar_t* wname : candidates) {
            API::ManagedObject* managedStr = api->create_managed_string(wname);
            API::ManagedObject* jObj = nullptr;
            if (managedStr && SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, managedStr, true, &jObj) && jObj) {
                SafeAddRef(jObj);
                outCachedJoint = jObj;
                char utf8[64]{};
                WideCharToMultiByte(CP_UTF8, 0, wname, -1, utf8, sizeof(utf8), nullptr, nullptr);
                return std::string(utf8);
            }
        }
        return {};
    };

    // 1. Resolve canonical Head, Eye, and Spine joints once and cache AddRef'd ManagedObject* pointers
    g_state.cachedHeadJointName = findFirstJoint(
        {L"Head", L"head", L"J_Head", L"C_Head", L"J_Bip_C_Head", L"Head_00"}, g_state.cachedHeadJointObj);
    g_state.cachedLeftEyeJointName = findFirstJoint(
        {L"L_Eye", L"Eye_L", L"J_L_Eye", L"L_Eyeball"}, g_state.cachedLEyeJointObj);
    g_state.cachedRightEyeJointName = findFirstJoint(
        {L"R_Eye", L"Eye_R", L"J_R_Eye", L"R_Eyeball"}, g_state.cachedREyeJointObj);
    g_state.cachedSpine0Name = findFirstJoint(
        {L"Spine_0", L"spine_0", L"Spine_00", L"Spine", L"J_Bip_C_Spine"}, g_state.cachedSpine0JointObj);
    g_state.cachedSpine1Name = findFirstJoint(
        {L"Spine_1", L"spine_1", L"Spine_01", L"Spine1", L"J_Bip_C_Chest"}, g_state.cachedSpine1JointObj);

    // 2. Scan full joint list to discover accessory joints (never scaling Neck/Head/Eye) or fallback Head/Eye joints
    std::string jointSampleLog;
    if (s.mTfGetJoints && s.mArrGetLength && s.mArrGetValue && s.mJointGetName) {
        API::ManagedObject* jointArr = nullptr;
        if (SafeCallPtr(s.mTfGetJoints, ctx, rootTf, nullptr, false, &jointArr) && jointArr) {
            int32_t count = 0;
            SafeCallInt(s.mArrGetLength, ctx, jointArr, &count);
            const int32_t clampedCount = (count > 0 && count < 1024) ? count : 0;
            for (int32_t i = 0; i < clampedCount; ++i) {
                API::ManagedObject* jObj = nullptr;
                if (!SafeCallPtrInt(s.mArrGetValue, ctx, jointArr, i, &jObj) || !jObj) continue;
                API::ManagedObject* jNameStr = nullptr;
                if (!SafeCallPtr(s.mJointGetName, ctx, jObj, nullptr, false, &jNameStr) || !jNameStr) continue;
                std::string jName = ReadManagedStringUtf8(jNameStr, ctx);
                if (jName.empty()) continue;

                if (i < 24) {
                    if (!jointSampleLog.empty()) jointSampleLog += ", ";
                    jointSampleLog += jName;
                }
                std::string lower = jName;
                for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

                if (g_state.cachedHeadJointName.empty() &&
                    lower.find("head") != std::string::npos &&
                    lower.find("hair") == std::string::npos &&
                    lower.find("shadow") == std::string::npos) {
                    g_state.cachedHeadJointName = jName;
                    SafeRelease(g_state.cachedHeadJointObj);
                    SafeAddRef(jObj);
                    g_state.cachedHeadJointObj = jObj;
                }
                if (g_state.cachedLeftEyeJointName.empty() &&
                    (lower == "l_eye" || lower == "eye_l" || lower.find("l_eye") != std::string::npos)) {
                    g_state.cachedLeftEyeJointName = jName;
                    SafeRelease(g_state.cachedLEyeJointObj);
                    SafeAddRef(jObj);
                    g_state.cachedLEyeJointObj = jObj;
                }
                if (g_state.cachedRightEyeJointName.empty() &&
                    (lower == "r_eye" || lower == "eye_r" || lower.find("r_eye") != std::string::npos)) {
                    g_state.cachedRightEyeJointName = jName;
                    SafeRelease(g_state.cachedREyeJointObj);
                    SafeAddRef(jObj);
                    g_state.cachedREyeJointObj = jObj;
                }

                if (ShouldScaleJointWhenEyeTrackingActive(jName)) {
                    bool alreadyListed = false;
                    for (const auto& existing : g_state.cachedHideJointNames) {
                        if (existing == jName) {
                            alreadyListed = true;
                            break;
                        }
                    }
                    if (!alreadyListed) {
                        g_state.cachedHideJointNames.push_back(jName);
                    }
                }
            }
        }
    }

    LogLine("Player GO %p discovered: headJoint='%s', lEye='%s', rEye='%s', hideJoints=%zu, sampleJoints=[%s]",
            playerGo,
            g_state.cachedHeadJointName.empty() ? "<none>" : g_state.cachedHeadJointName.c_str(),
            g_state.cachedLeftEyeJointName.empty() ? "<none>" : g_state.cachedLeftEyeJointName.c_str(),
            g_state.cachedRightEyeJointName.empty() ? "<none>" : g_state.cachedRightEyeJointName.c_str(),
            g_state.cachedHideJointNames.size(),
            jointSampleLog.c_str());
}

void ReadJointWorldAndLocalPosFromObj(
    API::ManagedObject* jObj,
    API::VMContext* ctx,
    bool& outHasWM,
    Vec3& outWmPos,
    bool& outHasPos,
    Vec3& outPos) {
    outHasWM = false;
    outHasPos = false;
    auto& s = g_state.sdk;
    if (!ctx || !jObj) return;

    if (s.mJointGetWorldMatrix) {
        Mat4 wm{};
        if (SafeCallMat4Out(s.mJointGetWorldMatrix, ctx, jObj, &wm) && ExtractMat4WorldPos(wm, outWmPos)) {
            outHasWM = true;
        }
    }
    if (s.mJointGetPosition) {
        Vec4 jp{};
        if (SafeCallVec4Out(s.mJointGetPosition, ctx, jObj, &jp) && IsFiniteVec3({jp.x, jp.y, jp.z})) {
            outPos = {jp.x, jp.y, jp.z};
            outHasPos = true;
        }
    }
}

void ReadJointWorldAndLocalPos(
    API::ManagedObject* rootTf,
    const std::string& jointName,
    API::VMContext* ctx,
    bool& outHasWM,
    Vec3& outWmPos,
    bool& outHasPos,
    Vec3& outPos) {
    outHasWM = false;
    outHasPos = false;
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !rootTf || jointName.empty() || !s.mTfGetJointByName) return;

    std::wstring wName(jointName.begin(), jointName.end());
    API::ManagedObject* managedStr = api->create_managed_string(wName.c_str());
    API::ManagedObject* jObj = nullptr;
    if (!managedStr || !SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, managedStr, true, &jObj) || !jObj) return;
    ReadJointWorldAndLocalPosFromObj(jObj, ctx, outHasWM, outWmPos, outHasPos, outPos);
}

bool ReadPlayerHeadPosition(
    API::ManagedObject* playerGo,
    API::VMContext* ctx,
    Vec3& outPos,
    PlayerWorldHeadSnapshot* outSnap = nullptr) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return false;

    if (playerGo != g_state.lastPlayerObj) {
        RestoreVisualHiding(ctx, true);
        DiscoverPlayerSkeletonAndMeshes(playerGo, ctx);
    }

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return false;
    if (rootTf != g_state.cachedRootTf) {
        RestoreVisualHiding(ctx, true);
        DiscoverPlayerSkeletonAndMeshes(playerGo, ctx);
    }

    PlayerWorldHeadSnapshot snap{};
    if (s.mTfGetParent) {
        API::ManagedObject* rp = nullptr;
        SafeCallPtr(s.mTfGetParent, ctx, rootTf, nullptr, false, &rp);
        snap.rootParent = rp;
    }

    bool hasRootWM = false;
    Vec3 rootWMPos{};
    if (s.mTfGetWorldMatrix) {
        Mat4 rWm{};
        if (SafeCallMat4Out(s.mTfGetWorldMatrix, ctx, rootTf, &rWm) && ExtractMat4WorldPos(rWm, rootWMPos)) {
            hasRootWM = true;
        }
    }

    bool hasRootGetPos = false;
    Vec3 rootGetPos{};
    if (s.mTfGetPosition) {
        Vec4 rPos{};
        if (SafeCallVec4Out(s.mTfGetPosition, ctx, rootTf, &rPos) && IsFiniteVec3({rPos.x, rPos.y, rPos.z})) {
            rootGetPos = {rPos.x, rPos.y, rPos.z};
            hasRootGetPos = true;
        }
    }

    const bool hasRootPos = hasRootWM || hasRootGetPos;
    const Vec3 rootWorldPos = hasRootWM ? rootWMPos : rootGetPos;
    if (hasRootPos) {
        g_state.cachedRootPos = rootWorldPos;
        g_state.hasCachedRootPos = true;
    }

    bool hasRootRot = false;
    Quat rootRot{};
    if (s.mTfGetRotation) {
        Vec4 rr{0.0f, 0.0f, 0.0f, 1.0f};
        if (SafeCallVec4Out(s.mTfGetRotation, ctx, rootTf, &rr)) {
            const float lsq = rr.x * rr.x + rr.y * rr.y + rr.z * rr.z + rr.w * rr.w;
            if (std::isfinite(lsq) && lsq > 0.5f && lsq < 1.5f) {
                rootRot = NormalizeQuat(rr.x, rr.y, rr.z, rr.w);
                hasRootRot = true;
                g_state.cachedRootRot = rootRot;
                g_state.hasCachedRootRot = true;
            }
        }
    }

    bool hasLEyeWM = false, hasLEyePos = false;
    Vec3 lEyeWM{}, lEyePos{};
    if (g_state.cachedLEyeJointObj) {
        ReadJointWorldAndLocalPosFromObj(g_state.cachedLEyeJointObj, ctx, hasLEyeWM, lEyeWM, hasLEyePos, lEyePos);
    } else {
        ReadJointWorldAndLocalPos(rootTf, g_state.cachedLeftEyeJointName, ctx, hasLEyeWM, lEyeWM, hasLEyePos, lEyePos);
    }

    bool hasREyeWM = false, hasREyePos = false;
    Vec3 rEyeWM{}, rEyePos{};
    if (g_state.cachedREyeJointObj) {
        ReadJointWorldAndLocalPosFromObj(g_state.cachedREyeJointObj, ctx, hasREyeWM, rEyeWM, hasREyePos, rEyePos);
    } else {
        ReadJointWorldAndLocalPos(rootTf, g_state.cachedRightEyeJointName, ctx, hasREyeWM, rEyeWM, hasREyePos, rEyePos);
    }

    bool hasHeadWM = false, hasHeadPos = false;
    Vec3 headWM{}, headPos{};
    if (g_state.cachedHeadJointObj) {
        ReadJointWorldAndLocalPosFromObj(g_state.cachedHeadJointObj, ctx, hasHeadWM, headWM, hasHeadPos, headPos);
    } else {
        ReadJointWorldAndLocalPos(rootTf, g_state.cachedHeadJointName, ctx, hasHeadWM, headWM, hasHeadPos, headPos);
    }

    const WorldHeadResolution res = ResolveWorldHeadPosition(
        hasRootPos, rootWorldPos, hasRootRot, rootRot,
        hasLEyeWM, lEyeWM, hasLEyePos, lEyePos,
        hasREyeWM, rEyeWM, hasREyePos, rEyePos,
        hasHeadWM, headWM, hasHeadPos, headPos);

    snap.resolved = res;
    snap.hasRootPos = hasRootGetPos;
    snap.rootPos = rootGetPos;
    snap.hasRootWM = hasRootWM;
    snap.rootWMPos = rootWMPos;
    snap.hasHeadWM = hasHeadWM;
    snap.headWMPos = headWM;
    snap.hasHeadPos = hasHeadPos;
    snap.headLocalOrPos = headPos;
    snap.hasLEyeWM = hasLEyeWM;
    snap.lEyeWMPos = lEyeWM;
    snap.hasREyeWM = hasREyeWM;
    snap.rEyeWMPos = rEyeWM;
    g_state.lastHeadSnap = snap;
    g_state.lastHeadReadPresentFrame = g_state.presentFrames;
    if (outSnap) {
        *outSnap = snap;
    }

    if (!res.valid) {
        return false;
    }

    outPos = res.worldPos;
    g_state.cachedHeadAnchorPos = outPos;
    g_state.hasCachedHeadAnchor = true;
    g_state.cachedHeadUsedEyeMidpoint = res.usedExactEyeMidpoint;
    return true;
}

void ApplyJointAndMeshHiding(API::ManagedObject* playerGo, API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return;
    if (g_state.lastHideApplyPresentFrame == g_state.presentFrames &&
        playerGo == g_state.lastPlayerObj &&
        !g_state.hiddenJoints.empty()) {
        return;
    }
    g_state.lastHideApplyPresentFrame = g_state.presentFrames;

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return;

    // 1. Scale Head and obstructing accessory joints to microscopic 0.0001f
    if (s.mTfGetJointByName && s.mJointGetLocalScale && s.mJointSetLocalScale) {
        if (g_state.hiddenJoints.empty() && !g_state.cachedHideJointNames.empty()) {
            for (const std::string& jName : g_state.cachedHideJointNames) {
                std::wstring wName(jName.begin(), jName.end());
                API::ManagedObject* mStr = api->create_managed_string(wName.c_str());
                API::ManagedObject* jObj = nullptr;
                if (mStr && SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, mStr, true, &jObj) && jObj) {
                    Vec4 origScale{1.0f, 1.0f, 1.0f, 1.0f};
                    SafeCallVec4Out(s.mJointGetLocalScale, ctx, jObj, &origScale);
                    SafeAddRef(jObj);
                    g_state.hiddenJoints.push_back({jObj, origScale});
                }
            }
        }

        const Vec4 tiny{0.0001f, 0.0001f, 0.0001f, 1.0f};
        for (const auto& hj : g_state.hiddenJoints) {
            if (hj.joint) {
                SafeCallVec4In(s.mJointSetLocalScale, ctx, hj.joint, &tiny);
            }
        }
    }

    // 2. Recursively walk child GameObjects (depth <= 4) so reparented Hair/Head/Strands/Cloak stay hidden
    const bool needRescan =
        (g_state.hiddenMeshes.empty() && g_state.hiddenGameObjects.empty()) ||
        (g_state.presentFrames >= g_state.lastHideRescanFrame + 60u);
    if (needRescan && s.mTfGetChild && s.mTfGetNext && s.mTfGetGameObject && s.mGoGetName) {
        g_state.lastHideRescanFrame = g_state.presentFrames;

        auto hideRenderComponent = [&](API::ManagedObject* childGo,
                                       API::ManagedObject* runtimeType,
                                       API::Method* getDrawDef,
                                       API::Method* setDrawDef,
                                       API::Method* getEn,
                                       API::Method* setEn) -> bool {
            if (!s.mGoGetComponent || !runtimeType) return false;
            API::ManagedObject* comp = nullptr;
            if (!SafeCallPtr(s.mGoGetComponent, ctx, childGo, runtimeType, true, &comp) || !comp) {
                return false;
            }
            bool origFlag = true;
            API::Method* setter = nullptr;
            bool usedDrawDef = false;
            if (getDrawDef && setDrawDef) {
                usedDrawDef = true;
                setter = setDrawDef;
                SafeCallBool(getDrawDef, ctx, comp, &origFlag);
                SafeCallSetBool(setDrawDef, ctx, comp, false);
            } else if (getEn && setEn) {
                setter = setEn;
                SafeCallBool(getEn, ctx, comp, &origFlag);
                SafeCallSetBool(setEn, ctx, comp, false);
            }
            if (!setter) return false;
            SafeAddRef(comp);
            g_state.hiddenMeshes.push_back({comp, setter, usedDrawDef, origFlag});
            return true;
        };

        std::vector<std::pair<API::ManagedObject*, int>> stack;
        API::ManagedObject* firstChild = nullptr;
        SafeCallPtr(s.mTfGetChild, ctx, rootTf, nullptr, false, &firstChild);
        if (firstChild) {
            stack.push_back({firstChild, 1});
        }

        const bool wantChildSample = !g_state.loggedChildGoSample;
        std::string childSampleLog;
        int childSampleCount = 0;
        int visited = 0;
        while (!stack.empty() && visited++ < 160) {
            const auto [curTf, depth] = stack.back();
            stack.pop_back();
            if (!curTf) continue;

            API::ManagedObject* siblingTf = nullptr;
            if (SafeCallPtr(s.mTfGetNext, ctx, curTf, nullptr, false, &siblingTf) && siblingTf) {
                stack.push_back({siblingTf, depth});
            }
            if (depth < 4) {
                API::ManagedObject* subChildTf = nullptr;
                if (SafeCallPtr(s.mTfGetChild, ctx, curTf, nullptr, false, &subChildTf) && subChildTf) {
                    stack.push_back({subChildTf, depth + 1});
                }
            }

            API::ManagedObject* childGo = nullptr;
            if (!SafeCallPtr(s.mTfGetGameObject, ctx, curTf, nullptr, false, &childGo) || !childGo) {
                continue;
            }

            API::ManagedObject* nameStr = nullptr;
            SafeCallPtr(s.mGoGetName, ctx, childGo, nullptr, false, &nameStr);
            const std::string goName = ReadManagedStringUtf8(nameStr, ctx);
            if (wantChildSample && !goName.empty() && childSampleCount < 24) {
                if (!childSampleLog.empty()) childSampleLog += ", ";
                childSampleLog += goName;
                ++childSampleCount;
            }

            if (g_state.hiddenGoPtrs.find(childGo) != g_state.hiddenGoPtrs.end()) {
                continue;
            }
            if (!ShouldHideAccessoryName(goName)) {
                continue;
            }

            bool hidDrawSelf = false;
            if (s.mGoGetDrawSelf && s.mGoSetDrawSelf) {
                bool origDrawSelf = true;
                SafeCallBool(s.mGoGetDrawSelf, ctx, childGo, &origDrawSelf);
                if (SafeCallSetBool(s.mGoSetDrawSelf, ctx, childGo, false)) {
                    SafeAddRef(childGo);
                    g_state.hiddenGameObjects.push_back({childGo, origDrawSelf});
                    hidDrawSelf = true;
                }
            }

            const bool hidMesh = hideRenderComponent(
                childGo, s.meshRuntimeType, s.mMeshGetDrawDefault, s.mMeshSetDrawDefault,
                s.mMeshGetEnabled, s.mMeshSetEnabled);
            const bool hidStrands = hideRenderComponent(
                childGo, s.strandsRuntimeType, s.mStrandsGetDrawDefault, s.mStrandsSetDrawDefault,
                s.mStrandsGetEnabled, s.mStrandsSetEnabled);

            if (hidDrawSelf || hidMesh || hidStrands) {
                g_state.hiddenGoPtrs.insert(childGo);
                LogLine("Hid accessory child '%s' (depth=%d, drawSelf=%d, mesh=%d, strands=%d)",
                        goName.c_str(), depth, hidDrawSelf ? 1 : 0, hidMesh ? 1 : 0, hidStrands ? 1 : 0);
            }
        }
        if (wantChildSample && !childSampleLog.empty()) {
            g_state.loggedChildGoSample = true;
            LogLine("[MESH-DIAG] playerChildren=[%s]", childSampleLog.c_str());
        }
    }

    for (const auto& hm : g_state.hiddenMeshes) {
        if (!hm.mesh) continue;
        API::Method* setter = hm.restoreSetter
            ? hm.restoreSetter
            : (hm.usedDrawDefault ? s.mMeshSetDrawDefault : s.mMeshSetEnabled);
        if (setter) {
            SafeCallSetBool(setter, ctx, hm.mesh, false);
        }
    }
    if (s.mGoSetDrawSelf) {
        for (const auto& hg : g_state.hiddenGameObjects) {
            if (hg.go) {
                SafeCallSetBool(s.mGoSetDrawSelf, ctx, hg.go, false);
            }
        }
    }
}

API::ManagedObject* GetActiveCameraControllerAndParam(
    API::VMContext* ctx,
    API::ManagedObject** outController,
    bool* outNormalMode,
    bool* outTalkingCamera) {
    if (outController) *outController = nullptr;
    if (outNormalMode) *outNormalMode = false;
    if (outTalkingCamera) *outTalkingCamera = false;

    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !s.mGetInGameCamOp || !s.mGetGameCamera) {
        return nullptr;
    }

    API::ManagedObject* camMgr = api->get_managed_singleton("app.CameraManager");
    if (!camMgr && s.tdCameraManager) {
        camMgr = static_cast<API::ManagedObject*>(s.tdCameraManager->get_instance());
    }
    if (!camMgr) return nullptr;

    API::ManagedObject* camOp = nullptr;
    if (!SafeCallPtr(s.mGetInGameCamOp, ctx, camMgr, nullptr, false, &camOp) || !camOp) {
        return nullptr;
    }

    API::ManagedObject* gameCam = nullptr;
    if (!SafeCallPtr(s.mGetGameCamera, ctx, camOp, nullptr, false, &gameCam) || !gameCam) {
        return nullptr;
    }

    if (outController) *outController = gameCam;
    if (outNormalMode && s.mGetIsNormalMode) {
        SafeCallBool(s.mGetIsNormalMode, ctx, gameCam, outNormalMode);
    }
    if (outTalkingCamera && s.mIsTalkingCamera) {
        SafeCallBool(s.mIsTalkingCamera, ctx, gameCam, outTalkingCamera);
    }

    API::ManagedObject* camParam = nullptr;
    if (s.mGetCurrentParam) {
        SafeCallPtr(s.mGetCurrentParam, ctx, gameCam, nullptr, false, &camParam);
    }
    return camParam;
}

struct InGameCameraModeQuery {
    bool hasOverwriteCheck = false;
    bool inGameOverwrite = true;
    bool hasActiveCamType = false;
    int32_t activeCamType = -1;
    bool hasActiveLayer = false;
    int32_t activeLayer = -1;
    bool hasControllerHints = false;
    bool isNormalMode = true;
    bool isTalkingCamera = false;
    bool inputRotationFixed = false;
    bool hasPlayerAutoMove = false;
    bool playerAutoMove = false;
    bool hasPlayerMenuEnabled = false;
    bool playerMenuEnabled = false;
    bool hasPlayerReadyForEvent = false;
    bool playerReadyForEvent = false;
    bool externalCutsceneOrMovieActive = false;
    const char* cutsceneSource = "none";
    std::string overwriteCamTypeName;
    std::string primaryCamTypeName;
};

InGameCameraModeQuery QueryInGameCameraMode(API::VMContext* ctx) {
    InGameCameraModeQuery q{};
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !s.tdCameraManager) return q;

    API::ManagedObject* camMgr = api->get_managed_singleton("app.CameraManager");
    if (!camMgr) {
        camMgr = static_cast<API::ManagedObject*>(s.tdCameraManager->get_instance());
    }
    if (!camMgr) return q;

    auto inspectControllerObj = [&](API::ManagedObject* ctrlObj) {
        if (!ctrlObj) return;
        API::TypeDefinition* ctrlTd = SafeGetTypeDefinition(ctrlObj);
        if (!ctrlTd) return;
        const std::string fullName = ctrlTd->get_full_name();
        if (!fullName.empty() && (q.primaryCamTypeName.empty() || fullName.find("Controller") != std::string::npos)) {
            q.primaryCamTypeName = fullName;
        }
        if (!q.externalCutsceneOrMovieActive && IsCutsceneControllerTypeName(fullName)) {
            q.externalCutsceneOrMovieActive = true;
            q.cutsceneSource = "cam_controller_type";
        }
    };

    API::ManagedObject* primCtrl = nullptr;
    if (s.mCamMgrGetPrimaryCamera) {
        SafeCallPtr(s.mCamMgrGetPrimaryCamera, ctx, camMgr, nullptr, false, &primCtrl);
        inspectControllerObj(primCtrl);
    }
    API::ManagedObject* curCtrl = nullptr;
    if (s.mCamMgrGetCurrentCtrl) {
        SafeCallPtr(s.mCamMgrGetCurrentCtrl, ctx, camMgr, nullptr, false, &curCtrl);
        inspectControllerObj(curCtrl);
    }
    if (s.mCamMgrGetActiveLayer) {
        int32_t layerVal = -1;
        if (SafeCallIntInt(s.mCamMgrGetActiveLayer, ctx, camMgr, 0, &layerVal)) {
            q.hasActiveLayer = true;
            q.activeLayer = layerVal;
        }
    }
    if (s.mCamMgrGetActiveOverwriteCam) {
        API::ManagedObject* ovCtrl = nullptr;
        if (SafeCallPtrInt(s.mCamMgrGetActiveOverwriteCam, ctx, camMgr, 0, &ovCtrl) && ovCtrl) {
            if (API::TypeDefinition* ovTd = SafeGetTypeDefinition(ovCtrl)) {
                q.overwriteCamTypeName = ovTd->get_full_name();
                if (!q.externalCutsceneOrMovieActive && IsCutsceneControllerTypeName(q.overwriteCamTypeName)) {
                    q.externalCutsceneOrMovieActive = true;
                    q.cutsceneSource = "overwrite_cam_type";
                }
            }
        }
    }

    if (s.mGetInGameCamOp) {
        API::ManagedObject* inGameOp = nullptr;
        if (SafeCallPtr(s.mGetInGameCamOp, ctx, camMgr, nullptr, false, &inGameOp) && inGameOp) {
            if (s.mInGameCheckOverwriteIsInGame) {
                bool ov = true;
                if (SafeCallBool(s.mInGameCheckOverwriteIsInGame, ctx, inGameOp, &ov)) {
                    q.hasOverwriteCheck = true;
                    q.inGameOverwrite = ov;
                }
            }
            if (s.mInGameGetActiveCamType) {
                int32_t camType = -1;
                if (SafeCallInt(s.mInGameGetActiveCamType, ctx, inGameOp, &camType)) {
                    q.hasActiveCamType = true;
                    q.activeCamType = camType;
                }
            }
            if (s.mGetGameCamera) {
                API::ManagedObject* gameCam = nullptr;
                if (SafeCallPtr(s.mGetGameCamera, ctx, inGameOp, nullptr, false, &gameCam) && gameCam) {
                    if (s.mGetIsNormalMode && SafeCallBool(s.mGetIsNormalMode, ctx, gameCam, &q.isNormalMode)) {
                        q.hasControllerHints = true;
                    }
                    if (s.mIsTalkingCamera && SafeCallBool(s.mIsTalkingCamera, ctx, gameCam, &q.isTalkingCamera)) {
                        q.hasControllerHints = true;
                    }
                    if (s.mGameCamIsInputRotFix) {
                        SafeCallBool(s.mGameCamIsInputRotFix, ctx, gameCam, &q.inputRotationFixed);
                    }
                }
            }
            if (!q.hasControllerHints && s.mInGameGetCamController) {
                API::ManagedObject* camCtrl = nullptr;
                if (SafeCallPtrInt(s.mInGameGetCamController, ctx, inGameOp, 0, &camCtrl) && camCtrl) {
                    if (s.mGetIsNormalMode && SafeCallBool(s.mGetIsNormalMode, ctx, camCtrl, &q.isNormalMode)) {
                        q.hasControllerHints = true;
                    }
                    if (s.mIsTalkingCamera && SafeCallBool(s.mIsTalkingCamera, ctx, camCtrl, &q.isTalkingCamera)) {
                        q.hasControllerHints = true;
                    }
                    if (s.mGameCamIsInputRotFix) {
                        SafeCallBool(s.mGameCamIsInputRotFix, ctx, camCtrl, &q.inputRotationFixed);
                    }
                }
            }
        }
    }

    if (s.tdPlayerManager) {
        API::ManagedObject* playerMgr = api->get_managed_singleton("app.PlayerManager");
        if (!playerMgr) {
            playerMgr = static_cast<API::ManagedObject*>(s.tdPlayerManager->get_instance());
        }
        if (playerMgr) {
            if (s.mPlayerIsAutoMove && SafeCallBool(s.mPlayerIsAutoMove, ctx, playerMgr, &q.playerAutoMove)) {
                q.hasPlayerAutoMove = true;
            }
            if (s.mPlayerIsMenuEnabled && SafeCallBool(s.mPlayerIsMenuEnabled, ctx, playerMgr, &q.playerMenuEnabled)) {
                q.hasPlayerMenuEnabled = true;
            }
            if (s.mPlayerReadyForEvent && SafeCallBool(s.mPlayerReadyForEvent, ctx, playerMgr, &q.playerReadyForEvent)) {
                q.hasPlayerReadyForEvent = true;
            }
        }
    }

    if (!q.hasControllerHints && primCtrl && (s.mGetIsNormalMode || s.mIsTalkingCamera)) {
        auto* ctrlTd = SafeGetTypeDefinition(primCtrl);
        if (ctrlTd && ctrlTd->find_method("get_IsNormalMode")) {
            if (s.mGetIsNormalMode && SafeCallBool(s.mGetIsNormalMode, ctx, primCtrl, &q.isNormalMode)) {
                q.hasControllerHints = true;
            }
            if (s.mIsTalkingCamera && SafeCallBool(s.mIsTalkingCamera, ctx, primCtrl, &q.isTalkingCamera)) {
                q.hasControllerHints = true;
            }
        }
    }

    if (!q.externalCutsceneOrMovieActive && s.mCamMgrIsCutScene) {
        bool isCut = false;
        if (SafeCallBool(s.mCamMgrIsCutScene, ctx, camMgr, &isCut) && isCut) {
            q.externalCutsceneOrMovieActive = true;
            q.cutsceneSource = "cam_mgr_cutscene";
        }
    }

    if (!q.externalCutsceneOrMovieActive && s.mCamMgrIsPhotoActive) {
        bool isPhoto = false;
        if (SafeCallBool(s.mCamMgrIsPhotoActive, ctx, camMgr, &isPhoto) && isPhoto) {
            q.externalCutsceneOrMovieActive = true;
            q.cutsceneSource = "photo_mode";
        }
    }

    if (!q.externalCutsceneOrMovieActive && s.tdMovieManager && s.mMovieIsPlaying && !s.movieManagerTypeName.empty()) {
        API::ManagedObject* movieMgr = api->get_managed_singleton(s.movieManagerTypeName.c_str());
        if (!movieMgr) {
            movieMgr = static_cast<API::ManagedObject*>(s.tdMovieManager->get_instance());
        }
        bool isMovie = false;
        if (movieMgr && SafeCallBool(s.mMovieIsPlaying, ctx, movieMgr, &isMovie) && isMovie) {
            q.externalCutsceneOrMovieActive = true;
            q.cutsceneSource = "movie_playing";
        }
    }

    if (!q.externalCutsceneOrMovieActive && s.tdTimelineEventManager && s.mTimelineIsPlaying && !s.timelineEventManagerTypeName.empty()) {
        API::ManagedObject* evMgr = api->get_managed_singleton(s.timelineEventManagerTypeName.c_str());
        if (!evMgr) {
            evMgr = static_cast<API::ManagedObject*>(s.tdTimelineEventManager->get_instance());
        }
        bool isEv = false;
        if (evMgr && SafeCallBool(s.mTimelineIsPlaying, ctx, evMgr, &isEv) && isEv) {
            q.externalCutsceneOrMovieActive = true;
            q.cutsceneSource = "timeline_event_playing";
        }
    }

    return q;
}

void UpdateHmdMotionState(const StereixPose6DOF& hmdPose) {
    if ((hmdPose.validFlags & 1u) != 0u) {
        const Quat q = NormalizeQuat(hmdPose.qx, hmdPose.qy, hmdPose.qz, hmdPose.qw);
        if (std::fabs(q.w) < 0.99985f) {
            g_state.hmdHasLiveRotation = true;
        }
    }
    if ((hmdPose.validFlags & 2u) != 0u && g_state.hasNeutralHmdPos) {
        const Vec3 delta = Sub({hmdPose.px, hmdPose.py, hmdPose.pz}, g_state.neutralHmdPos);
        if (Dot(delta, delta) > 0.0004f) {
            g_state.hmdHasLiveRotation = true;
        }
    }
}

void ReleaseSavedViaCameraRefsOnly() {
    auto& sv = g_state.savedViaCam;
    if (sv.camTf) {
        SafeRelease(sv.camTf);
        sv.camTf = nullptr;
    }
    if (sv.viaCam) {
        SafeRelease(sv.viaCam);
        sv.viaCam = nullptr;
    }
    sv.hasFov = false;
    sv.hasNearClip = false;
    sv.valid = false;
    g_state.lastAppliedFppFov = 0.0f;
}

int PreCollisionUpdate(int argc, void** argv, REFrameworkTypeDefinitionHandle* argTys, unsigned long long retAddr) {
    (void)argc;
    (void)argv;
    (void)argTys;
    (void)retAddr;
    if (g_state.shuttingDown.load(std::memory_order_acquire)) {
        return REFRAMEWORK_HOOK_CALL_ORIGINAL;
    }

    std::lock_guard<std::mutex> lock(g_state.mutex);
    const auto& api = API::get();
    auto* ctx = api ? api->get_vm_context() : nullptr;
    if (!ctx) return REFRAMEWORK_HOOK_CALL_ORIGINAL;

    g_state.lastCollisionPresentFrame = g_state.presentFrames;

    // Ensure any previous-frame FPP override was restored before capturing baseline
    if (g_state.savedParam.valid) {
        RestoreSavedCameraParam(ctx);
    }

    bool normalMode = false;
    bool talkingCam = false;
    API::ManagedObject* camParam = GetActiveCameraControllerAndParam(ctx, nullptr, &normalMode, &talkingCam);
    g_state.isNormalMode = normalMode;
    g_state.isTalkingCamera = talkingCam;

    if (camParam) {
        auto& s = g_state.sdk;
        Vec4 eye{}, lookAt{};
        float fov = 55.0f;
        float roll = 0.0f;
        if (SafeCallVec4Out(s.mParamGetEyePos, ctx, camParam, &eye) &&
            SafeCallVec4Out(s.mParamGetLookAtPos, ctx, camParam, &lookAt)) {
            SafeCallFloat(s.mParamGetFov, ctx, camParam, &fov);
            SafeCallFloat(s.mParamGetRoll, ctx, camParam, &roll);
            SafeAddRef(camParam);
            g_state.savedParam.camParam = camParam;
            g_state.savedParam.origEye = eye;
            g_state.savedParam.origLookAt = lookAt;
            g_state.savedParam.origFov = fov;
            g_state.savedParam.origRoll = roll;
            g_state.savedParam.valid = true;
        }
    }

    if (API::ManagedObject* playerGo = GetPlayerObject(ctx)) {
        Vec3 headPos{};
        ReadPlayerHeadPosition(playerGo, ctx, headPos);
    }

    return REFRAMEWORK_HOOK_CALL_ORIGINAL;
}

void PostCollisionUpdate(void** retVal, REFrameworkTypeDefinitionHandle retTy, unsigned long long retAddr) {
    (void)retVal;
    (void)retTy;
    (void)retAddr;
    if (g_state.shuttingDown.load(std::memory_order_acquire)) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_state.mutex);
    EnsureSharedBridge();
    auto* sh = g_state.shared;
    const auto& api = API::get();
    auto* ctx = api ? api->get_vm_context() : nullptr;
    if (!sh || !ctx) return;

    const bool isGameplay = g_state.isNormalMode && !g_state.isTalkingCamera;
    sh->frameOutput.structSize = sizeof(StereixAdapterFrameOutput);
    sh->frameOutput.abiVersion = STEREIX_ADAPTER_ABI_VERSION;
    sh->frameOutput.sceneHint = isGameplay ? STEREIX_SCENE_HINT_GAMEPLAY : STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE;

    const uint32_t requestedFpp = sh->frameInput.requestFirstPerson;
    if (!isGameplay || requestedFpp == 0u || !g_state.savedParam.valid || !g_state.savedParam.camParam) {
        g_state.fppActiveThisFrame = false;
        if (!isGameplay || requestedFpp == 0u) {
            g_state.hasNeutralHmdPos = false;
            RestoreVisualHiding(ctx);
        }
        sh->frameOutput.cameraWriteApplied = 0u;
        sh->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        sh->frameOutput.activeCapabilities =
            STEREIX_CAP_CAMERA_READ |
            STEREIX_CAP_SCENE_STATE_SIGNALS |
            STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE;
        return;
    }

    API::ManagedObject* playerGo = GetPlayerObject(ctx);
    Vec3 headPos = g_state.cachedHeadAnchorPos;
    bool hasHeadAnchor = g_state.hasCachedHeadAnchor;
    if (playerGo) {
        Vec3 freshHead{};
        if (ReadPlayerHeadPosition(playerGo, ctx, freshHead)) {
            headPos = freshHead;
            hasHeadAnchor = true;
        }
    }
    if (hasHeadAnchor) {
        headPos = UpdateStabilizedEyeAnchor(
            headPos, g_state.hasCachedRootPos, g_state.cachedRootPos,
            ComputeAnchorDtSeconds(), g_state.anchorState, 0.0f);
    }

    bool hasVertEnable = false;
    bool vertEnable = true;
    EnsureViaCameraNearClip(ctx, 0.045f, &hasVertEnable, &vertEnable);

    UpdateHmdMotionState(sh->frameInput.headPose);
    const bool preserveGamePitch = !g_state.hmdHasLiveRotation;

    const auto& sp = g_state.savedParam;
    const ComputedFppCamera fpp = stereix::re_bridge::ComputeFirstPersonCamera(
        {sp.origEye.x, sp.origEye.y, sp.origEye.z},
        {sp.origLookAt.x, sp.origLookAt.y, sp.origLookAt.z},
        sp.origFov,
        sp.origRoll,
        hasHeadAnchor,
        headPos,
        requestedFpp,
        sh->frameInput.headPose,
        g_state.hasNeutralHmdPos,
        g_state.neutralHmdPos,
        g_state.lastValidFlatForward,
        hasVertEnable,
        vertEnable,
        preserveGamePitch,
        g_state.cachedHeadUsedEyeMidpoint,
        &sh->frameInput.eyeFov[0],
        &sh->frameInput.eyeFov[1]);

    if (!fpp.applied) {
        g_state.fppActiveThisFrame = false;
        sh->frameOutput.cameraWriteApplied = 0u;
        sh->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        return;
    }

    auto& s = g_state.sdk;
    const Vec4 newEye{fpp.eyePos.x, fpp.eyePos.y, fpp.eyePos.z, 1.0f};
    const Vec4 newLookAt{fpp.lookAtPos.x, fpp.lookAtPos.y, fpp.lookAtPos.z, 1.0f};
    SafeCallVec4In(s.mParamSetEyePos, ctx, sp.camParam, &newEye);
    SafeCallVec4In(s.mParamSetLookAtPos, ctx, sp.camParam, &newLookAt);
    SafeCallSetFloat(s.mParamSetFov, ctx, sp.camParam, fpp.fovDeg);
    SafeCallSetFloat(s.mParamSetRoll, ctx, sp.camParam, fpp.rollDeg);

    if (playerGo) {
        ApplyJointAndMeshHiding(playerGo, ctx);
    }

    g_state.fppActiveThisFrame = true;
    g_state.lastCameraApplyFrame = g_state.presentFrames;
    sh->frameOutput.cameraWriteApplied = 1u;
    sh->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
    sh->frameOutput.activeCapabilities =
        STEREIX_CAP_CAMERA_READ |
        STEREIX_CAP_CAMERA_WRITE_6DOF |
        STEREIX_CAP_FIRST_PERSON_ATTACH |
        STEREIX_CAP_SKELETON_JOINT_WRITE |
        STEREIX_CAP_SCENE_STATE_SIGNALS |
        STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE;

    if (!g_state.loggedFirstCameraApply) {
        g_state.loggedFirstCameraApply = true;
        LogLine("Applied Path 1 true FPP camera (preset=%u, origEye=[%.2f,%.2f,%.2f], head=[%.2f,%.2f,%.2f], newEye=[%.2f,%.2f,%.2f], origFov=%.1f -> %.1f, vertEnable=%d, mousePitch=%d)",
                requestedFpp,
                sp.origEye.x, sp.origEye.y, sp.origEye.z,
                headPos.x, headPos.y, headPos.z,
                newEye.x, newEye.y, newEye.z,
                sp.origFov, fpp.fovDeg, vertEnable ? 1 : 0, preserveGamePitch ? 1 : 0);
    }
}

void ApplyViaCameraFallback(API::VMContext* ctx, const char* hookStage) {
    auto& s = g_state.sdk;
    if (!ctx || !s.viaCameraFallbackActive || s.paramPathActive) return;
    if (g_state.lastPath2ApplyPresentFrame == g_state.presentFrames) return;
    g_state.lastPath2ApplyPresentFrame = g_state.presentFrames;
    g_state.lastCollisionPresentFrame = g_state.presentFrames;

    EnsureSharedBridge();
    auto* sh = g_state.shared;
    if (!sh) return;

    sh->frameOutput.structSize = sizeof(StereixAdapterFrameOutput);
    sh->frameOutput.abiVersion = STEREIX_ADAPTER_ABI_VERSION;

    const bool wasSavedValid = g_state.savedViaCam.valid;
    API::ManagedObject* const prevSavedViaCamPtr = g_state.savedViaCam.viaCam;
    const float prevSavedOrigFov = g_state.savedViaCam.origFov;

    auto setInactive = [&](uint32_t hint, bool restoreHiding) {
        g_state.fppActiveThisFrame = false;
        g_state.lastAppliedFppFov = 0.0f;
        PublishFppViewState(false, nullptr, Mat4{});
        RestoreSavedViaCamera(ctx);
        if (restoreHiding) {
            g_state.hasNeutralHmdPos = false;
            g_state.hasPrevLocomotionRootXZ = false;
            g_state.hasLastFppSolveInputs = false;
            g_state.locoHeadFollow = {};
            g_state.cachedLocomotionSpeedMps = 0.0f;
            g_state.anchorState.initialized = false;
            g_state.anchorState.hasLastRootXZ = false;
            RestoreVisualHiding(ctx);
        }
        sh->frameOutput.sceneHint = hint;
        sh->frameOutput.cameraWriteApplied = 0u;
        sh->frameOutput.renderedPoseId = 0u;
        sh->frameOutput.hasAuthoritativeCamera = 0u;
        sh->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        sh->frameOutput.activeCapabilities =
            STEREIX_CAP_CAMERA_READ |
            STEREIX_CAP_SCENE_STATE_SIGNALS |
            STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE;
    };

    API::ManagedObject* primaryCam = GetPrimaryViaCamera(ctx);
    g_viewHook.targetPrimaryCam.store(primaryCam, std::memory_order_release);
    API::ManagedObject* camGo = nullptr;
    API::ManagedObject* camTf = nullptr;
    if (primaryCam && s.mCompGetGameObject && s.mGoGetTransform) {
        if (SafeCallPtr(s.mCompGetGameObject, ctx, primaryCam, nullptr, false, &camGo) && camGo) {
            SafeCallPtr(s.mGoGetTransform, ctx, camGo, nullptr, false, &camTf);
        }
    }

    if (!primaryCam || !camTf) {
        if (!s.loggedViaCamDiag) {
            s.loggedViaCamDiag = true;
            LogLine("[VIA-CAM-DIAG] Missing live camera objects (stage=%s, primaryCam=%p, camGo=%p, camTf=%p)",
                    hookStage ? hookStage : "?", primaryCam, camGo, camTf);
        }
        setInactive(STEREIX_SCENE_HINT_MAIN_MENU, true);
        return;
    }

    const InGameCameraModeQuery camMode = QueryInGameCameraMode(ctx);
    const bool canQueryPlayer = (s.tdPlayerManager != nullptr && s.mGetControllingPlayer != nullptr);
    API::ManagedObject* playerGo = canQueryPlayer ? GetPlayerObject(ctx) : nullptr;
    const bool hasPlayer = (!canQueryPlayer) || (playerGo != nullptr);

    Vec4 origPos{0.0f, 0.0f, 0.0f, 1.0f};
    bool hasCamGetPos = false;
    if (SafeCallVec4Out(s.mTfGetPosition, ctx, camTf, &origPos) && IsFiniteVec3({origPos.x, origPos.y, origPos.z})) {
        hasCamGetPos = true;
    }
    bool hasCamWM = false;
    Vec3 camWMPos{};
    if (s.mTfGetWorldMatrix) {
        Mat4 cWm{};
        if (SafeCallMat4Out(s.mTfGetWorldMatrix, ctx, camTf, &cWm) && ExtractMat4WorldPos(cWm, camWMPos)) {
            hasCamWM = true;
        }
    }
    if (!hasCamGetPos && !hasCamWM) {
        setInactive(STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, true);
        return;
    }
    Mat4 liveOrigView{};
    Vec3 viewEye{};
    Vec3 viewFwd{0.0f, 0.0f, -1.0f};
    Vec3 viewUp{0.0f, 1.0f, 0.0f};
    const bool hasViewPose =
        TryReadOrigViewState(primaryCam, liveOrigView) &&
        ExtractPoseFromViewMatrix(liveOrigView, viewEye, viewFwd, viewUp);
    const Vec3 origEye3 = hasCamWM ? camWMPos : (hasViewPose ? viewEye : Vec3{origPos.x, origPos.y, origPos.z});
    origPos = {origEye3.x, origEye3.y, origEye3.z, 1.0f};

    Vec4 origRot{0.0f, 0.0f, 0.0f, 1.0f};
    if (!SafeCallVec4Out(s.mTfGetRotation, ctx, camTf, &origRot)) {
        setInactive(STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, true);
        return;
    }
    const float rotLenSq =
        origRot.x * origRot.x + origRot.y * origRot.y + origRot.z * origRot.z + origRot.w * origRot.w;
    if (!std::isfinite(rotLenSq) || rotLenSq < 0.5f || rotLenSq > 1.5f) {
        if (!s.loggedViaCamDiag) {
            s.loggedViaCamDiag = true;
            LogLine("[VIA-CAM-DIAG] Unexpected get_Rotation lenSq=%.4f ([%.3f,%.3f,%.3f,%.3f])",
                    rotLenSq, origRot.x, origRot.y, origRot.z, origRot.w);
        }
        setInactive(STEREIX_SCENE_HINT_CUTSCENE_DIALOGUE, true);
        return;
    }

    float origFov = 55.0f;
    bool hasFov = false;
    if (s.mViaCamGetFov && SafeCallFloat(s.mViaCamGetFov, ctx, primaryCam, &origFov) &&
        std::isfinite(origFov) && origFov > 5.0f && origFov < 135.0f) {
        hasFov = true;
    }
    const bool stickyFovMatched =
        wasSavedValid && (prevSavedViaCamPtr == primaryCam) &&
        (g_state.lastAppliedFppFov > 10.0f) && hasFov &&
        (std::fabs(origFov - g_state.lastAppliedFppFov) < 0.75f);
    if (stickyFovMatched) {
        origFov = prevSavedOrigFov;
    }
    float origNear = 0.1f;
    bool hasNearClip = false;
    if (s.mViaCamGetNearClip && SafeCallFloat(s.mViaCamGetNearClip, ctx, primaryCam, &origNear) &&
        std::isfinite(origNear) && origNear > 0.001f && origNear < 5.0f) {
        hasNearClip = true;
    }
    bool hasVertEnable = false;
    bool vertEnable = true;
    if (s.mViaCamGetVerticalEnable) {
        bool v = true;
        if (SafeCallBool(s.mViaCamGetVerticalEnable, ctx, primaryCam, &v)) {
            hasVertEnable = true;
            vertEnable = v;
        }
    }

    PlayerWorldHeadSnapshot headSnap{};
    Vec3 headPos = g_state.cachedHeadAnchorPos;
    bool hasHeadAnchor = g_state.hasCachedHeadAnchor;
    const char* headSource = "cached";
    if (playerGo) {
        if (playerGo == g_state.lastPlayerObj &&
            g_state.lastHeadReadPresentFrame == g_state.presentFrames &&
            g_state.lastHeadSnap.resolved.valid) {
            headSnap = g_state.lastHeadSnap;
            headPos = headSnap.resolved.worldPos;
            hasHeadAnchor = true;
            headSource = headSnap.resolved.source ? headSnap.resolved.source : "resolved";
        } else {
            Vec3 freshHead{};
            if (ReadPlayerHeadPosition(playerGo, ctx, freshHead, &headSnap)) {
                headPos = freshHead;
                hasHeadAnchor = true;
                headSource = headSnap.resolved.source ? headSnap.resolved.source : "resolved";
            }
        }
    }

    float camToHeadDist = 0.0f;
    if (hasHeadAnchor) {
        const Vec3 diff = Sub(origEye3, headPos);
        camToHeadDist = std::sqrt(std::max(0.0f, Dot(diff, diff)));
    }

    const bool defaultSpawnOrigin = IsDefaultSpawnOriginPose(g_state.hasCachedRootPos, g_state.cachedRootPos, origEye3);
    const CameraScenePolicy rawPolicy = EvaluateCameraScenePolicy(
        hasPlayer,
        camMode.externalCutsceneOrMovieActive,
        camMode.hasActiveCamType,
        camMode.activeCamType,
        camMode.hasControllerHints,
        camMode.isNormalMode,
        camMode.isTalkingCamera,
        hasHeadAnchor,
        camToHeadDist,
        s.mInGameGetActiveCamType != nullptr,
        hasFov ? origFov : 45.0f,
        defaultSpawnOrigin,
        camMode.inputRotationFixed);
    const float frameDt = ComputeAnchorDtSeconds();
    const CameraScenePolicy policy = ApplyCutsceneHysteresis(
        rawPolicy,
        frameDt,
        hasFov ? origFov : 45.0f,
        hasHeadAnchor,
        camToHeadDist,
        g_state.cutsceneHysteresis,
        0.6f);

    const bool logSpawnPos = (!s.loggedWorldPosDiag && playerGo);
    const bool logGameplayPos = (!g_state.loggedGameplayPosDiag && policy.allowFirstPerson && playerGo && !defaultSpawnOrigin);
    if (logSpawnPos || logGameplayPos) {
        if (logSpawnPos) s.loggedWorldPosDiag = true;
        if (logGameplayPos) g_state.loggedGameplayPosDiag = true;
        void* camParent = nullptr;
        if (s.mTfGetParent) {
            API::ManagedObject* cp = nullptr;
            SafeCallPtr(s.mTfGetParent, ctx, camTf, nullptr, false, &cp);
            camParent = cp;
        }
        const Vec3 eyeMid = (headSnap.hasLEyeWM && headSnap.hasREyeWM)
            ? Scale(Add(headSnap.lEyeWMPos, headSnap.rEyeWMPos), 0.5f)
            : Vec3{};
        LogLine("[POS-DIAG] stage=%s allowFpp=%d camType=%d camParent=%p rootParent=%p viewEye=[%.2f,%.2f,%.2f](%d) camPos=[%.2f,%.2f,%.2f] camWM=[%.2f,%.2f,%.2f](%d) rootPos=[%.2f,%.2f,%.2f](%d) rootWM=[%.2f,%.2f,%.2f](%d) headPos=[%.2f,%.2f,%.2f](%d) headWM=[%.2f,%.2f,%.2f](%d) eyeMid=[%.2f,%.2f,%.2f](%d) chosen=[%.2f,%.2f,%.2f] src=%s fov=%.1f",
                hookStage ? hookStage : "?",
                policy.allowFirstPerson ? 1 : 0,
                camMode.activeCamType,
                camParent,
                headSnap.rootParent,
                viewEye.x, viewEye.y, viewEye.z, hasViewPose ? 1 : 0,
                origPos.x, origPos.y, origPos.z,
                camWMPos.x, camWMPos.y, camWMPos.z, hasCamWM ? 1 : 0,
                headSnap.rootPos.x, headSnap.rootPos.y, headSnap.rootPos.z, headSnap.hasRootPos ? 1 : 0,
                headSnap.rootWMPos.x, headSnap.rootWMPos.y, headSnap.rootWMPos.z, headSnap.hasRootWM ? 1 : 0,
                headSnap.headLocalOrPos.x, headSnap.headLocalOrPos.y, headSnap.headLocalOrPos.z, headSnap.hasHeadPos ? 1 : 0,
                headSnap.headWMPos.x, headSnap.headWMPos.y, headSnap.headWMPos.z, headSnap.hasHeadWM ? 1 : 0,
                eyeMid.x, eyeMid.y, eyeMid.z, (headSnap.hasLEyeWM && headSnap.hasREyeWM) ? 1 : 0,
                headPos.x, headPos.y, headPos.z, headSource, origFov);
    }

    g_state.isNormalMode = policy.allowFirstPerson;
    g_state.isTalkingCamera = (camMode.hasActiveCamType && camMode.activeCamType == 4) || camMode.isTalkingCamera;
    g_state.isEnemyLockOnActive = camMode.inputRotationFixed;

    if (!g_state.hasLastCamModeLog ||
        g_state.lastLogOverwriteCheck != camMode.hasOverwriteCheck ||
        g_state.lastLogInGameOverwrite != camMode.inGameOverwrite ||
        g_state.lastLogHasCamType != camMode.hasActiveCamType ||
        g_state.lastLogCamType != camMode.activeCamType ||
        g_state.lastLogAllowFpp != policy.allowFirstPerson ||
        g_state.lastLogExternalCutscene != camMode.externalCutsceneOrMovieActive ||
        g_state.lastLogInputRotFixed != camMode.inputRotationFixed ||
        g_state.lastLogActiveLayer != camMode.activeLayer ||
        g_state.lastLogOverwriteType != camMode.overwriteCamTypeName ||
        g_state.lastLogPrimType != camMode.primaryCamTypeName ||
        g_state.lastLogReason != policy.reason) {
        g_state.hasLastCamModeLog = true;
        g_state.lastLogOverwriteCheck = camMode.hasOverwriteCheck;
        g_state.lastLogInGameOverwrite = camMode.inGameOverwrite;
        g_state.lastLogHasCamType = camMode.hasActiveCamType;
        g_state.lastLogCamType = camMode.activeCamType;
        g_state.lastLogAllowFpp = policy.allowFirstPerson;
        g_state.lastLogExternalCutscene = camMode.externalCutsceneOrMovieActive;
        g_state.lastLogInputRotFixed = camMode.inputRotationFixed;
        g_state.lastLogActiveLayer = camMode.activeLayer;
        g_state.lastLogOverwriteType = camMode.overwriteCamTypeName;
        g_state.lastLogPrimType = camMode.primaryCamTypeName;
        g_state.lastLogReason = policy.reason;
        LogLine("[CAM-MODE-DIAG] extCut=%d(%s) layer=%d ovType=%s primType=%s ovCheck=%d ovInGame=%d hasType=%d camType=%d ctrlHints=%d normal=%d talk=%d rotFix=%d autoMv=%d menuEn=%d evRdy=%d dist=%.2fm fov=%.1f lock=%d(%.2fs) -> allowFpp=%d hint=%u reason=%s(raw=%s)",
                camMode.externalCutsceneOrMovieActive ? 1 : 0,
                camMode.cutsceneSource ? camMode.cutsceneSource : "none",
                camMode.activeLayer,
                camMode.overwriteCamTypeName.empty() ? "<none>" : camMode.overwriteCamTypeName.c_str(),
                camMode.primaryCamTypeName.empty() ? "<none>" : camMode.primaryCamTypeName.c_str(),
                camMode.hasOverwriteCheck ? 1 : 0,
                camMode.inGameOverwrite ? 1 : 0,
                camMode.hasActiveCamType ? 1 : 0,
                camMode.activeCamType,
                camMode.hasControllerHints ? 1 : 0,
                camMode.isNormalMode ? 1 : 0,
                camMode.isTalkingCamera ? 1 : 0,
                camMode.inputRotationFixed ? 1 : 0,
                camMode.hasPlayerAutoMove ? (camMode.playerAutoMove ? 1 : 0) : -1,
                camMode.hasPlayerMenuEnabled ? (camMode.playerMenuEnabled ? 1 : 0) : -1,
                camMode.hasPlayerReadyForEvent ? (camMode.playerReadyForEvent ? 1 : 0) : -1,
                camToHeadDist,
                origFov,
                g_state.cutsceneHysteresis.inCutsceneLock ? 1 : 0,
                g_state.cutsceneHysteresis.cleanGameplaySec,
                policy.allowFirstPerson ? 1 : 0,
                policy.sceneHint,
                policy.reason,
                rawPolicy.reason);
    }

    const uint32_t rawRequestedFpp = sh->frameInput.requestFirstPerson;
    const bool reqFppGrace = ComputeReqFppGraceActive(
        rawRequestedFpp, policy.allowFirstPerson, g_state.fppActiveThisFrame, g_state.reqFppZeroStreak, 4u);
    const uint32_t requestedFpp = reqFppGrace
        ? ((g_state.lastRequestedFpp != 0u) ? g_state.lastRequestedFpp : 1u)
        : rawRequestedFpp;
    if (!policy.allowFirstPerson || requestedFpp == 0u) {
        g_state.reqFppZeroStreak = 0u;
        g_state.hasLastFppForward = false;
        g_state.hasPrevLocomotionRootXZ = false;
        g_state.hasLastFppSolveInputs = false;
        g_state.bodyTurnActive = false;
        g_state.isEnemyLockOnActive = false;
        g_state.smoothedSpineTwistRad = 0.0f;
        g_state.locoHeadFollow = {};
        g_state.cachedLocomotionSpeedMps = 0.0f;
        setInactive(policy.sceneHint, true);
        const Mat4 origViewOut = hasViewPose
            ? liveOrigView
            : BuildViewMatrixFromPose(origEye3, NormalizeQuat(origRot.x, origRot.y, origRot.z, origRot.w));
        const float outFovDeg = hasFov ? origFov : 45.0f;
        const bool outFovVert = hasVertEnable ? vertEnable : (outFovDeg < 68.0f);
        PublishOutputCamera(sh, origViewOut, outFovDeg, outFovVert, hasNearClip ? origNear : 0.1f, 1000.0f, 0u);
        if ((g_state.presentFrames - g_state.lastSkipDiagFrame) >= 180u) {
            g_state.lastSkipDiagFrame = g_state.presentFrames;
            LogLine("[SKIP-DIAG] stage=%s reason=%s reqFpp=%u camType=%d extCut=%d ov=%d dist=%.2fm fov=%.1f origEye=[%.2f,%.2f,%.2f] head=[%.2f,%.2f,%.2f]",
                    hookStage ? hookStage : "?",
                    requestedFpp == 0u ? "reqFpp_0" : policy.reason,
                    requestedFpp,
                    camMode.activeCamType,
                    camMode.externalCutsceneOrMovieActive ? 1 : 0,
                    camMode.inGameOverwrite ? 1 : 0,
                    camToHeadDist,
                    origFov,
                    origEye3.x, origEye3.y, origEye3.z,
                    headPos.x, headPos.y, headPos.z);
        }
        return;
    }

    const Quat qOrig = NormalizeQuat(origRot.x, origRot.y, origRot.z, origRot.w);
    const Vec3 origFwd = RotateByQuat(qOrig, {0.0f, 0.0f, -1.0f});

    UpdateHmdMotionState(sh->frameInput.headPose);
    const bool preserveGamePitch = !g_state.hmdHasLiveRotation;

    const float dtAnchor = ComputeAnchorDtSeconds();
    if (g_state.hasCachedRootPos && IsFiniteVec3(g_state.cachedRootPos)) {
        if (g_state.hasPrevLocomotionRootXZ) {
            const float rx = g_state.cachedRootPos.x - g_state.prevLocomotionRootX;
            const float rz = g_state.cachedRootPos.z - g_state.prevLocomotionRootZ;
            const float stepSq = rx * rx + rz * rz;
            const float instSpeedMps = (dtAnchor > 1e-4f && stepSq < 1.0f)
                ? (std::sqrt(stepSq) / dtAnchor)
                : 0.0f;
            const float speedAlpha = std::clamp(10.0f * dtAnchor, 0.0f, 1.0f);
            g_state.cachedLocomotionSpeedMps += (instSpeedMps - g_state.cachedLocomotionSpeedMps) * speedAlpha;
            if (g_state.hasNeutralHmdPos && stepSq > 0.0004f && stepSq < 1.0f) {
                const float recenterAlpha = std::clamp(3.0f * dtAnchor, 0.0f, 1.0f);
                g_state.neutralHmdPos.x += (sh->frameInput.headPose.px - g_state.neutralHmdPos.x) * recenterAlpha;
                g_state.neutralHmdPos.z += (sh->frameInput.headPose.pz - g_state.neutralHmdPos.z) * recenterAlpha;
            }
        } else {
            g_state.cachedLocomotionSpeedMps = 0.0f;
        }
        g_state.prevLocomotionRootX = g_state.cachedRootPos.x;
        g_state.prevLocomotionRootZ = g_state.cachedRootPos.z;
        g_state.hasPrevLocomotionRootXZ = true;
    } else {
        g_state.hasPrevLocomotionRootXZ = false;
        g_state.cachedLocomotionSpeedMps = 0.0f;
    }

    const Vec3 origLookAt3 = Add(origEye3, Scale(origFwd, 2.0f));

    if (hasHeadAnchor) {
        headPos = UpdateStabilizedEyeAnchor(
            headPos, g_state.hasCachedRootPos, g_state.cachedRootPos,
            dtAnchor, g_state.anchorState, 0.0f);
    }
    ApplyVrHostilePostFxSuppression(ctx);

    const ComputedFppCamera fpp = stereix::re_bridge::ComputeFirstPersonCamera(
        origEye3,
        origLookAt3,
        origFov,
        0.0f,
        hasHeadAnchor,
        headPos,
        requestedFpp,
        sh->frameInput.headPose,
        g_state.hasNeutralHmdPos,
        g_state.neutralHmdPos,
        g_state.lastValidFlatForward,
        hasVertEnable,
        vertEnable,
        preserveGamePitch,
        g_state.cachedHeadUsedEyeMidpoint,
        &sh->frameInput.eyeFov[0],
        &sh->frameInput.eyeFov[1]);

    if (!fpp.applied) {
        setInactive(STEREIX_SCENE_HINT_GAMEPLAY, false);
        return;
    }

    if (g_state.savedViaCam.valid) {
        ReleaseSavedViaCameraRefsOnly();
    }
    SafeAddRef(primaryCam);
    SafeAddRef(camTf);
    g_state.savedViaCam.viaCam = primaryCam;
    g_state.savedViaCam.camTf = camTf;
    g_state.savedViaCam.origPos = origPos;
    g_state.savedViaCam.origRot = origRot;
    g_state.savedViaCam.origFov = origFov;
    g_state.savedViaCam.origNearClip = origNear;
    g_state.savedViaCam.hasFov = hasFov;
    g_state.savedViaCam.hasNearClip = hasNearClip;
    g_state.savedViaCam.valid = true;

    const Vec4 newPos{fpp.eyePos.x, fpp.eyePos.y, fpp.eyePos.z, 1.0f};
    const Vec4 newRot{fpp.cameraQuat.x, fpp.cameraQuat.y, fpp.cameraQuat.z, fpp.cameraQuat.w};
    const Mat4 fppView = BuildViewMatrixFromPose(fpp.eyePos, fpp.cameraQuat);
    const bool viewHookActive = g_viewHook.nativeViewHookActive.load(std::memory_order_acquire);
    if (viewHookActive) {
        // Never write to via.Transform when native get_ViewMatrix hook is active; writing camTf freezes RE transforms.
        PublishFppViewState(true, primaryCam, fppView);
    } else {
        SafeCallVec4In(s.mTfSetPosition, ctx, camTf, &newPos);
        SafeCallVec4In(s.mTfSetRotation, ctx, camTf, &newRot);
    }
    if (s.mViaCamSetFov) {
        SafeCallSetFloat(s.mViaCamSetFov, ctx, primaryCam, fpp.fovDeg);
        g_state.lastAppliedFppFov = fpp.fovDeg;
    }
    EnsureViaCameraNearClip(ctx, 0.045f, nullptr, nullptr);
    g_state.lastRequestedFpp = requestedFpp;
    g_state.hasLastFppSolveInputs = true;
    g_state.lastOrigEyeForRefresh = origEye3;
    g_state.lastOrigLookAtForRefresh = origLookAt3;
    g_state.lastOrigFovForRefresh = origFov;
    g_state.lastHasHeadAnchorForRefresh = hasHeadAnchor;
    g_state.lastHeadPosForRefresh = headPos;
    g_state.lastRequestedFppForRefresh = requestedFpp;
    g_state.lastHasVertEnableForRefresh = hasVertEnable;
    g_state.lastVertEnableForRefresh = vertEnable;
    g_state.lastPreserveGamePitchForRefresh = preserveGamePitch;

    const Vec3 fppLookDir = Sub(fpp.lookAtPos, fpp.eyePos);
    const float fppHorizSq = fppLookDir.x * fppLookDir.x + fppLookDir.z * fppLookDir.z;
    if (std::isfinite(fppHorizSq) && fppHorizSq > 1e-6f) {
        g_state.lastFppFlatForward = Normalize({fppLookDir.x, 0.0f, fppLookDir.z}, g_state.lastValidFlatForward);
        g_state.hasLastFppForward = true;
    }

    if (playerGo) {
        ApplyJointAndMeshHiding(playerGo, ctx);
    }

    g_state.fppActiveThisFrame = true;
    g_state.lastCameraApplyFrame = g_state.presentFrames;
    sh->frameOutput.sceneHint = policy.sceneHint;
    sh->frameOutput.cameraWriteApplied = 1u;
    sh->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_NATIVE_6DOF_FPP;
    const bool fppFovIsVert = hasVertEnable ? vertEnable : (origFov < 68.0f);
    PublishOutputCamera(sh, fppView, fpp.fovDeg, fppFovIsVert, 0.045f, 1000.0f, sh->frameInput.framePoseId);
    sh->frameOutput.activeCapabilities =
        STEREIX_CAP_CAMERA_READ |
        STEREIX_CAP_CAMERA_WRITE_6DOF |
        STEREIX_CAP_FIRST_PERSON_ATTACH |
        STEREIX_CAP_SKELETON_JOINT_WRITE |
        STEREIX_CAP_SCENE_STATE_SIGNALS |
        STEREIX_CAP_OPTIONAL_INTEROP_ACTIVE;

    const unsigned long long viewTotalCalls =
        static_cast<unsigned long long>(g_viewHook.nativeViewTotalCalls.load(std::memory_order_relaxed));
    const unsigned long long viewPrimaryCalls =
        static_cast<unsigned long long>(g_viewHook.nativeViewPrimaryCalls.load(std::memory_order_relaxed));
    const unsigned long long viewAppliedCalls =
        static_cast<unsigned long long>(g_viewHook.nativeViewAppliedCalls.load(std::memory_order_relaxed));

    if (!g_state.loggedFirstCameraApply) {
        g_state.loggedFirstCameraApply = true;
        LogLine("Applied Path 2 true FPP camera (%s, viewHook=%d, calls=%llu/%llu/%llu, preset=%u, src=%s, eyeMid=%d, camType=%d, ov=%d, mousePitch=%d, origEye=[%.2f,%.2f,%.2f], head=[%.2f,%.2f,%.2f], newEye=[%.2f,%.2f,%.2f], origFov=%.1f -> %.1f, hiddenJ=%zu, hiddenM=%zu)",
                hookStage ? hookStage : "?",
                viewHookActive ? 1 : 0,
                viewTotalCalls,
                viewPrimaryCalls,
                viewAppliedCalls,
                requestedFpp,
                headSource,
                g_state.cachedHeadUsedEyeMidpoint ? 1 : 0,
                camMode.activeCamType,
                camMode.inGameOverwrite ? 1 : 0,
                preserveGamePitch ? 1 : 0,
                origEye3.x, origEye3.y, origEye3.z,
                headPos.x, headPos.y, headPos.z,
                newPos.x, newPos.y, newPos.z,
                origFov, fpp.fovDeg,
                g_state.hiddenJoints.size(),
                g_state.hiddenMeshes.size());
    } else if ((g_state.presentFrames - g_state.lastPeriodicDiagFrame) >= 180u) {
        g_state.lastPeriodicDiagFrame = g_state.presentFrames;
        LogLine("[FPP-DIAG] stage=%s viewHook=%d calls=(%llu/%llu/%llu) preset=%u src=%s eyeMid=%d camType=%d ov=%d mousePitch=%d origEye=[%.2f,%.2f,%.2f] head=[%.2f,%.2f,%.2f] newEye=[%.2f,%.2f,%.2f] fov=%.1f->%.1f hiddenJ=%zu hiddenM=%zu cbs=(%llu,%llu,%llu)",
                hookStage ? hookStage : "?",
                viewHookActive ? 1 : 0,
                viewTotalCalls,
                viewPrimaryCalls,
                viewAppliedCalls,
                requestedFpp,
                headSource,
                g_state.cachedHeadUsedEyeMidpoint ? 1 : 0,
                camMode.activeCamType,
                camMode.inGameOverwrite ? 1 : 0,
                preserveGamePitch ? 1 : 0,
                origEye3.x, origEye3.y, origEye3.z,
                headPos.x, headPos.y, headPos.z,
                newPos.x, newPos.y, newPos.z,
                origFov, fpp.fovDeg,
                g_state.hiddenJoints.size(),
                g_state.hiddenMeshes.size(),
                static_cast<unsigned long long>(g_state.preBehavCalls),
                static_cast<unsigned long long>(g_state.postMotionCalls),
                static_cast<unsigned long long>(g_state.preBeginRenderCalls));
    }
}

uintptr_t ResolveChainedHookTarget(uintptr_t startAddr, int* outHops) {
    if (outHops) *outHops = 0;
    uintptr_t curAddr = startAddr;
    for (int hop = 0; hop < 6 && curAddr != 0; ++hop) {
        uint8_t stub[16]{};
        const size_t copied = SafeReadCodeBytes(reinterpret_cast<const void*>(curAddr), stub, sizeof(stub));
        const JumpTargetStep step = DecodeX64JumpStub(stub, copied, curAddr);
        if (!step.isJump) {
            break;
        }
        uintptr_t nextAddr = step.address;
        if (step.indirectPtr) {
            uintptr_t deref = 0;
            if (!SafeReadPtr64(step.address, &deref) || deref == 0) {
                break;
            }
            nextAddr = deref;
        }
        if (nextAddr == 0 || nextAddr == curAddr) {
            break;
        }
        curAddr = nextAddr;
        if (outHops) *outHops = hop + 1;
    }
    return curAddr;
}

bool InstallNativeViewMatrixHook() {
    auto& s = g_state.sdk;
    if (g_viewHook.nativeViewHookActive.load(std::memory_order_acquire)) {
        return true;
    }
    if (!s.mViaCamGetViewMatrix) {
        LogLine("[VIEW-HOOK-DIAG] via.Camera::get_ViewMatrix TDB method is null");
        return false;
    }

    void* wrapperFn = SafeGetMethodFunctionRaw(s.mViaCamGetViewMatrix);
    if (!wrapperFn) {
        LogLine("[VIEW-HOOK-DIAG] via.Camera::get_ViewMatrix function pointer is null");
        return false;
    }

    uint8_t codeBuf[1000]{};
    const size_t copied = SafeReadCodeBytes(wrapperFn, codeBuf, sizeof(codeBuf));
    const uintptr_t nativeAddr =
        FindNativeViewMatrixCallTarget(codeBuf, copied, reinterpret_cast<uintptr_t>(wrapperFn));
    if (nativeAddr == 0) {
        char hexPreview[128]{};
        size_t pos = 0;
        const size_t previewCount = std::min<size_t>(copied, 32);
        for (size_t i = 0; i < previewCount && pos + 4 < sizeof(hexPreview); ++i) {
            const int written = std::snprintf(
                hexPreview + pos, sizeof(hexPreview) - pos,
                i == 0 ? "%02X" : " %02X", codeBuf[i]);
            if (written > 0) pos += static_cast<size_t>(written);
        }
        LogLine("[VIEW-HOOK-DIAG] Native target pattern not found in via.Camera::get_ViewMatrix (%p, copied=%zu, bytes=[%s])",
                wrapperFn, copied, hexPreview);
        return false;
    }

    if (!g_viewHook.minhookInitialized.load(std::memory_order_acquire)) {
        const MH_STATUS initStatus = MH_Initialize();
        if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED) {
            LogLine("[VIEW-HOOK-DIAG] MH_Initialize failed (%d)", static_cast<int>(initStatus));
            return false;
        }
        g_viewHook.minhookInitialized.store(true, std::memory_order_release);
    }

    int hops = 0;
    const uintptr_t hookAddr = ResolveChainedHookTarget(nativeAddr, &hops);
    void* targetPtr = reinterpret_cast<void*>(hookAddr);
    const MH_STATUS createStatus = MH_CreateHook(
        targetPtr,
        reinterpret_cast<void*>(&HookedNativeGetViewMatrix),
        reinterpret_cast<void**>(&g_origNativeGetViewMatrix));
    if (createStatus != MH_OK && createStatus != MH_ERROR_ALREADY_CREATED) {
        uint8_t hookBytes[16]{};
        const size_t hbCopied = SafeReadCodeBytes(targetPtr, hookBytes, sizeof(hookBytes));
        char hexPreview[64]{};
        size_t pos = 0;
        for (size_t i = 0; i < hbCopied && pos + 4 < sizeof(hexPreview); ++i) {
            const int written = std::snprintf(
                hexPreview + pos, sizeof(hexPreview) - pos,
                i == 0 ? "%02X" : " %02X", hookBytes[i]);
            if (written > 0) pos += static_cast<size_t>(written);
        }
        LogLine("[VIEW-HOOK-DIAG] MH_CreateHook(%p) failed (%d, native=%p, hops=%d, bytes=[%s])",
                targetPtr, static_cast<int>(createStatus),
                reinterpret_cast<void*>(nativeAddr), hops, hexPreview);
        return false;
    }

    const MH_STATUS enableStatus = MH_EnableHook(targetPtr);
    if (enableStatus != MH_OK && enableStatus != MH_ERROR_ENABLED) {
        LogLine("[VIEW-HOOK-DIAG] MH_EnableHook(%p) failed (%d)", targetPtr, static_cast<int>(enableStatus));
        return false;
    }

    g_viewHook.nativeViewMatrixAddr = targetPtr;
    g_viewHook.nativeViewHookActive.store(true, std::memory_order_release);
    LogLine("[VIEW-HOOK-DIAG] Installed native via.Camera::get_ViewMatrix hook at %p (native=%p, wrapper=%p, hops=%d)",
            targetPtr, reinterpret_cast<void*>(nativeAddr), wrapperFn, hops);
    return true;
}

void TryResolveSdk() {
    auto& s = g_state.sdk;
    if (s.resolved && s.collisionHooked) return;
    const auto& api = API::get();
    if (!api) return;
    auto* tdb = api->tdb();
    if (!tdb) return;

    if (!s.resolved) {
        s.tdCameraManager = tdb->find_type("app.CameraManager");
        auto* tdInGameCamOp = tdb->find_type("app.cInGameCameraOperator");
        auto* tdGameCam = tdb->find_type("app.GameCameraController");
        auto* tdCamParam = tdb->find_type("ace.cCameraParam");

        s.tdSceneManager = tdb->find_type("via.SceneManager");
        auto* tdSceneView = tdb->find_type("via.SceneView");
        auto* tdViaCam = tdb->find_type("via.Camera");
        auto* tdComponent = tdb->find_type("via.Component");

        s.tdPlayerManager = tdb->find_type("app.PlayerManager");
        auto* tdManageInfo = tdb->find_type("app.cPlayerManageInfo");
        auto* tdGo = tdb->find_type("via.GameObject");
        auto* tdTf = tdb->find_type("via.Transform");
        auto* tdJoint = tdb->find_type("via.Joint");
        s.tdViaRenderMesh = tdb->find_type("via.render.Mesh");
        s.tdViaRenderStrands = tdb->find_type("via.render.Strands");
        auto* tdStr = tdb->find_type("System.String");
        auto* tdArr = tdb->find_type("System.Array");

        // 1. Always resolve core universal via.* engine bindings first
        if (s.tdSceneManager && tdSceneView && tdViaCam) {
            s.mGetMainView = FindFirstMethod(s.tdSceneManager, {"get_MainView", "getMainView"});
            s.mGetPrimaryCamera = FindFirstMethod(tdSceneView, {"get_PrimaryCamera", "get_CurrentCamera"});
            s.mCompGetGameObject = tdViaCam->find_method("get_GameObject");
            if (!s.mCompGetGameObject && tdComponent) {
                s.mCompGetGameObject = tdComponent->find_method("get_GameObject");
            }
            s.mViaCamGetFov = tdViaCam->find_method("get_FOV");
            s.mViaCamSetFov = tdViaCam->find_method("set_FOV");
            s.mViaCamGetNearClip = tdViaCam->find_method("get_NearClipPlane");
            s.mViaCamSetNearClip = tdViaCam->find_method("set_NearClipPlane");
            s.mViaCamGetVerticalEnable = tdViaCam->find_method("get_VerticalEnable");
            s.mViaCamGetViewMatrix = tdViaCam->find_method("get_ViewMatrix");
        }

        if (tdGo) {
            s.mGoGetTransform = tdGo->find_method("get_Transform");
            s.mGoGetName = tdGo->find_method("get_Name");
            s.mGoGetComponent = FindMethodWithParamCount(tdGo, "getComponent", 1u);
            s.mGoGetDrawSelf = FindFirstMethodInHierarchy(tdGo, {"get_DrawSelf"}, 0u);
            s.mGoSetDrawSelf = FindFirstMethodInHierarchy(tdGo, {"set_DrawSelf"}, 1u);
        }
        if (tdTf) {
            s.mTfGetPosition = tdTf->find_method("get_Position");
            s.mTfSetPosition = tdTf->find_method("set_Position");
            s.mTfGetRotation = tdTf->find_method("get_Rotation");
            s.mTfSetRotation = tdTf->find_method("set_Rotation");
            s.mTfGetWorldMatrix = tdTf->find_method("get_WorldMatrix");
            s.mTfGetParent = tdTf->find_method("get_Parent");
            s.mTfGetJointByName = tdTf->find_method("getJointByName");
            s.mTfGetJoints = tdTf->find_method("get_Joints");
            s.mTfGetChild = tdTf->find_method("get_Child");
            s.mTfGetNext = tdTf->find_method("get_Next");
            s.mTfGetGameObject = tdTf->find_method("get_GameObject");
        }
        if (tdJoint) {
            s.mJointGetName = tdJoint->find_method("get_Name");
            s.mJointGetPosition = tdJoint->find_method("get_Position");
            s.mJointGetWorldMatrix = tdJoint->find_method("get_WorldMatrix");
            s.mJointGetLocalScale = tdJoint->find_method("get_LocalScale");
            s.mJointSetLocalScale = tdJoint->find_method("set_LocalScale");
            s.mJointGetRotation = tdJoint->find_method("get_Rotation");
            s.mJointSetRotation = tdJoint->find_method("set_Rotation");
        }
        if (s.tdViaRenderMesh) {
            s.meshRuntimeType = s.tdViaRenderMesh->get_runtime_type();
            s.mMeshGetDrawDefault = FindFirstMethodInHierarchy(s.tdViaRenderMesh, {"get_DrawDefault"}, 0u);
            s.mMeshSetDrawDefault = FindFirstMethodInHierarchy(s.tdViaRenderMesh, {"set_DrawDefault"}, 1u);
            s.mMeshGetEnabled = FindFirstMethodInHierarchy(s.tdViaRenderMesh, {"get_Enabled"}, 0u);
            s.mMeshSetEnabled = FindFirstMethodInHierarchy(s.tdViaRenderMesh, {"set_Enabled"}, 1u);
        }
        if (s.tdViaRenderStrands) {
            s.strandsRuntimeType = s.tdViaRenderStrands->get_runtime_type();
            s.mStrandsGetDrawDefault = FindFirstMethodInHierarchy(s.tdViaRenderStrands, {"get_DrawDefault"}, 0u);
            s.mStrandsSetDrawDefault = FindFirstMethodInHierarchy(s.tdViaRenderStrands, {"set_DrawDefault"}, 1u);
            s.mStrandsGetEnabled = FindFirstMethodInHierarchy(s.tdViaRenderStrands, {"get_Enabled"}, 0u);
            s.mStrandsSetEnabled = FindFirstMethodInHierarchy(s.tdViaRenderStrands, {"set_Enabled"}, 1u);
        }
        if (tdStr) {
            s.mStrGetLength = tdStr->find_method("get_Length");
            s.mStrGetChars = tdStr->find_method("get_Chars");
        }
        if (tdArr) {
            s.mArrGetLength = tdArr->find_method("get_Length");
            s.mArrGetValue = FindMethodWithParamCount(tdArr, "GetValue", 1u);
        }
        s.tdRenderConfig = tdb->find_type("via.render.RenderConfig");
        if (s.tdRenderConfig) {
            s.mRcGetMotionBlur = FindFirstMethodInHierarchy(s.tdRenderConfig, {"get_MotionBlurEnable"}, 0u);
            s.mRcSetMotionBlur = FindFirstMethodInHierarchy(s.tdRenderConfig, {"set_MotionBlurEnable"}, 1u);
            s.mRcGetLensDist = FindFirstMethodInHierarchy(s.tdRenderConfig, {"get_LensDistortionSetting"}, 0u);
            s.mRcSetLensDist = FindFirstMethodInHierarchy(s.tdRenderConfig, {"set_LensDistortionSetting"}, 1u);
            s.mRcGetLensFlare = FindFirstMethodInHierarchy(s.tdRenderConfig, {"get_LensFlareEnable"}, 0u);
            s.mRcSetLensFlare = FindFirstMethodInHierarchy(s.tdRenderConfig, {"set_LensFlareEnable"}, 1u);
            s.mRcGetVSync = FindFirstMethodInHierarchy(s.tdRenderConfig, {"get_VSync"}, 0u);
            s.mRcSetVSync = FindFirstMethodInHierarchy(s.tdRenderConfig, {"set_VSync"}, 1u);
        }

        // 2. Resolve app.PlayerManager across RE Engine TDB naming variants
        if (s.tdPlayerManager) {
            s.mGetControllingPlayer = FindFirstMethod(
                s.tdPlayerManager,
                {"getControllingPlayer", "get_MasterPlayer", "getMasterPlayer",
                 "get_Player", "getPlayer", "get_PlayerGameObject", "getPlayerGameObject",
                 "get_CurrentPlayer", "get_PlayerObject", "getPlayerInfo", "get_PlayerInfo",
                 "get_PlayerCharacter", "getPlayerCharacter"});
            s.mPlayerIsAutoMove = FindFirstMethodInHierarchy(s.tdPlayerManager, {"get_IsAutoMove"}, 0u);
            s.mPlayerIsMenuEnabled = FindFirstMethodInHierarchy(s.tdPlayerManager, {"get_IsMenuEnabled"}, 0u);
            s.mPlayerReadyForEvent = FindFirstMethodInHierarchy(s.tdPlayerManager, {"isPlayerReadyForEvent"}, 0u);
        }
        if (tdManageInfo) {
            s.mGetManageObject = FindFirstMethod(
                tdManageInfo,
                {"get_Object", "get_GameObject", "get_PlayerObject", "get_CharacterObject"});
        }

        // 3. Resolve app.CameraManager / app.cInGameCameraOperator / Path 1 bindings
        if (s.tdCameraManager) {
            s.mGetInGameCamOp = FindFirstMethod(
                s.tdCameraManager,
                {"get_InGameCamera", "get__InGameCameraOperator", "get_InGameCameraOperator", "getInGameCameraOperator"});
            s.mCamMgrGetPrimaryCamera = FindFirstMethod(s.tdCameraManager, {"get_PrimaryCamera"});
            s.mCamMgrGetCurrentCtrl = FindFirstMethodInHierarchy(
                s.tdCameraManager,
                {"get_CurrentCameraController", "getCurrentCameraController",
                 "get_ActiveCameraController", "getActiveCameraController", "get_PrimaryCameraController"},
                0u);
            s.mCamMgrIsCutScene = FindFirstMethodInHierarchy(
                s.tdCameraManager,
                {"isCutSceneCamera", "isCutsceneCamera", "get_IsCutSceneCamera",
                 "isPlayingCutScene", "get_IsPlayingCutScene", "isCutScene", "get_IsCutScene"},
                0u);
            s.mCamMgrIsPhotoActive = FindFirstMethodInHierarchy(
                s.tdCameraManager,
                {"IsPhotographCameraActive", "isPhotographCameraActive"},
                0u);
        }

        s.tdMovieManager = tdb->find_type("app.MovieManager");
        if (s.tdMovieManager) {
            s.movieManagerTypeName = "app.MovieManager";
            s.mMovieIsPlaying = FindFirstMethodInHierarchy(
                s.tdMovieManager,
                {"isPlaying", "get_IsPlaying", "isPlay", "get_IsPlay", "isMoviePlaying", "get_IsMoviePlaying"},
                0u);
        }

        constexpr const char* kTimelineTypes[] = {
            "app.TimelineEventManager",
            "ace.TimelineEventManager",
            "app.CutSceneManager",
            "app.CutsceneManager",
            "app.EventManager",
        };
        for (const char* tName : kTimelineTypes) {
            if (auto* tdEv = tdb->find_type(tName)) {
                s.tdTimelineEventManager = tdEv;
                s.timelineEventManagerTypeName = tName;
                s.mTimelineIsPlaying = FindFirstMethodInHierarchy(
                    tdEv,
                    {"isPlaying", "get_IsPlaying", "isPlay", "get_IsPlay",
                     "isPlayingEvent", "isEventPlaying", "get_IsEventPlaying",
                     "isCutScenePlaying", "isCutscenePlaying", "get_IsCutScenePlaying"},
                    0u);
                break;
            }
        }
        if (tdInGameCamOp) {
            s.mGetGameCamera = FindFirstMethod(
                tdInGameCamOp,
                {"get__GameCamera", "get_GameCamera", "getGameCamera"});
            s.mInGameGetActiveCamType = FindFirstMethod(
                tdInGameCamOp,
                {"getActiveCameraType", "get_ActiveCameraType"});
            s.mInGameCheckOverwriteIsInGame = FindFirstMethod(
                tdInGameCamOp,
                {"checkOverwriteCameraIsInGame"});
            s.mInGameGetCamController = FindMethodWithParamCount(tdInGameCamOp, "getCameraController", 1u);
        }
        if (tdGameCam) {
            s.mGetCurrentParam = FindFirstMethod(
                tdGameCam,
                {"get_CurrentParam", "get__CurrentParam", "getCurrentParam"});
            s.mGetIsNormalMode = FindFirstMethod(tdGameCam, {"get_IsNormalMode", "isNormalMode"});
            s.mIsTalkingCamera = FindFirstMethod(tdGameCam, {"isTalkingCamera", "get_IsTalkingCamera"});
            s.mGameCamIsInputRotFix = FindFirstMethodInHierarchy(
                tdGameCam, {"isInputRotationFix", "checkInputRotationFix"}, 0u);
        }
        if (s.tdCameraManager) {
            s.mCamMgrGetActiveLayer = FindMethodWithParamCount(s.tdCameraManager, "getActiveLayer", 1u);
            s.mCamMgrGetActiveOverwriteCam = FindMethodWithParamCount(s.tdCameraManager, "getActiveOverwriteCamera", 1u);
        }
        if (tdCamParam) {
            s.mParamGetEyePos = tdCamParam->find_method("get_EyePos");
            s.mParamSetEyePos = tdCamParam->find_method("set_EyePos");
            s.mParamGetLookAtPos = tdCamParam->find_method("get_LookAtPos");
            s.mParamSetLookAtPos = tdCamParam->find_method("set_LookAtPos");
            s.mParamGetFov = tdCamParam->find_method("get_FOV");
            s.mParamSetFov = tdCamParam->find_method("set_FOV");
            s.mParamGetRoll = tdCamParam->find_method("get_RollDegree");
            s.mParamSetRoll = tdCamParam->find_method("set_RollDegree");
        }

        struct HookCandidate {
            const char* typeName;
            const char* methodName;
        };
        constexpr HookCandidate kHookCandidates[] = {
            {"app.mcCam_CameraCollision", "update"},
            {"ace.mcCam_CameraCollision", "update"},
            {"app.mcCam_Collision", "update"},
            {"app.GameCameraController", "lateUpdate"},
            {"app.GameCameraController", "update"},
            {"app.cInGameCameraOperator", "lateUpdate"},
            {"app.cInGameCameraOperator", "update"},
        };
        for (const auto& cand : kHookCandidates) {
            if (auto* tdHook = tdb->find_type(cand.typeName)) {
                if (auto* mHook = tdHook->find_method(cand.methodName)) {
                    s.mMcCamCollisionUpdate = mHook;
                    s.hookedMethodLabel = std::string(cand.typeName) + "::" + cand.methodName;
                    break;
                }
            }
        }

        if (!s.handProbeLogged) {
            ProbeReInteractionCapabilities(tdb);
        }

        const bool path1Ready =
            s.mGetInGameCamOp && s.mGetGameCamera && s.mGetCurrentParam &&
            s.mParamGetEyePos && s.mParamSetEyePos &&
            s.mParamGetLookAtPos && s.mParamSetLookAtPos &&
            s.mParamGetFov && s.mParamSetFov &&
            s.mMcCamCollisionUpdate;

        const bool path2Ready =
            s.tdSceneManager && s.mGetMainView && s.mGetPrimaryCamera && s.mCompGetGameObject &&
            s.mGoGetTransform && (s.mTfGetWorldMatrix || s.mTfGetPosition) &&
            s.mTfSetPosition && s.mTfGetRotation && s.mTfSetRotation;

        if (!s.loggedTdbDiagnostics) {
            s.loggedTdbDiagnostics = true;
            LogLine("[TDB-DIAG] Types: CamMgr=%p InGameOp=%p GameCam=%p CamParam=%p PlayerMgr=%p SceneMgr=%p ViaCam=%p Go=%p Tf=%p Joint=%p Mesh=%p",
                    s.tdCameraManager, tdInGameCamOp, tdGameCam, tdCamParam, s.tdPlayerManager,
                    s.tdSceneManager, tdViaCam, tdGo, tdTf, tdJoint, s.tdViaRenderMesh);
            LogLine("[TDB-DIAG] Methods: inGameOp=%p activeCamType=%p overwriteInGame=%p gameCam=%p curParam=%p eye=(%d,%d) look=(%d,%d) fov=(%d,%d) hook=%s(%p) mainView=%p primCam=%p camGo=%p viaFov=(%d,%d) tfPos=(%d,%d) tfRot=(%d,%d) tfWM=%p jointWM=%p player=%p manageGo=%p",
                    s.mGetInGameCamOp, s.mInGameGetActiveCamType, s.mInGameCheckOverwriteIsInGame,
                    s.mGetGameCamera, s.mGetCurrentParam,
                    s.mParamGetEyePos ? 1 : 0, s.mParamSetEyePos ? 1 : 0,
                    s.mParamGetLookAtPos ? 1 : 0, s.mParamSetLookAtPos ? 1 : 0,
                    s.mParamGetFov ? 1 : 0, s.mParamSetFov ? 1 : 0,
                    s.hookedMethodLabel.empty() ? "<none>" : s.hookedMethodLabel.c_str(), s.mMcCamCollisionUpdate,
                    s.mGetMainView, s.mGetPrimaryCamera, s.mCompGetGameObject,
                    s.mViaCamGetFov ? 1 : 0, s.mViaCamSetFov ? 1 : 0,
                    s.mTfGetPosition ? 1 : 0, s.mTfSetPosition ? 1 : 0,
                    s.mTfGetRotation ? 1 : 0, s.mTfSetRotation ? 1 : 0,
                    s.mTfGetWorldMatrix, s.mJointGetWorldMatrix,
                    s.mGetControllingPlayer, s.mGetManageObject);
            LogLine("[TDB-DIAG] extCutMethods=(camCtrl=%p, camCut=%p, photo=%p, movie=%s:%p, timeline=%s:%p)",
                    s.mCamMgrGetCurrentCtrl, s.mCamMgrIsCutScene, s.mCamMgrIsPhotoActive,
                    s.movieManagerTypeName.empty() ? "<none>" : s.movieManagerTypeName.c_str(), s.mMovieIsPlaying,
                    s.timelineEventManagerTypeName.empty() ? "<none>" : s.timelineEventManagerTypeName.c_str(), s.mTimelineIsPlaying);
            LogFilteredTypeMethods("CameraManagerHierarchy", s.tdCameraManager);
            LogFilteredTypeMethods("MovieManagerHierarchy", s.tdMovieManager);
            LogFilteredTypeMethods("TimelineEventManagerHierarchy", s.tdTimelineEventManager);
            LogLine("[TDB-SIG] tfGetPos=%s tfSetPos=%s tfGetRot=%s tfSetRot=%s tfWM=%s jGetPos=%s jWM=%s jGetRot=%s jSetRot=%s viaView=%s camLayer=%s camOv=%s camCtrl1=%s strands=%p(%p/%p)",
                    FormatMethodSig(s.mTfGetPosition).c_str(),
                    FormatMethodSig(s.mTfSetPosition).c_str(),
                    FormatMethodSig(s.mTfGetRotation).c_str(),
                    FormatMethodSig(s.mTfSetRotation).c_str(),
                    FormatMethodSig(s.mTfGetWorldMatrix).c_str(),
                    FormatMethodSig(s.mJointGetPosition).c_str(),
                    FormatMethodSig(s.mJointGetWorldMatrix).c_str(),
                    FormatMethodSig(s.mJointGetRotation).c_str(),
                    FormatMethodSig(s.mJointSetRotation).c_str(),
                    FormatMethodSig(s.mViaCamGetViewMatrix).c_str(),
                    FormatMethodSig(s.mCamMgrGetActiveLayer).c_str(),
                    FormatMethodSig(s.mCamMgrGetActiveOverwriteCam).c_str(),
                    FormatMethodSig(s.mInGameGetCamController).c_str(),
                    s.tdViaRenderStrands,
                    s.mStrandsSetDrawDefault,
                    s.mStrandsSetEnabled);

            if (!path1Ready || !s.mGetControllingPlayer) {
                LogTypeMethodSample("CameraManager", s.tdCameraManager);
                LogTypeMethodSample("InGameCameraOperator", tdInGameCamOp);
                LogTypeMethodSample("GameCameraController", tdGameCam);
                LogTypeMethodSample("CameraParam", tdCamParam);
                LogTypeMethodSample("PlayerManager", s.tdPlayerManager);
            }
            if (!path2Ready) {
                LogTypeMethodSample("ViaCamera", tdViaCam);
                LogTypeMethodSample("ViaTransform", tdTf);
            }
        }

        if (path1Ready) {
            s.collisionHookId = s.mMcCamCollisionUpdate->add_hook(&PreCollisionUpdate, &PostCollisionUpdate, false);
            if (s.collisionHookId != 0u) {
                s.paramPathActive = true;
                s.viaCameraFallbackActive = false;
                s.resolved = true;
                s.collisionHooked = true;
                LogLine("Resolved & hooked Path 1 %s (hookId=%u, PlayerMgr=%d, MeshType=%p)",
                        s.hookedMethodLabel.c_str(), s.collisionHookId,
                        s.mGetControllingPlayer ? 1 : 0, s.meshRuntimeType);
            }
        }
        if (!s.collisionHooked && path2Ready) {
            const bool viewHookReady = InstallNativeViewMatrixHook();
            s.paramPathActive = false;
            s.viaCameraFallbackActive = true;
            s.resolved = true;
            s.collisionHooked = true;
            LogLine("Armed Path 2 universal via.Camera/via.Transform FPP bridge (viewHook=%d, viaCamFov=%d, playerMgr=%d, activeCamType=%d, overwriteChk=%d, worldMat=%d/%d, MeshType=%p)",
                    viewHookReady ? 1 : 0,
                    (s.mViaCamGetFov && s.mViaCamSetFov) ? 1 : 0,
                    s.mGetControllingPlayer ? 1 : 0,
                    s.mInGameGetActiveCamType ? 1 : 0,
                    s.mInGameCheckOverwriteIsInGame ? 1 : 0,
                    s.mTfGetWorldMatrix ? 1 : 0,
                    s.mJointGetWorldMatrix ? 1 : 0,
                    s.meshRuntimeType);
        }
    }
}

float ComputeBodyTurnDtSeconds() {
    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 72.0f;
    if (g_state.hasLastBodyTurnTime) {
        const double elapsed = std::chrono::duration<double>(now - g_state.lastBodyTurnTime).count();
        if (elapsed >= (1.0 / 240.0) && elapsed <= 0.1) {
            dt = static_cast<float>(elapsed);
        } else if (elapsed > 0.1) {
            dt = 0.05f;
        }
    }
    g_state.lastBodyTurnTime = now;
    g_state.hasLastBodyTurnTime = true;
    return dt;
}

float ComputeSpineTurnDtSeconds() {
    const auto now = std::chrono::steady_clock::now();
    float dt = 1.0f / 72.0f;
    if (g_state.hasLastSpineTurnTime) {
        const double elapsed = std::chrono::duration<double>(now - g_state.lastSpineTurnTime).count();
        if (elapsed >= (1.0 / 240.0) && elapsed <= 0.1) {
            dt = static_cast<float>(elapsed);
        } else if (elapsed > 0.1) {
            dt = 0.05f;
        }
    }
    g_state.lastSpineTurnTime = now;
    g_state.hasLastSpineTurnTime = true;
    return dt;
}

void ApplyBodyYawFollowRoot(API::VMContext* ctx, float dtSec) {
    auto& s = g_state.sdk;
    if (!g_state.fppActiveThisFrame || g_state.isTalkingCamera || g_state.isEnemyLockOnActive ||
        !g_state.hasLastFppForward || g_state.cachedLocomotionSpeedMps > 0.30f) {
        g_state.bodyTurnActive = false;
        return;
    }
    if (!s.mGoGetTransform || !s.mTfGetRotation || !s.mTfSetRotation) {
        return;
    }
    API::ManagedObject* playerGo = GetPlayerObject(ctx);
    if (!playerGo) return;

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return;

    Vec4 rr{0.0f, 0.0f, 0.0f, 1.0f};
    if (!SafeCallVec4Out(s.mTfGetRotation, ctx, rootTf, &rr)) return;

    const float triggerDeg = g_state.hmdHasLiveRotation ? 5.0f : 4.0f;
    const BodyYawFollowResult step = ComputeBodyYawFollowStep(
        {rr.x, rr.y, rr.z, rr.w}, g_state.lastFppFlatForward, dtSec,
        triggerDeg, 1.5f, 18.0f, &g_state.bodyTurnActive, 9.5f);
    if (step.shouldTurn) {
        const Vec4 newRotVec{step.newRootRot.x, step.newRootRot.y, step.newRootRot.z, step.newRootRot.w};
        SafeCallVec4In(s.mTfSetRotation, ctx, rootTf, &newRotVec);
    }
}

void ApplyBodyFollowSpineTwist(API::ManagedObject* playerGo, API::VMContext* ctx, float dtSec) {
    auto& s = g_state.sdk;
    if (!g_state.fppActiveThisFrame || g_state.isTalkingCamera || g_state.isEnemyLockOnActive ||
        !g_state.hasLastFppForward || !playerGo) {
        g_state.bodyTurnActive = false;
        g_state.smoothedSpineTwistRad = 0.0f;
        return;
    }
    if (!s.mGoGetTransform || !s.mTfGetRotation) {
        return;
    }

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return;

    Vec4 rr{0.0f, 0.0f, 0.0f, 1.0f};
    if (!SafeCallVec4Out(s.mTfGetRotation, ctx, rootTf, &rr)) return;

    const float triggerDeg = 4.0f;
    const BodyYawFollowResult postBehav = ComputeBodyYawFollowStep(
        {rr.x, rr.y, rr.z, rr.w}, g_state.lastFppFlatForward, dtSec, triggerDeg, 1.5f, 18.0f);
    const float twistRad = ComputeResidualSpineTwistRad(
        postBehav.deltaYawRad, triggerDeg, 65.0f, dtSec, g_state.smoothedSpineTwistRad);

    int twistedJoints = 0;
    if (std::fabs(twistRad) > 0.005f && s.mJointGetRotation && s.mJointSetRotation) {
        const auto& api = API::get();
        const float halfTwist = 0.5f * twistRad;
        const Quat qTwist = QuatFromAxisY(halfTwist);
        API::ManagedObject* cachedSpines[2] = {g_state.cachedSpine0JointObj, g_state.cachedSpine1JointObj};
        const std::string* spineNames[2] = {&g_state.cachedSpine0Name, &g_state.cachedSpine1Name};
        for (int idx = 0; idx < 2; ++idx) {
            API::ManagedObject* jObj = cachedSpines[idx];
            if (!jObj) {
                const std::string* spName = spineNames[idx];
                if (!spName || spName->empty() || !api || !s.mTfGetJointByName) continue;
                std::wstring wName(spName->begin(), spName->end());
                API::ManagedObject* mStr = api->create_managed_string(wName.c_str());
                if (!mStr || !SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, mStr, true, &jObj) || !jObj) continue;
            }

            Vec4 jRot{0.0f, 0.0f, 0.0f, 1.0f};
            if (!SafeCallVec4Out(s.mJointGetRotation, ctx, jObj, &jRot)) continue;
            const float lsq = jRot.x * jRot.x + jRot.y * jRot.y + jRot.z * jRot.z + jRot.w * jRot.w;
            if (!std::isfinite(lsq) || lsq < 0.5f || lsq > 1.5f) continue;

            const Quat newJ = stereix::re_bridge::NormalizeQuat(
                QuatMul(qTwist, NormalizeQuat(jRot.x, jRot.y, jRot.z, jRot.w)));
            const Vec4 newJVec{newJ.x, newJ.y, newJ.z, newJ.w};
            if (SafeCallVec4In(s.mJointSetRotation, ctx, jObj, &newJVec)) {
                ++twistedJoints;
            }
        }
    }

    if (g_state.lastBodyYawDiagFrame == 0u ||
        (g_state.presentFrames - g_state.lastBodyYawDiagFrame) >= 180u) {
        g_state.lastBodyYawDiagFrame = g_state.presentFrames;
        constexpr float kRadToDeg = 57.2957795f;
        LogLine("[BODY-YAW-DIAG] residual=%.1fdeg spineTwist=%.1fdeg joints=%d rootTurnCap=%d",
                postBehav.deltaYawRad * kRadToDeg,
                twistRad * kRadToDeg,
                twistedJoints,
                s.mTfSetRotation ? 1 : 0);
    }
}

void OnPreUpdateBehavior() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    ++g_state.preBehavCalls;
    if (!g_state.sdk.collisionHooked) return;
    if (const auto& api = API::get()) {
        if (auto* ctx = api->get_vm_context()) {
            RestoreSavedCameraParam(ctx);
            if (!g_state.fppActiveThisFrame || g_state.pendingMainThreadRestore) {
                RestoreSavedViaCamera(ctx);
            }
            if (g_state.pendingMainThreadRestore) {
                PublishFppViewState(false, nullptr, Mat4{});
                RestoreVisualHiding(ctx);
                g_state.fppActiveThisFrame = false;
                g_state.reqFppZeroStreak = 0u;
                g_state.lastAppliedFppFov = 0.0f;
                g_state.isEnemyLockOnActive = false;
                g_state.hasNeutralHmdPos = false;
                g_state.hasPrevLocomotionRootXZ = false;
                g_state.hasLastFppSolveInputs = false;
                g_state.anchorState.initialized = false;
                g_state.anchorState.hasLastRootXZ = false;
                g_state.hasLastFppForward = false;
                g_state.bodyTurnActive = false;
                g_state.smoothedSpineTwistRad = 0.0f;
                g_state.locoHeadFollow = {};
                g_state.cachedLocomotionSpeedMps = 0.0f;
                g_state.pendingMainThreadRestore = false;
            } else {
                const float dtSec = ComputeBodyTurnDtSeconds();
                ApplyBodyYawFollowRoot(ctx, dtSec);
            }
        }
    }
}

void OnPostUpdateCamera() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    if (!g_state.sdk.resolved || !g_state.sdk.viaCameraFallbackActive) return;
    if (const auto& api = API::get()) {
        if (auto* ctx = api->get_vm_context()) {
            ApplyViaCameraFallback(ctx, "UpdateCamera");
        }
    }
}

void OnPostUpdateMotion() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    ++g_state.postMotionCalls;
    if (!g_state.sdk.collisionHooked) return;
    const auto& api = API::get();
    auto* ctx = api ? api->get_vm_context() : nullptr;
    if (!ctx) return;

    API::ManagedObject* playerGo = GetPlayerObject(ctx);
    if (playerGo) {
        // Capture fresh animated head & root world positions once per frame before re-applying scale hide
        Vec3 headPos{};
        ReadPlayerHeadPosition(playerGo, ctx, headPos);
    }

    // Apply FPP camera pose + FOV early at UpdateMotion (before downstream render-prep reads via.Camera::FOV)
    if (g_state.sdk.viaCameraFallbackActive && g_state.lastPath2ApplyPresentFrame != g_state.presentFrames) {
        ApplyViaCameraFallback(ctx, "UpdateMotion");
    }

    if (playerGo) {
        if (g_state.fppActiveThisFrame) {
            ApplyBodyFollowSpineTwist(playerGo, ctx, ComputeSpineTurnDtSeconds());
            ApplyJointAndMeshHiding(playerGo, ctx);
        } else if (!g_state.hiddenJoints.empty() || !g_state.hiddenMeshes.empty() || !g_state.hiddenGameObjects.empty()) {
            RestoreVisualHiding(ctx);
        }
    }
}

void OnPreBeginRendering() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    ++g_state.preBeginRenderCalls;
    if (!g_state.sdk.collisionHooked) return;
    if (const auto& api = API::get()) {
        if (auto* ctx = api->get_vm_context()) {
            if (g_state.sdk.viaCameraFallbackActive && g_state.lastPath2ApplyPresentFrame != g_state.presentFrames) {
                ApplyViaCameraFallback(ctx, "BeginRendering");
            }
            if (g_state.fppActiveThisFrame) {
                if (g_viewHook.nativeViewHookActive.load(std::memory_order_acquire) &&
                    g_state.hasLastFppSolveInputs &&
                    g_state.savedViaCam.valid && g_state.savedViaCam.viaCam && g_state.shared) {
                    UpdateHmdMotionState(g_state.shared->frameInput.headPose);
                    const ComputedFppCamera freshFpp = stereix::re_bridge::ComputeFirstPersonCamera(
                        g_state.lastOrigEyeForRefresh,
                        g_state.lastOrigLookAtForRefresh,
                        g_state.lastOrigFovForRefresh,
                        0.0f,
                        g_state.lastHasHeadAnchorForRefresh,
                        g_state.lastHeadPosForRefresh,
                        g_state.lastRequestedFppForRefresh,
                        g_state.shared->frameInput.headPose,
                        g_state.hasNeutralHmdPos,
                        g_state.neutralHmdPos,
                        g_state.lastValidFlatForward,
                        g_state.lastHasVertEnableForRefresh,
                        g_state.lastVertEnableForRefresh,
                        g_state.lastPreserveGamePitchForRefresh,
                        g_state.cachedHeadUsedEyeMidpoint,
                        &g_state.shared->frameInput.eyeFov[0],
                        &g_state.shared->frameInput.eyeFov[1]);
                    if (freshFpp.applied) {
                        const Mat4 freshViewMat = BuildViewMatrixFromPose(freshFpp.eyePos, freshFpp.cameraQuat);
                        PublishFppViewState(
                            true, g_state.savedViaCam.viaCam,
                            freshViewMat);
                        const bool refreshFovVert = g_state.lastHasVertEnableForRefresh
                            ? g_state.lastVertEnableForRefresh
                            : (g_state.lastOrigFovForRefresh < 68.0f);
                        PublishOutputCamera(
                            g_state.shared, freshViewMat, freshFpp.fovDeg, refreshFovVert,
                            0.045f, 1000.0f, g_state.shared->frameInput.framePoseId);
                    }
                }
                if (g_state.savedViaCam.valid && g_state.savedViaCam.viaCam &&
                    g_state.lastAppliedFppFov > 10.0f && g_state.sdk.mViaCamSetFov) {
                    SafeCallSetFloat(g_state.sdk.mViaCamSetFov, ctx, g_state.savedViaCam.viaCam, g_state.lastAppliedFppFov);
                }
                EnsureViaCameraNearClip(ctx, 0.045f, nullptr, nullptr);
            }
        }
    }
}

void OnPresent() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);

    ++g_state.presentFrames;
    EnsureSharedBridge();
    EnsureAndServiceHandInteractionBridge();

    if (!g_state.sdk.collisionHooked &&
        (g_state.lastTdbAttemptFrame == 0u || (g_state.presentFrames - g_state.lastTdbAttemptFrame) >= 30u)) {
        g_state.lastTdbAttemptFrame = g_state.presentFrames;
        TryResolveSdk();
    }

    if (g_state.shared && g_state.presentFrames > g_state.lastCollisionPresentFrame + 15u) {
        PublishFppViewState(false, nullptr, Mat4{});
        g_state.pendingMainThreadRestore = true;
        g_state.fppActiveThisFrame = false;
        g_state.reqFppZeroStreak = 0u;
        g_state.lastAppliedFppFov = 0.0f;
        g_state.isEnemyLockOnActive = false;
        g_state.hasNeutralHmdPos = false;
        g_state.hasPrevLocomotionRootXZ = false;
        g_state.hasLastFppSolveInputs = false;
        g_state.anchorState.initialized = false;
        g_state.anchorState.hasLastRootXZ = false;
        g_state.cutsceneHysteresis = {};
        g_state.hasLastFppForward = false;
        g_state.bodyTurnActive = false;
        g_state.smoothedSpineTwistRad = 0.0f;
        g_state.locoHeadFollow = {};
        g_state.cachedLocomotionSpeedMps = 0.0f;
        g_state.shared->frameOutput.cameraWriteApplied = 0u;
        g_state.shared->frameOutput.renderedPoseId = 0u;
        g_state.shared->frameOutput.hasAuthoritativeCamera = 0u;
        g_state.shared->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        g_state.shared->frameOutput.sceneHint = STEREIX_SCENE_HINT_MAIN_MENU;
    }
}

void CleanupOnDetach() {
    g_state.shuttingDown.store(true, std::memory_order_release);
    PublishFppViewState(false, nullptr, Mat4{});
    RestoreVrHostilePostFx(nullptr, false);
    ReleaseCachedPlayerJointRefs(false);
    if (g_viewHook.nativeViewHookActive.exchange(false, std::memory_order_acq_rel) &&
        g_viewHook.nativeViewMatrixAddr) {
        MH_DisableHook(g_viewHook.nativeViewMatrixAddr);
        MH_RemoveHook(g_viewHook.nativeViewMatrixAddr);
        g_viewHook.nativeViewMatrixAddr = nullptr;
    }
    if (g_viewHook.minhookInitialized.exchange(false, std::memory_order_acq_rel)) {
        MH_Uninitialize();
    }
    if (g_state.shared) {
        g_state.shared->frameOutput.cameraWriteApplied = 0u;
        g_state.shared->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        UnmapViewOfFile(g_state.shared);
        g_state.shared = nullptr;
    }
    if (g_state.mapHandle) {
        CloseHandle(g_state.mapHandle);
        g_state.mapHandle = nullptr;
    }
    if (g_state.handShared) {
        g_state.handShared->descriptor.supportedCapabilities = STEREIX_INTERACT_CAP_NONE;
        UnmapViewOfFile(g_state.handShared);
        g_state.handShared = nullptr;
    }
    if (g_state.handMapHandle) {
        CloseHandle(g_state.handMapHandle);
        g_state.handMapHandle = nullptr;
    }
    if (g_state.logFile) {
        std::fclose(g_state.logFile);
        g_state.logFile = nullptr;
    }
}

} // namespace

extern "C" __declspec(dllexport) void reframework_plugin_required_version(REFrameworkPluginVersion* version) {
    if (!version) return;
    version->major = REFRAMEWORK_PLUGIN_VERSION_MAJOR;
    version->minor = REFRAMEWORK_PLUGIN_VERSION_MINOR;
    version->patch = REFRAMEWORK_PLUGIN_VERSION_PATCH;
    version->game_name = nullptr; // Universal RE Engine TDB reflection
}

extern "C" __declspec(dllexport) bool reframework_plugin_initialize(const REFrameworkPluginInitializeParam* param) {
    if (!param || !param->functions) return false;
    API::initialize(param);

    std::lock_guard<std::mutex> lock(g_state.mutex);
    LogLine("Initialized Stereix RE Engine Layer 2 adapter plugin (v%u)", STEREIX_ADAPTER_ABI_VERSION);
    EnsureSharedBridge();

    param->functions->on_present(&OnPresent);
    param->functions->on_pre_application_entry("UpdateBehavior", &OnPreUpdateBehavior);
    param->functions->on_post_application_entry("UpdateCamera", &OnPostUpdateCamera);
    param->functions->on_post_application_entry("UpdateMotion", &OnPostUpdateMotion);
    param->functions->on_pre_application_entry("BeginRendering", &OnPreBeginRendering);
    return true;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        CleanupOnDetach();
    } else if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
