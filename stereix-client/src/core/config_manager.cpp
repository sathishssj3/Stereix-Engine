#include "core/config_manager.h"
#include "core/logger.h"
#include <fstream>
#include <vector>
#include <shlobj.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>

using json = nlohmann::json;

namespace vrinject {

bool ConfigManager::Load(const std::string& moduleDir, const std::string& explicitHostExeDir) {
    std::vector<std::string> candidatePaths;

    auto addHierarchicalCandidates = [&candidatePaths](std::string dir) {
        if (dir.empty()) return;
        if (dir.back() == '\\' || dir.back() == '/') dir.pop_back();
        candidatePaths.push_back(dir + "\\vrinject.json");
        std::string cur = dir;
        for (int i = 0; i < 3; ++i) {
            size_t slash = cur.find_last_of("\\/");
            if (slash == std::string::npos || slash == 0) break;
            cur = cur.substr(0, slash);
            candidatePaths.push_back(cur + "\\vrinject.json");
        }
    };
    
    addHierarchicalCandidates(moduleDir);

    std::string hostExeDir = explicitHostExeDir;
    std::string hostExeLower = "";
    if (hostExeDir.empty()) {
        char hostExeBuf[MAX_PATH] = {0};
        if (::GetModuleFileNameA(NULL, hostExeBuf, MAX_PATH) > 0) {
            std::string hostExeStr = hostExeBuf;
            hostExeLower = hostExeStr;
            std::transform(hostExeLower.begin(), hostExeLower.end(), hostExeLower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            // Skip automated discovery from test runner binary directory in unit tests
            if (hostExeLower.find("test_") == std::string::npos) {
                size_t lastSlash = hostExeStr.find_last_of("\\/");
                if (lastSlash != std::string::npos) {
                    hostExeDir = hostExeStr.substr(0, lastSlash);
                }
            }
        }
    }

    addHierarchicalCandidates(hostExeDir);
    
    char appData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appData))) {
        candidatePaths.push_back(std::string(appData) + "\\VRInject\\vrinject.json");
    }

    std::string foundPath = "";
    for (const auto& path : candidatePaths) {
        int wLen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
        std::wstring wPath(wLen > 0 ? wLen : 1, L'\0');
        if (wLen > 0) MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wPath[0], wLen);

        std::ifstream testFile(wPath);
        if (testFile.is_open()) {
            foundPath = path;
            break;
        }
    }

    if (foundPath.empty()) {
        m_configPath = moduleDir + "\\vrinject.json";
        LOG_INFO("Config file not found in module directory or parent trees. Creating default at %s.", m_configPath.c_str());
        return Save();
    }

    m_configPath = foundPath;
    int wLen = MultiByteToWideChar(CP_UTF8, 0, m_configPath.c_str(), -1, nullptr, 0);
    std::wstring wConfigPath(wLen > 0 ? wLen : 1, L'\0');
    if (wLen > 0) MultiByteToWideChar(CP_UTF8, 0, m_configPath.c_str(), -1, &wConfigPath[0], wLen);

    std::ifstream file(wConfigPath);
    if (!file.is_open()) {
        LOG_INFO("Config file not found at %s. Creating default config.", m_configPath.c_str());
        return Save();
    }

    try {
        json j;
        file >> j;
        
        auto clampFinite = [](float val, float defVal, float lo, float hi) -> float {
            return std::isfinite(val) ? std::clamp(val, lo, hi) : defVal;
        };

        m_config.ipd = clampFinite(j.value("ipd", 0.064f), 0.064f, 0.045f, 0.085f);
        m_config.convergence = clampFinite(j.value("convergence", 10.0f), 10.0f, 0.2f, 50.0f);
        m_config.resolutionScale = clampFinite(j.value("resolutionScale", 1.0f), 1.0f, 0.25f, 3.0f);
        if (j.contains("enableNeuralInpainter")) {
            m_config.enableNeuralInpainter = j.value("enableNeuralInpainter", true);
        } else if (j.contains("aiInpainting")) {
            m_config.enableNeuralInpainter = j.value("aiInpainting", true);
        } else {
            m_config.enableNeuralInpainter = true;
        }
        m_config.enableImGuiOverlay = j.value("enableImGuiOverlay", true);
        
        m_config.motionAimSensitivity = clampFinite(
            j.value("motionAimSensitivity", 1.0f), 1.0f, 0.1f, 10.0f);
            
        m_config.useRecommendedResolution = j.value("useRecommendedResolution", true);
        m_config.srgbCorrection = j.value("srgbCorrection", true);

        m_config.contrast = clampFinite(j.value("contrast", 1.0f), 1.0f, 0.5f, 2.0f);
        m_config.saturation = clampFinite(j.value("saturation", 1.0f), 1.0f, 0.5f, 2.0f);
        m_config.brightness = clampFinite(j.value("brightness", 1.0f), 1.0f, 0.5f, 2.0f);
        m_config.depthSubmission = j.value("depthSubmission", false);
        m_config.rawInputMode = j.value("rawInputMode", true);
        m_config.autoInjectOnLaunch = j.value("autoInjectOnLaunch", false);
        m_config.vrScaleFactor = clampFinite(j.value("vrScaleFactor", 100.0f), 100.0f, 0.01f, 10000.0f);
        m_config.vrThreadPriority = std::clamp(j.value("vrThreadPriority", THREAD_PRIORITY_HIGHEST), -2, 15);
        m_config.shaderDir = j.value("shaderDir", "");
        // M-4: Reject path traversal in user-configurable directory paths
        if (m_config.shaderDir.find("..") != std::string::npos) {
            LOG_WARN("ConfigManager: shaderDir contains path traversal ('..'), ignoring.");
            m_config.shaderDir = "";
        }
        m_config.modelDir = j.value("modelDir", "");
        if (m_config.modelDir.find("..") != std::string::npos) {
            LOG_WARN("ConfigManager: modelDir contains path traversal ('..'), ignoring.");
            m_config.modelDir = "";
        }
        m_config.depthBufferMaxSizeMultiplier = clampFinite(j.value("depthBufferMaxSizeMultiplier", 16.0f), 16.0f, 1.0f, 64.0f);

        // Per-game engine profile overrides
        m_config.engineType = j.value("engine", "");
        m_config.api = j.value("api", "");
        m_config.apiType = m_config.api;
        m_config.matrixPrecision = j.value("matrixPrecision", "Float32");
        if (j.contains("reverseZ")) {
            m_config.hasReverseZOverride = true;
            m_config.reverseZ = j.value("reverseZ", true);
        }
        if (j.contains("rowMajorMatrices")) {
            m_config.hasRowMajorOverride = true;
            m_config.rowMajorMatrices = j.value("rowMajorMatrices", true);
        }

        // P0.2: Curved HUD
        m_config.curvedHud = j.value("curvedHud", true);
        m_config.hudDistance = clampFinite(j.value("hudDistance", 1.8f), 1.8f, 0.5f, 10.0f);
        m_config.hudCurvature = clampFinite(j.value("hudCurvature", 0.35f), 0.35f, 0.0f, 1.0f);

        // P1.1: Cutscene Auto-Theater & Virtual Cinema
        m_config.cutsceneTheater = j.value("cutsceneTheater", false);
        m_config.forceCinemaMode = j.value("forceCinemaMode", false);
        m_config.theaterDistance = clampFinite(j.value("theaterDistance", 2.5f), 2.5f, 1.0f, 20.0f);
        m_config.theaterCutThreshold = clampFinite(j.value("theaterCutThreshold", 120.0f), 120.0f, 30.0f, 360.0f);

        // P1.2: Comfort Vignette
        m_config.comfortVignette = j.value("comfortVignette", true);
        m_config.vignetteStrength = clampFinite(j.value("vignetteStrength", 0.6f), 0.6f, 0.0f, 1.0f);
        m_config.vignetteOnset = clampFinite(j.value("vignetteOnset", 45.0f), 45.0f, 10.0f, 180.0f);

        // P2: Horizon Lock
        m_config.horizonLock = j.value("horizonLock", false);
        m_config.horizonLockStrength = clampFinite(j.value("horizonLockStrength", 0.85f), 0.85f, 0.0f, 1.0f);

        // Milestone 1: Universal VR Foundation controls
        m_config.stereoModePreference = j.value("stereoModePreference", "Auto");
        m_config.targetRefreshHz = std::clamp(j.value("targetRefreshHz", 72), 60, 144);
        m_config.showVrHud = j.value("showVrHud", true);
        m_config.hideOriginalHud = j.value("hideOriginalHud", true);
        m_config.hudScale = clampFinite(j.value("hudScale", 1.0f), 1.0f, 0.5f, 2.0f);
        m_config.hudOpacity = clampFinite(j.value("hudOpacity", 0.92f), 0.92f, 0.1f, 1.0f);
        m_config.hudYawDeadzoneDeg = clampFinite(j.value("hudYawDeadzoneDeg", 60.0f), 60.0f, 15.0f, 90.0f);
        m_config.autoTheaterMode = j.value("autoTheaterMode", true);
        m_config.horizontalPanBias = clampFinite(j.value("horizontalPanBias", 0.0f), 0.0f, -0.18f, 0.18f);
        m_config.seatedMode = j.value("seatedMode", true);
        m_config.enableDredDiagnostics = j.value("enableDredDiagnostics", false);
        m_config.enableLayer2Adapter = j.value("enableLayer2Adapter", false);
        m_config.allowSyntheticFppViewmodel = j.value("allowSyntheticFppViewmodel", false);
        m_config.thirdPersonObstructionCleared = j.value("thirdPersonObstructionCleared", false);
        m_config.readOnlyCameraDiscovery = j.value("readOnlyCameraDiscovery", false);
        
        LOG_INFO("Configuration loaded successfully from %s", m_configPath.c_str());
        return true;
    } catch (const nlohmann::json::exception& e) {
        LOG_WARN("Config parse error — using defaults: %s", e.what());
        m_config = VRConfig{}; // reset to safe defaults
        return false;
    } catch (const std::exception& e) {
        // Catch std::out_of_range, std::invalid_argument, etc. from json parsing
        LOG_WARN("Config parse error (std::exception) — using defaults: %s", e.what());
        m_config = VRConfig{};
        return false;
    }
}

