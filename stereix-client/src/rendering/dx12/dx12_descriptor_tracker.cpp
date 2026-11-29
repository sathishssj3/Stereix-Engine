#include "rendering/dx12/dx12_descriptor_tracker.h"

namespace vrinject {

void Dx12DescriptorTracker::PopulateMetadata(ID3D12Resource* resource, DescriptorRecord& outRecord, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc) {
    if (!resource) return;
    
    D3D12_RESOURCE_DESC desc = {};
    __try {
        desc = resource->GetDesc();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outRecord.isShaderReadable = false;
        return;
    }

    outRecord.width = static_cast<uint32_t>(desc.Width);
    outRecord.height = static_cast<uint32_t>(desc.Height);
    outRecord.resFormat = static_cast<int64_t>(desc.Format);
    outRecord.resFlags = static_cast<uint32_t>(desc.Flags);
    
    // If a view desc is provided and isn't UNKNOWN, it overrides the resource format.
    if (pDesc && pDesc->Format != DXGI_FORMAT_UNKNOWN) {
        outRecord.format = pDesc->Format;
    } else {
        outRecord.format = desc.Format;
    }
    
    outRecord.sampleCount = desc.SampleDesc.Count;
    outRecord.mipLevels = desc.MipLevels;
    
    if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D) {
        outRecord.arraySize = desc.DepthOrArraySize;
    } else {
        outRecord.arraySize = 1;
    }

    // Direct3D 12 strict SRV compatibility check:
    // A resource CANNOT be bound as an SRV if it was created with D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE,
    // or if its backing allocation is non-typeless depth-stencil (which causes GPU hardware fault 0x887a002b).
    bool denyShader = (desc.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0;
    bool isTypelessOrFloat = (
        desc.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
        desc.Format == DXGI_FORMAT_R32_TYPELESS ||
        desc.Format == DXGI_FORMAT_R24G8_TYPELESS ||
        desc.Format == DXGI_FORMAT_R16_TYPELESS ||
        desc.Format == DXGI_FORMAT_R32_FLOAT ||
        desc.Format == DXGI_FORMAT_R16_UNORM
    );
    outRecord.isShaderReadable = (!denyShader && isTypelessOrFloat);
}

void Dx12DescriptorTracker::RegisterDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc) {
    RegisterDescriptor(nullptr, destHandle, resource, pDesc);
}

void Dx12DescriptorTracker::RegisterDescriptor(ID3D12Device* ownerDevice, D3D12_CPU_DESCRIPTOR_HANDLE destHandle, ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc) {
    if (!resource) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    if (ownerDevice != nullptr) {
        if (m_ownerDevice != nullptr && m_ownerDevice != ownerDevice) {
            m_descriptors.clear();
            m_resourceToDescriptors.clear();
        }
        m_ownerDevice = ownerDevice;
    }
    
    m_registerCalls.fetch_add(1, std::memory_order_relaxed);
    DescriptorRecord record{};
    record.generation = m_nextGeneration.fetch_add(1);
    record.handle = destHandle;
    record.resource = resource;
    record.resourceGeneration = 1; // Simplified for now, real epoch tracking can update this
    
    PopulateMetadata(resource, record, pDesc);
    
    m_descriptors[destHandle.ptr] = record;
    m_resourceToDescriptors[resource].push_back(destHandle.ptr);
}

void Dx12DescriptorTracker::CopyDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE destHandle, D3D12_CPU_DESCRIPTOR_HANDLE srcHandle) {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    auto it = m_descriptors.find(srcHandle.ptr);
    if (it != m_descriptors.end()) {
        DescriptorRecord newRecord = it->second;
        newRecord.generation = m_nextGeneration.fetch_add(1);
        newRecord.handle = destHandle;
        
        m_descriptors[destHandle.ptr] = newRecord;
        m_resourceToDescriptors[newRecord.resource].push_back(destHandle.ptr);
    } else {
        // If the source wasn't tracked (e.g. not a DSV), ensure we don't hold stale data at the destination.
        m_descriptors.erase(destHandle.ptr);
    }
}

