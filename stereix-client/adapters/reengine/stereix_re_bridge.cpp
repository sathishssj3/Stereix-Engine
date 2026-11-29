#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "reframework/API.hpp"
#include "stereix/engine_adapter_abi.h"
#include "stereix_re_bridge_math.h"

namespace {

using namespace reframework;
using stereix::re_bridge::ComputedFppCamera;
using stereix::re_bridge::ShouldHideAccessoryName;
using stereix::re_bridge::Vec3;
using stereix::re_bridge::Vec4;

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
    bool usedDrawDefault = false;
    bool origFlag = true;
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

struct SdkMethods {
    bool resolved = false;
    bool collisionHooked = false;
    unsigned int collisionHookId = 0;

    // Camera types & methods
    API::TypeDefinition* tdCameraManager = nullptr;
    API::Method* mGetInGameCamOp = nullptr;
    API::Method* mGetGameCamera = nullptr;
    API::Method* mGetCurrentParam = nullptr;
    API::Method* mGetIsNormalMode = nullptr;
    API::Method* mIsTalkingCamera = nullptr;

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
    API::Method* mViaCamGetNearClip = nullptr;
    API::Method* mViaCamSetNearClip = nullptr;
    API::Method* mViaCamGetVerticalEnable = nullptr;

    // Player, Transform, Joints & Meshes
    API::TypeDefinition* tdPlayerManager = nullptr;
    API::Method* mGetControllingPlayer = nullptr;
    API::Method* mGetManageObject = nullptr;

    API::Method* mGoGetTransform = nullptr;
    API::Method* mGoGetName = nullptr;
    API::Method* mGoGetComponent = nullptr;

    API::Method* mTfGetPosition = nullptr;
    API::Method* mTfGetJointByName = nullptr;
    API::Method* mTfGetJoints = nullptr;
    API::Method* mTfGetChild = nullptr;
    API::Method* mTfGetNext = nullptr;
    API::Method* mTfGetGameObject = nullptr;

    API::Method* mJointGetName = nullptr;
    API::Method* mJointGetPosition = nullptr;
    API::Method* mJointGetLocalScale = nullptr;
    API::Method* mJointSetLocalScale = nullptr;

    API::TypeDefinition* tdViaRenderMesh = nullptr;
    API::ManagedObject* meshRuntimeType = nullptr;
    API::Method* mMeshGetDrawDefault = nullptr;
    API::Method* mMeshSetDrawDefault = nullptr;
    API::Method* mMeshGetEnabled = nullptr;
    API::Method* mMeshSetEnabled = nullptr;

    API::Method* mStrGetLength = nullptr;
    API::Method* mStrGetChars = nullptr;
    API::Method* mArrGetLength = nullptr;
    API::Method* mArrGetValue = nullptr;
};

struct BridgeRuntimeState {
    std::mutex mutex;
    FILE* logFile = nullptr;
    bool logInitAttempted = false;

    HANDLE mapHandle = nullptr;
    SharedBridgeState* shared = nullptr;
    bool sharedCreateAttempted = false;

    SdkMethods sdk{};
    uint64_t presentFrames = 0;
    uint64_t lastTdbAttemptFrame = 0;
    uint64_t lastCollisionPresentFrame = 0;
    uint64_t lastCameraApplyFrame = 0;

    bool isNormalMode = false;
    bool isTalkingCamera = false;
    bool fppActiveThisFrame = false;
    bool loggedBridgeConnected = false;
    bool loggedFirstCameraApply = false;

    // HMD / camera framing state
    bool hasNeutralHmdPos = false;
    Vec3 neutralHmdPos{0.0f, 0.0f, 0.0f};
    Vec3 lastValidFlatForward{0.0f, 0.0f, -1.0f};

    // Saved engine state for exact restoration
    SavedCameraParamState savedParam{};
    API::ManagedObject* modifiedViaCamera = nullptr;
    float origNearClip = 0.1f;
    bool nearClipOverridden = false;

