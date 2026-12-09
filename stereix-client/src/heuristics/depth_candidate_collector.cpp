#include "heuristics/depth_candidate_collector.h"

namespace vrinject {

void DepthCandidateCollector::OnDepthSurfaceCreated(void* resourcePointer, uint32_t width, uint32_t height, uint32_t format, uint32_t sampleCount, uint32_t arraySize, uint32_t mipLevels, uint32_t generation) {
    if (!resourcePointer) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    
    if (m_livingResources.find(resourcePointer) != m_livingResources.end()) {
        return;
    }
    
    DepthResourceIdentity id;
    id.backend = GraphicsBackend::DX11; // Since we are currently relying on DX11 concepts here implicitly
    id.nativeHandle = resourcePointer;
    id.width = width;
    id.height = height;
    id.format = format;
    id.sampleCount = sampleCount;
    id.arraySize = arraySize;
    id.mipLevels = mipLevels;
    id.epoch.resourceGeneration = generation;
    
    m_livingResources[resourcePointer] = id;
    
    if (m_candidates.find(id) == m_candidates.end()) {
        DepthCandidate candidate;
        candidate.identity = id;
        m_candidates[id] = candidate;
    }
}

void DepthCandidateCollector::OnDepthSurfaceReleased(void* resourcePointer) {
    if (!resourcePointer) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_livingResources.find(resourcePointer);
    if (it != m_livingResources.end()) {
        m_candidates.erase(it->second);
        m_livingResources.erase(it);
    }
}

void DepthCandidateCollector::OnOMSetRenderTargets(void* depthResourcePointer) {
    if (!depthResourcePointer) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_livingResources.find(depthResourcePointer);
    if (it != m_livingResources.end()) {
        auto candIt = m_candidates.find(it->second);
        if (candIt != m_candidates.end()) {
            candIt->second.bindCount++;
            candIt->second.activeThisFrame = true;
        }
    }
}

void DepthCandidateCollector::OnClearDepthStencilView(void* depthResourcePointer, float depth) {
    if (!depthResourcePointer) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_livingResources.find(depthResourcePointer);
    if (it != m_livingResources.end()) {
        auto candIt = m_candidates.find(it->second);
        if (candIt != m_candidates.end()) {
            candIt->second.clearCount++;
            candIt->second.lastClearDepth = depth;
            candIt->second.activeThisFrame = true;
        }
    }
}

void DepthCandidateCollector::OnOMSetRenderTargets(const GraphicsResourceIdentity& identity) {
    if (!identity.IsValid()) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    
    m_livingResources[identity.nativeHandle] = identity;
    
    if (m_candidates.find(identity) == m_candidates.end()) {
        DepthCandidate candidate;
        candidate.identity = identity;
        m_candidates[identity] = candidate;
    }
    
    m_candidates[identity].bindCount++;
    m_candidates[identity].activeThisFrame = true;
}

void DepthCandidateCollector::OnClearDepthStencilView(const GraphicsResourceIdentity& identity, float depth) {
    if (!identity.IsValid()) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    
    m_livingResources[identity.nativeHandle] = identity;
    
    if (m_candidates.find(identity) == m_candidates.end()) {
        DepthCandidate candidate;
        candidate.identity = identity;
        m_candidates[identity] = candidate;
    }
    
    m_candidates[identity].clearCount++;
    m_candidates[identity].lastClearDepth = depth;
    m_candidates[identity].activeThisFrame = true;
}

void DepthCandidateCollector::OnFrameEnd(uint64_t frameNumber) {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    for (auto& pair : m_candidates) {
        if (pair.second.activeThisFrame) {
            pair.second.lastFrameSeen = pair.second.frameSeen;
            pair.second.frameSeen = frameNumber;
            pair.second.updateFrequency++;
            pair.second.activeThisFrame = false;
        }
    }

    // Prune stale candidates that have not been bound or cleared in > 30 frames
    for (auto it = m_candidates.begin(); it != m_candidates.end(); ) {
        if (it->second.frameSeen > 0 && frameNumber > it->second.frameSeen && (frameNumber - it->second.frameSeen > 30)) {
            auto liveIt = m_livingResources.find(it->first.nativeHandle);
            if (liveIt != m_livingResources.end() && liveIt->second == it->first) {
                m_livingResources.erase(liveIt);
            }
            it = m_candidates.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<DepthCandidate> DepthCandidateCollector::GetCandidatesSnapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<DepthCandidate> snapshot;
    snapshot.reserve(m_candidates.size());
    for (const auto& pair : m_candidates) {
        // If it's still alive (pointer didn't get reused)
        if (m_livingResources.find(pair.first.nativeHandle) != m_livingResources.end()) {
            if (m_livingResources.at(pair.first.nativeHandle) == pair.first) {
                snapshot.push_back(pair.second);
            }
        }
    }
    return snapshot;
}

void DepthCandidateCollector::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_candidates.clear();
    m_livingResources.clear();
}

bool DepthCandidateCollector::IsResourceRegistered(void* resourcePointer) const {
    if (!resourcePointer) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_livingResources.find(resourcePointer) != m_livingResources.end();
}

} // namespace vrinject