bool ConfigManager::Save() {
    if (m_configPath.empty()) return false;
    
    try {
        json j;
        j["ipd"] = m_config.ipd;
        j["convergence"] = m_config.convergence;
        j["resolutionScale"] = m_config.resolutionScale;
        j["enableNeuralInpainter"] = m_config.enableNeuralInpainter;
        j["enableImGuiOverlay"] = m_config.enableImGuiOverlay;
        j["motionAimSensitivity"] = m_config.motionAimSensitivity;
        
        j["useRecommendedResolution"] = m_config.useRecommendedResolution;
        j["srgbCorrection"] = m_config.srgbCorrection;
        j["contrast"] = m_config.contrast;
        j["saturation"] = m_config.saturation;
        j["brightness"] = m_config.brightness;
        j["depthSubmission"] = m_config.depthSubmission;
        j["rawInputMode"] = m_config.rawInputMode;
        j["autoInjectOnLaunch"] = m_config.autoInjectOnLaunch;
        j["vrScaleFactor"] = m_config.vrScaleFactor;
        j["vrThreadPriority"] = m_config.vrThreadPriority;
        j["shaderDir"] = m_config.shaderDir;
        j["modelDir"] = m_config.modelDir;
        j["depthBufferMaxSizeMultiplier"] = m_config.depthBufferMaxSizeMultiplier;

        if (!m_config.engineType.empty()) j["engine"] = m_config.engineType;
        if (!m_config.api.empty()) j["api"] = m_config.api;
        if (!m_config.matrixPrecision.empty()) j["matrixPrecision"] = m_config.matrixPrecision;
        if (m_config.hasReverseZOverride) j["reverseZ"] = m_config.reverseZ;
        if (m_config.hasRowMajorOverride) j["rowMajorMatrices"] = m_config.rowMajorMatrices;

        // P0.2: Curved HUD
        j["curvedHud"] = m_config.curvedHud;
        j["hudDistance"] = m_config.hudDistance;
        j["hudCurvature"] = m_config.hudCurvature;

        // P1.1: Cutscene Auto-Theater & Virtual Cinema
        j["cutsceneTheater"] = m_config.cutsceneTheater;
        j["forceCinemaMode"] = m_config.forceCinemaMode;
        j["theaterDistance"] = m_config.theaterDistance;
        j["theaterCutThreshold"] = m_config.theaterCutThreshold;

        // P1.2: Comfort Vignette
        j["comfortVignette"] = m_config.comfortVignette;
        j["vignetteStrength"] = m_config.vignetteStrength;
        j["vignetteOnset"] = m_config.vignetteOnset;

        // P2: Horizon Lock
        j["horizonLock"] = m_config.horizonLock;
        j["horizonLockStrength"] = m_config.horizonLockStrength;

        // Milestone 1: Universal VR Foundation controls
        j["stereoModePreference"] = m_config.stereoModePreference;
        j["targetRefreshHz"] = m_config.targetRefreshHz;
        j["showVrHud"] = m_config.showVrHud;
        j["hideOriginalHud"] = m_config.hideOriginalHud;
        j["hudScale"] = m_config.hudScale;
        j["hudOpacity"] = m_config.hudOpacity;
        j["hudYawDeadzoneDeg"] = m_config.hudYawDeadzoneDeg;
        j["autoTheaterMode"] = m_config.autoTheaterMode;
        j["horizontalPanBias"] = m_config.horizontalPanBias;
        j["seatedMode"] = m_config.seatedMode;
        j["enableDredDiagnostics"] = m_config.enableDredDiagnostics;
        j["enableLayer2Adapter"] = m_config.enableLayer2Adapter;
        j["allowSyntheticFppViewmodel"] = m_config.allowSyntheticFppViewmodel;
        j["thirdPersonObstructionCleared"] = m_config.thirdPersonObstructionCleared;
        j["readOnlyCameraDiscovery"] = m_config.readOnlyCameraDiscovery;
        
        // FIX (portable): Use wide path for saving as well.
        int wLen = MultiByteToWideChar(CP_UTF8, 0, m_configPath.c_str(), -1, nullptr, 0);
        std::wstring wConfigPath(wLen > 0 ? wLen : 1, L'\0');
        if (wLen > 0) MultiByteToWideChar(CP_UTF8, 0, m_configPath.c_str(), -1, &wConfigPath[0], wLen);

        std::ofstream file(wConfigPath);
        if (file.is_open()) {
            file << j.dump(4);
            return true;
        }
    } catch (const std::exception& e) {
        LOG_ERROR("Failed to save config file: %s", e.what());
    }
    return false;
}

} // namespace vrinject