    // Player skeleton / accessory state
    API::ManagedObject* lastPlayerObj = nullptr;
    bool hasCachedHeadAnchor = false;
    Vec3 cachedHeadAnchorPos{0.0f, 0.0f, 0.0f};
    std::string cachedHeadJointName;
    std::vector<std::string> cachedHideJointNames;
    std::vector<HiddenJointRecord> hiddenJoints;
    std::vector<HiddenMeshRecord> hiddenMeshes;

    std::atomic<bool> shuttingDown{false};
};

BridgeRuntimeState g_state;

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

void RestoreVisualHiding(API::VMContext* ctx) {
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
                API::Method* setter = hm.usedDrawDefault ? s.mMeshSetDrawDefault : s.mMeshSetEnabled;
                SafeCallSetBool(setter, ctx, hm.mesh, hm.origFlag);
                SafeRelease(hm.mesh);
            }
        }
        if (g_state.nearClipOverridden && g_state.modifiedViaCamera) {
            SafeCallSetFloat(s.mViaCamSetNearClip, ctx, g_state.modifiedViaCamera, g_state.origNearClip);
        }
    } else {
        for (const auto& hj : g_state.hiddenJoints) SafeRelease(hj.joint);
        for (const auto& hm : g_state.hiddenMeshes) SafeRelease(hm.mesh);
    }

    g_state.hiddenJoints.clear();
    g_state.hiddenMeshes.clear();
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

    if (!s.tdSceneManager || !s.mGetMainView || !s.mGetPrimaryCamera) return false;
    API::ManagedObject* sceneMgr = static_cast<API::ManagedObject*>(s.tdSceneManager->get_instance());
    if (!sceneMgr) return false;

    API::ManagedObject* mainView = nullptr;
    if (!SafeCallPtr(s.mGetMainView, ctx, sceneMgr, nullptr, false, &mainView) || !mainView) return false;

    API::ManagedObject* primaryCam = nullptr;
    if (!SafeCallPtr(s.mGetPrimaryCamera, ctx, mainView, nullptr, false, &primaryCam) || !primaryCam) return false;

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
    if (!api || !ctx || !s.tdPlayerManager || !s.mGetControllingPlayer || !s.mGetManageObject) {
        return nullptr;
    }
    API::ManagedObject* playerMgr = api->get_managed_singleton("app.PlayerManager");
    if (!playerMgr) return nullptr;

    API::ManagedObject* manageInfo = nullptr;
    if (!SafeCallPtr(s.mGetControllingPlayer, ctx, playerMgr, nullptr, false, &manageInfo) || !manageInfo) {
        return nullptr;
    }
    API::ManagedObject* playerGo = nullptr;
    SafeCallPtr(s.mGetManageObject, ctx, manageInfo, nullptr, false, &playerGo);
    return playerGo;
}

