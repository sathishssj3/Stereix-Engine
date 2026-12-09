#pragma once

#include "openxr/openxr_types.h"
#include "openxr/openxr_health_monitor.h"
#include <string>
#include <vector>
#include "core/graphics_types.h" // For GraphicsBackend

namespace vrinject {
namespace openxr {

class OpenXRRuntimeManager {
public:
    OpenXRRuntimeManager(OpenXRHealthMonitor* healthMonitor);
    ~OpenXRRuntimeManager();

    bool Initialize(const std::string& applicationName, GraphicsBackend backendAPI);
    bool CreateSession(ID3D11Device* device);
    bool CreateSessionDX12(ID3D12Device* device, ID3D12CommandQueue* commandQueue);
    bool CreateSessionVulkan(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex);
    
    // Retrieves the required adapter LUID for DX12
    bool CheckDX12GraphicsRequirements(LUID* outAdapterLuid);

    // Retrieves the required physical device for Vulkan
    bool CheckVulkanGraphicsRequirements(VkInstance instance, VkPhysicalDevice* outPhysicalDevice);

    // Retrieves Vulkan extension requirements
    bool GetVulkanInstanceExtensions(std::string& outExtensions);
    bool GetVulkanDeviceExtensions(std::string& outExtensions);

    void Shutdown();
    void PollEvents();

    RuntimeState GetState() const { return state_; }
    XrInstance GetInstance() const { return instance_; }
    XrSession GetSession() const { return session_; }
    XrSystemId GetSystemId() const { return systemId_; }
    XrSpace GetReferenceSpace() const { return referenceSpace_; }
    XrSpace GetReferenceSpace(bool seatedMode) const;

    // Quest 3 / VDXR live telemetry & optional capability getters
    const std::string& GetRuntimeName() const { return runtimeName_; }
    const std::string& GetSystemName() const { return systemName_; }
    uint32_t GetRecommendedEyeWidth() const { return recommendedEyeWidth_; }
    uint32_t GetRecommendedEyeHeight() const { return recommendedEyeHeight_; }
    float GetActiveRefreshRateHz() const { return activeRefreshRateHz_; }
    bool IsDepthLayerSupported() const { return depthLayerSupported_; }
    bool IsSpaceWarpSupported() const { return spaceWarpExtSupported_; }
    bool IsCylinderLayerSupported() const { return cylinderLayerSupported_; }
    bool IsRefreshRateExtSupported() const { return displayRefreshRateSupported_; }
    bool IsHandTrackingExtSupported() const { return handTrackingExtSupported_; }
    bool IsHandTrackingSupported() const { return handTrackingExtSupported_ && handTrackingSystemSupported_; }
    bool IsExternalAswRuntimeActive() const;
    bool RequestDisplayRefreshRate(float targetHz);

private:
    bool CreateInstance(const std::string& appName, GraphicsBackend backendAPI);
    bool GetSystem();
    bool CreateReferenceSpace();
    void QuerySystemCapabilities();

    void HandleSessionStateChanged(const XrEventDataSessionStateChanged& stateChangedEvent);
    
    OpenXRHealthMonitor* healthMonitor_ = nullptr;
    
    RuntimeState state_ = RuntimeState::UNINITIALIZED;
    
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId systemId_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace referenceSpace_ = XR_NULL_HANDLE;
    XrSpace stageSpace_ = XR_NULL_HANDLE;
    XrSpace localSpace_ = XR_NULL_HANDLE;

    std::string runtimeName_ = "Unknown";
    std::string systemName_ = "Unknown";
    uint32_t recommendedEyeWidth_ = 0;
    uint32_t recommendedEyeHeight_ = 0;
    float activeRefreshRateHz_ = 0.0f;
    bool depthLayerSupported_ = false;
    bool spaceWarpExtSupported_ = false;
    bool cylinderLayerSupported_ = false;
    bool displayRefreshRateSupported_ = false;
    bool handTrackingExtSupported_ = false;
    bool handTrackingSystemSupported_ = false;
};

} // namespace openxr
} // namespace vrinject