static bool ValidateResourceAlive(ID3D12Resource* res, uint32_t expectedW, uint32_t expectedH) {
    if (!res) return false;
    __try {
        D3D12_RESOURCE_DESC d = res->GetDesc();
        if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE1D) {
            return false;
        }
        if (expectedW > 0 && expectedH > 0 && (d.Width != expectedW || d.Height != expectedH)) {
            return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Dx12DescriptorTracker::ResolveDescriptorRaw(
    D3D12_CPU_DESCRIPTOR_HANDLE handle,
    GraphicsResourceIdentity& outIdentity,
    bool& outIsShaderReadable,
    int64_t* outResFormat,
    uint32_t* outResFlags)
{
    outIsShaderReadable = false;
    std::lock_guard<std::mutex> lock(m_mutex);

    auto it = m_descriptors.find(handle.ptr);
    if (it == m_descriptors.end()) {
        m_resolveMisses.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    const DescriptorRecord rec = it->second;
    if (!ValidateResourceAlive(rec.resource, rec.width, rec.height)) {
        m_resolveStaleResourceDrops.fetch_add(1, std::memory_order_relaxed);
        m_descriptors.erase(it);
        return false;
    }

    outIsShaderReadable = rec.isShaderReadable;
    if (outResFormat) *outResFormat = rec.resFormat;
    if (outResFlags)  *outResFlags = rec.resFlags;

    outIdentity.backend = GraphicsBackend::DX12;
    outIdentity.nativeHandle = rec.resource;
    outIdentity.width = rec.width;
    outIdentity.height = rec.height;
    outIdentity.format = rec.format;
    outIdentity.sampleCount = rec.sampleCount;
    outIdentity.arraySize = rec.arraySize;
    outIdentity.mipLevels = rec.mipLevels;
    outIdentity.epoch.resourceGeneration = rec.generation;

    if (!rec.isShaderReadable) {
        m_resolveNotReadableDrops.fetch_add(1, std::memory_order_relaxed);
        // Track the largest dropped depth candidate so diagnostics highlight the main scene depth target
        if (static_cast<uint64_t>(rec.width) * rec.height >= static_cast<uint64_t>(m_lastDroppedWidth) * m_lastDroppedHeight) {
            m_lastDroppedWidth = rec.width;
            m_lastDroppedHeight = rec.height;
            m_lastDroppedDsvFormat = rec.format;
            m_lastDroppedResFormat = rec.resFormat;
            m_lastDroppedFlags = rec.resFlags;
        }
        return true;
    }

    m_resolveHits.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool Dx12DescriptorTracker::ResolveDescriptor(D3D12_CPU_DESCRIPTOR_HANDLE handle, GraphicsResourceIdentity& outIdentity) {
    bool isReadable = false;
    if (!ResolveDescriptorRaw(handle, outIdentity, isReadable)) {
        return false;
    }
    return isReadable;
}

void Dx12DescriptorTracker::OnResourceReleased(ID3D12Resource* resource) {
    if (!resource) return;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    
    auto it = m_resourceToDescriptors.find(resource);
    if (it != m_resourceToDescriptors.end()) {
        for (SIZE_T ptr : it->second) {
            // Only erase if the descriptor still points to THIS resource.
            // (ABA could mean a new resource was created and claimed the descriptor handle, 
            // though unlikely without freeing it first, we double check).
            auto descIt = m_descriptors.find(ptr);
            if (descIt != m_descriptors.end() && descIt->second.resource == resource) {
                m_descriptors.erase(descIt);
            }
        }
        m_resourceToDescriptors.erase(it);
    }
}

void Dx12DescriptorTracker::InvalidateRange(SIZE_T startPtr, SIZE_T endPtr) {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    for (auto it = m_descriptors.begin(); it != m_descriptors.end(); ) {
        if (it->first >= startPtr && it->first < endPtr) {
            it = m_descriptors.erase(it);
            // We aren't cleaning up m_resourceToDescriptors here, which means it might leak some SIZE_T entries over time
            // if heaps are constantly recreated. For production we might want a reverse lookup cleanup.
        } else {
            ++it;
        }
    }
}

bool Dx12DescriptorTracker::ClearIfDeviceChanged(ID3D12Device* currentDevice) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (currentDevice != nullptr && m_ownerDevice != nullptr && currentDevice != m_ownerDevice) {
        m_descriptors.clear();
        m_resourceToDescriptors.clear();
        m_ownerDevice = currentDevice;
        return true;
    }
    if (m_ownerDevice == nullptr && currentDevice != nullptr) {
        m_ownerDevice = currentDevice;
    }
    return false;
}

size_t Dx12DescriptorTracker::GetTrackedDescriptorCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_descriptors.size();
}

ID3D12Device* Dx12DescriptorTracker::GetOwnerDevice() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_ownerDevice;
}

Dx12DescriptorTrackerStats Dx12DescriptorTracker::GetStats() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    Dx12DescriptorTrackerStats s{};
    s.registerCalls = m_registerCalls.load(std::memory_order_relaxed);
    s.resolveHits = m_resolveHits.load(std::memory_order_relaxed);
    s.resolveMisses = m_resolveMisses.load(std::memory_order_relaxed);
    s.resolveNotReadableDrops = m_resolveNotReadableDrops.load(std::memory_order_relaxed);
    s.resolveStaleResourceDrops = m_resolveStaleResourceDrops.load(std::memory_order_relaxed);
    s.dsvCount = m_descriptors.size();
    s.lastDroppedWidth = m_lastDroppedWidth;
    s.lastDroppedHeight = m_lastDroppedHeight;
    s.lastDroppedDsvFormat = m_lastDroppedDsvFormat;
    s.lastDroppedResFormat = m_lastDroppedResFormat;
    s.lastDroppedFlags = m_lastDroppedFlags;
    return s;
}

void Dx12DescriptorTracker::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_descriptors.clear();
    m_resourceToDescriptors.clear();
    m_ownerDevice = nullptr;
    m_registerCalls.store(0, std::memory_order_relaxed);
    m_resolveHits.store(0, std::memory_order_relaxed);
    m_resolveMisses.store(0, std::memory_order_relaxed);
    m_resolveNotReadableDrops.store(0, std::memory_order_relaxed);
    m_resolveStaleResourceDrops.store(0, std::memory_order_relaxed);
    m_lastDroppedWidth = 0;
    m_lastDroppedHeight = 0;
    m_lastDroppedDsvFormat = 0;
    m_lastDroppedResFormat = 0;
    m_lastDroppedFlags = 0;
}

} // namespace vrinject