void DiscoverPlayerSkeletonAndMeshes(API::ManagedObject* playerGo, API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return;

    g_state.lastPlayerObj = playerGo;
    g_state.cachedHeadJointName.clear();
    g_state.cachedHideJointNames.clear();

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return;

    // 1. Resolve Head joint by canonical RE Engine names first
    constexpr const wchar_t* kHeadCandidates[] = {
        L"Head", L"head", L"J_Head", L"C_Head", L"J_Bip_C_Head", L"Head_00"
    };
    if (s.mTfGetJointByName) {
        for (const wchar_t* wname : kHeadCandidates) {
            API::ManagedObject* managedStr = api->create_managed_string(wname);
            API::ManagedObject* jObj = nullptr;
            if (managedStr && SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, managedStr, true, &jObj) && jObj) {
                char utf8[64]{};
                WideCharToMultiByte(CP_UTF8, 0, wname, -1, utf8, sizeof(utf8), nullptr, nullptr);
                g_state.cachedHeadJointName = utf8;
                g_state.cachedHideJointNames.emplace_back(utf8);
                break;
            }
        }
    }

    // 2. Scan full joint list to discover accessory joints (hair/cape/scarf/hood) or fallback Head joint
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
                if (g_state.cachedHeadJointName.empty()) {
                    std::string lower = jName;
                    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (lower.find("head") != std::string::npos &&
                        lower.find("hair") == std::string::npos &&
                        lower.find("shadow") == std::string::npos) {
                        g_state.cachedHeadJointName = jName;
                    }
                }
                if (ShouldHideAccessoryName(jName)) {
                    g_state.cachedHideJointNames.push_back(jName);
                }
            }
        }
    }

    LogLine("Player GO %p discovered: headJoint='%s', hideJoints=%zu, sampleJoints=[%s]",
            playerGo,
            g_state.cachedHeadJointName.empty() ? "<none>" : g_state.cachedHeadJointName.c_str(),
            g_state.cachedHideJointNames.size(),
            jointSampleLog.c_str());
}

bool ReadPlayerHeadPosition(API::ManagedObject* playerGo, API::VMContext* ctx, Vec3& outPos) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return false;

    if (playerGo != g_state.lastPlayerObj) {
        RestoreVisualHiding(ctx);
        DiscoverPlayerSkeletonAndMeshes(playerGo, ctx);
    }

    API::ManagedObject* rootTf = nullptr;
    if (!SafeCallPtr(s.mGoGetTransform, ctx, playerGo, nullptr, false, &rootTf) || !rootTf) return false;

    if (!g_state.cachedHeadJointName.empty() && s.mTfGetJointByName && s.mJointGetPosition) {
        std::wstring wHead(g_state.cachedHeadJointName.begin(), g_state.cachedHeadJointName.end());
        API::ManagedObject* managedStr = api->create_managed_string(wHead.c_str());
        API::ManagedObject* headJoint = nullptr;
        if (managedStr && SafeCallPtr(s.mTfGetJointByName, ctx, rootTf, managedStr, true, &headJoint) && headJoint) {
            Vec4 jPos{};
            if (SafeCallVec4Out(s.mJointGetPosition, ctx, headJoint, &jPos)) {
                outPos = {jPos.x, jPos.y, jPos.z};
                g_state.cachedHeadAnchorPos = outPos;
                g_state.hasCachedHeadAnchor = true;
                return true;
            }
        }
    }

    if (s.mTfGetPosition) {
        Vec4 rPos{};
        if (SafeCallVec4Out(s.mTfGetPosition, ctx, rootTf, &rPos)) {
            outPos = {rPos.x, rPos.y + 1.62f, rPos.z};
            g_state.cachedHeadAnchorPos = outPos;
            g_state.hasCachedHeadAnchor = true;
            return true;
        }
    }
    return false;
}

void ApplyJointAndMeshHiding(API::ManagedObject* playerGo, API::VMContext* ctx) {
    const auto& api = API::get();
    auto& s = g_state.sdk;
    if (!api || !ctx || !playerGo || !s.mGoGetTransform) return;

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

    // 2. Hide child GameObject head/hair/cape meshes once per toggle
    if (g_state.hiddenMeshes.empty() && s.mTfGetChild && s.mTfGetNext && s.mTfGetGameObject &&
        s.mGoGetName && s.mGoGetComponent && s.meshRuntimeType) {
        API::ManagedObject* childTf = nullptr;
        SafeCallPtr(s.mTfGetChild, ctx, rootTf, nullptr, false, &childTf);

        int guard = 0;
        while (childTf && guard++ < 64) {
            API::ManagedObject* childGo = nullptr;
            if (SafeCallPtr(s.mTfGetGameObject, ctx, childTf, nullptr, false, &childGo) && childGo) {
                API::ManagedObject* nameStr = nullptr;
                SafeCallPtr(s.mGoGetName, ctx, childGo, nullptr, false, &nameStr);
                const std::string goName = ReadManagedStringUtf8(nameStr, ctx);
                if (ShouldHideAccessoryName(goName)) {
                    API::ManagedObject* meshComp = nullptr;
                    if (SafeCallPtr(s.mGoGetComponent, ctx, childGo, s.meshRuntimeType, true, &meshComp) && meshComp) {
                        bool origFlag = true;
                        bool usedDrawDefault = false;
                        if (s.mMeshGetDrawDefault && s.mMeshSetDrawDefault) {
                            usedDrawDefault = true;
                            SafeCallBool(s.mMeshGetDrawDefault, ctx, meshComp, &origFlag);
                            SafeCallSetBool(s.mMeshSetDrawDefault, ctx, meshComp, false);
                        } else if (s.mMeshGetEnabled && s.mMeshSetEnabled) {
                            SafeCallBool(s.mMeshGetEnabled, ctx, meshComp, &origFlag);
                            SafeCallSetBool(s.mMeshSetEnabled, ctx, meshComp, false);
                        }
                        SafeAddRef(meshComp);
                        g_state.hiddenMeshes.push_back({meshComp, usedDrawDefault, origFlag});
                        LogLine("Hid accessory child mesh '%s' (%s, orig=%d)",
                                goName.c_str(), usedDrawDefault ? "DrawDefault" : "Enabled", origFlag ? 1 : 0);
                    }
                }
            }
            API::ManagedObject* nextTf = nullptr;
            if (!SafeCallPtr(s.mTfGetNext, ctx, childTf, nullptr, false, &nextTf)) break;
            childTf = nextTf;
        }
    } else {
        for (const auto& hm : g_state.hiddenMeshes) {
            if (!hm.mesh) continue;
            API::Method* setter = hm.usedDrawDefault ? s.mMeshSetDrawDefault : s.mMeshSetEnabled;
            SafeCallSetBool(setter, ctx, hm.mesh, false);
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
    if (!api || !ctx || !s.mGetInGameCamOp || !s.mGetGameCamera || !s.mGetCurrentParam) {
        return nullptr;
    }

    API::ManagedObject* camMgr = api->get_managed_singleton("app.CameraManager");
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
    SafeCallPtr(s.mGetCurrentParam, ctx, gameCam, nullptr, false, &camParam);
    return camParam;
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

    bool hasVertEnable = false;
    bool vertEnable = true;
    EnsureViaCameraNearClip(ctx, 0.03f, &hasVertEnable, &vertEnable);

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
        vertEnable);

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
        LogLine("Applied true FPP camera (preset=%u, origEye=[%.2f,%.2f,%.2f], head=[%.2f,%.2f,%.2f], newEye=[%.2f,%.2f,%.2f], origFov=%.1f -> %.1f, vertEnable=%d)",
                requestedFpp,
                sp.origEye.x, sp.origEye.y, sp.origEye.z,
                headPos.x, headPos.y, headPos.z,
                newEye.x, newEye.y, newEye.z,
                sp.origFov, fpp.fovDeg, vertEnable ? 1 : 0);
    }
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
        auto* tdCollision = tdb->find_type("app.mcCam_CameraCollision");

        s.tdSceneManager = tdb->find_type("via.SceneManager");
        auto* tdSceneView = tdb->find_type("via.SceneView");
        auto* tdViaCam = tdb->find_type("via.Camera");

        s.tdPlayerManager = tdb->find_type("app.PlayerManager");
        auto* tdManageInfo = tdb->find_type("app.cPlayerManageInfo");
        auto* tdGo = tdb->find_type("via.GameObject");
        auto* tdTf = tdb->find_type("via.Transform");
        auto* tdJoint = tdb->find_type("via.Joint");
        s.tdViaRenderMesh = tdb->find_type("via.render.Mesh");
        auto* tdStr = tdb->find_type("System.String");
        auto* tdArr = tdb->find_type("System.Array");

        if (!s.tdCameraManager || !tdInGameCamOp || !tdGameCam || !tdCamParam || !tdCollision) {
            return;
        }

        s.mGetInGameCamOp = s.tdCameraManager->find_method("get__InGameCameraOperator");
        s.mGetGameCamera = tdInGameCamOp->find_method("get__GameCamera");
        s.mGetCurrentParam = tdGameCam->find_method("get_CurrentParam");
        s.mGetIsNormalMode = tdGameCam->find_method("get_IsNormalMode");
        s.mIsTalkingCamera = tdGameCam->find_method("isTalkingCamera");

        s.mParamGetEyePos = tdCamParam->find_method("get_EyePos");
        s.mParamSetEyePos = tdCamParam->find_method("set_EyePos");
        s.mParamGetLookAtPos = tdCamParam->find_method("get_LookAtPos");
        s.mParamSetLookAtPos = tdCamParam->find_method("set_LookAtPos");
        s.mParamGetFov = tdCamParam->find_method("get_FOV");
        s.mParamSetFov = tdCamParam->find_method("set_FOV");
        s.mParamGetRoll = tdCamParam->find_method("get_RollDegree");
        s.mParamSetRoll = tdCamParam->find_method("set_RollDegree");

        s.mMcCamCollisionUpdate = tdCollision->find_method("update");

        if (s.tdSceneManager && tdSceneView && tdViaCam) {
            s.mGetMainView = s.tdSceneManager->find_method("get_MainView");
            s.mGetPrimaryCamera = tdSceneView->find_method("get_PrimaryCamera");
            s.mViaCamGetNearClip = tdViaCam->find_method("get_NearClipPlane");
            s.mViaCamSetNearClip = tdViaCam->find_method("set_NearClipPlane");
            s.mViaCamGetVerticalEnable = tdViaCam->find_method("get_VerticalEnable");
        }

        if (s.tdPlayerManager && tdManageInfo) {
            s.mGetControllingPlayer = s.tdPlayerManager->find_method("getControllingPlayer");
            s.mGetManageObject = tdManageInfo->find_method("get_Object");
        }
        if (tdGo) {
            s.mGoGetTransform = tdGo->find_method("get_Transform");
            s.mGoGetName = tdGo->find_method("get_Name");
            s.mGoGetComponent = FindMethodWithParamCount(tdGo, "getComponent", 1u);
        }
        if (tdTf) {
            s.mTfGetPosition = tdTf->find_method("get_Position");
            s.mTfGetJointByName = tdTf->find_method("getJointByName");
            s.mTfGetJoints = tdTf->find_method("get_Joints");
            s.mTfGetChild = tdTf->find_method("get_Child");
            s.mTfGetNext = tdTf->find_method("get_Next");
            s.mTfGetGameObject = tdTf->find_method("get_GameObject");
        }
        if (tdJoint) {
            s.mJointGetName = tdJoint->find_method("get_Name");
            s.mJointGetPosition = tdJoint->find_method("get_Position");
            s.mJointGetLocalScale = tdJoint->find_method("get_LocalScale");
            s.mJointSetLocalScale = tdJoint->find_method("set_LocalScale");
        }
        if (s.tdViaRenderMesh) {
            s.meshRuntimeType = s.tdViaRenderMesh->get_runtime_type();
            s.mMeshGetDrawDefault = s.tdViaRenderMesh->find_method("get_DrawDefault");
            s.mMeshSetDrawDefault = s.tdViaRenderMesh->find_method("set_DrawDefault");
            s.mMeshGetEnabled = s.tdViaRenderMesh->find_method("get_Enabled");
            s.mMeshSetEnabled = s.tdViaRenderMesh->find_method("set_Enabled");
        }
        if (tdStr) {
            s.mStrGetLength = tdStr->find_method("get_Length");
            s.mStrGetChars = tdStr->find_method("get_Chars");
        }
        if (tdArr) {
            s.mArrGetLength = tdArr->find_method("get_Length");
            s.mArrGetValue = FindMethodWithParamCount(tdArr, "GetValue", 1u);
        }

        s.resolved =
            s.mGetInGameCamOp && s.mGetGameCamera && s.mGetCurrentParam &&
            s.mParamGetEyePos && s.mParamSetEyePos &&
            s.mParamGetLookAtPos && s.mParamSetLookAtPos &&
            s.mParamGetFov && s.mParamSetFov &&
            s.mMcCamCollisionUpdate;

        if (s.resolved) {
            LogLine("Resolved RE Engine camera/player TDB types cleanly (PlayerMgr=%d, MeshType=%p)",
                    s.mGetControllingPlayer ? 1 : 0, s.meshRuntimeType);
        }
    }

    if (s.resolved && !s.collisionHooked && s.mMcCamCollisionUpdate) {
        s.collisionHookId = s.mMcCamCollisionUpdate->add_hook(&PreCollisionUpdate, &PostCollisionUpdate, false);
        s.collisionHooked = (s.collisionHookId != 0u);
        LogLine("Hooked app.mcCam_CameraCollision::update (hookId=%u)", s.collisionHookId);
    }
}

void OnPreUpdateBehavior() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    if (!g_state.sdk.collisionHooked) return;
    if (const auto& api = API::get()) {
        if (auto* ctx = api->get_vm_context()) {
            RestoreSavedCameraParam(ctx);
        }
    }
}

void OnPostUpdateMotion() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    if (!g_state.sdk.collisionHooked) return;
    const auto& api = API::get();
    auto* ctx = api ? api->get_vm_context() : nullptr;
    if (!ctx) return;

    API::ManagedObject* playerGo = GetPlayerObject(ctx);
    if (!playerGo) return;

    // Capture fresh animated head position before re-applying scale hide
    Vec3 headPos{};
    ReadPlayerHeadPosition(playerGo, ctx, headPos);

    if (g_state.fppActiveThisFrame) {
        ApplyJointAndMeshHiding(playerGo, ctx);
    } else if (!g_state.hiddenJoints.empty() || !g_state.hiddenMeshes.empty()) {
        RestoreVisualHiding(ctx);
    }
}

void OnPreBeginRendering() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);
    if (!g_state.sdk.collisionHooked || !g_state.fppActiveThisFrame) return;
    if (const auto& api = API::get()) {
        if (auto* ctx = api->get_vm_context()) {
            EnsureViaCameraNearClip(ctx, 0.03f, nullptr, nullptr);
        }
    }
}

void OnPresent() {
    if (g_state.shuttingDown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_state.mutex);

    ++g_state.presentFrames;
    EnsureSharedBridge();

    if (!g_state.sdk.collisionHooked && (g_state.presentFrames - g_state.lastTdbAttemptFrame) >= 30u) {
        g_state.lastTdbAttemptFrame = g_state.presentFrames;
        TryResolveSdk();
    }

    if (g_state.shared && g_state.presentFrames > g_state.lastCollisionPresentFrame + 2u) {
        if (const auto& api = API::get()) {
            if (auto* ctx = api->get_vm_context()) {
                RestoreSavedCameraParam(ctx);
                RestoreVisualHiding(ctx);
            }
        }
        g_state.fppActiveThisFrame = false;
        g_state.hasNeutralHmdPos = false;
        g_state.shared->frameOutput.cameraWriteApplied = 0u;
        g_state.shared->frameOutput.activeCameraMode = STEREIX_CAMERA_MODE_3DOF_INPUT_ONLY;
        g_state.shared->frameOutput.sceneHint = STEREIX_SCENE_HINT_MAIN_MENU;
    }
}

void CleanupOnDetach() {
    g_state.shuttingDown.store(true, std::memory_order_release);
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
