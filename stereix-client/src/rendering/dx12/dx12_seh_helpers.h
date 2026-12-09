#pragma once

#include <d3d12.h>
#include <Windows.h>
#include <cstdint>

namespace vrinject {
namespace dx12_seh {

inline bool IsPlausibleComObjectPtr(const void* ptr) {
    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    if (addr < 0x10000ULL || (addr & 0x7ULL) != 0ULL) {
        return false;
    }
    if (addr == 0xDDDDDDDDDDDDDDDDULL || addr == 0xFEEEFEEEFEEEFEEEULL ||
        addr == 0xCDCDCDCDCDCDCDCDULL || addr == 0xABABABABABABABABULL) {
        return false;
    }
    return true;
}

inline bool HasPlausibleVtableSlot(const void* obj, size_t slotIndex) {
    if (!IsPlausibleComObjectPtr(obj)) {
        return false;
    }
    __try {
        const auto* vtable = *reinterpret_cast<const uintptr_t* const*>(obj);
        if (!IsPlausibleComObjectPtr(vtable)) {
            return false;
        }
        const uintptr_t fnAddr = vtable[slotIndex];
        return fnAddr >= 0x10000ULL &&
               fnAddr != 0xDDDDDDDDDDDDDDDDULL &&
               fnAddr != 0xFEEEFEEEFEEEFEEEULL &&
               fnAddr != 0xCDCDCDCDCDCDCDCDULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

/// Safely query ID3D12Resource::GetDesc inside SEH to survive transiently freed game pointers.
inline bool SafeGetResourceDesc(ID3D12Resource* res, D3D12_RESOURCE_DESC& outDesc) {
    outDesc = {};
    if (!HasPlausibleVtableSlot(res, 10u)) return false;
    __try {
        outDesc = res->GetDesc();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outDesc = {};
        return false;
    }
}

/// Safely record a single D3D12 resource barrier under SEH.
inline bool SafeRecordSingleBarrier(ID3D12GraphicsCommandList* cmdList, const D3D12_RESOURCE_BARRIER* barrier) {
    if (!cmdList || !barrier) return false;
    __try {
        cmdList->ResourceBarrier(1u, barrier);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

/// Extract the primary ID3D12Resource* referenced by a barrier entry (for fault isolation).
inline ID3D12Resource* GetBarrierResource(const D3D12_RESOURCE_BARRIER& b) {
    switch (b.Type) {
        case D3D12_RESOURCE_BARRIER_TYPE_TRANSITION:
            return b.Transition.pResource;
        case D3D12_RESOURCE_BARRIER_TYPE_UAV:
            return b.UAV.pResource;
        case D3D12_RESOURCE_BARRIER_TYPE_ALIASING:
            return b.Aliasing.pResourceAfter ? b.Aliasing.pResourceAfter : b.Aliasing.pResourceBefore;
        default:
            return nullptr;
    }
}

/// Safely submit a batch of resource barriers. If any entry faults inside D3D12 runtime due to a
/// concurrently released game resource, isolates and skips only faulted barriers.
inline bool SafeRecordResourceBarriers(
    ID3D12GraphicsCommandList* cmdList,
    UINT numBarriers,
    const D3D12_RESOURCE_BARRIER* barriers,
    ID3D12Resource** outFirstFaultResource = nullptr)
{
    if (outFirstFaultResource) *outFirstFaultResource = nullptr;
    if (numBarriers == 0u) return true;
    if (!cmdList || !barriers) return false;

    __try {
        cmdList->ResourceBarrier(numBarriers, barriers);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    if (numBarriers == 1u) {
        if (outFirstFaultResource) {
            *outFirstFaultResource = GetBarrierResource(barriers[0]);
        }
        return false;
    }

    bool allSucceeded = true;
    for (UINT i = 0u; i < numBarriers; ++i) {
        if (!SafeRecordSingleBarrier(cmdList, &barriers[i])) {
            allSucceeded = false;
            if (outFirstFaultResource && *outFirstFaultResource == nullptr) {
                *outFirstFaultResource = GetBarrierResource(barriers[i]);
            }
        }
    }
    return allSucceeded;
}

inline bool SafeCommandAllocatorReset(ID3D12CommandAllocator* alloc, HRESULT* outHr = nullptr) {
    if (outHr) *outHr = E_POINTER;
    if (!alloc) return false;
    __try {
        HRESULT hr = alloc->Reset();
        if (outHr) *outHr = hr;
        return SUCCEEDED(hr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outHr) *outHr = E_FAIL;
        return false;
    }
}

inline bool SafeCommandListReset(
    ID3D12GraphicsCommandList* cmdList,
    ID3D12CommandAllocator* alloc,
    ID3D12PipelineState* pso = nullptr,
    HRESULT* outHr = nullptr)
{
    if (outHr) *outHr = E_POINTER;
    if (!cmdList || !alloc) return false;
    __try {
        HRESULT hr = cmdList->Reset(alloc, pso);
        if (outHr) *outHr = hr;
        return SUCCEEDED(hr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outHr) *outHr = E_FAIL;
        return false;
    }
}

inline bool SafeCommandListClose(ID3D12GraphicsCommandList* cmdList, HRESULT* outHr = nullptr) {
    if (outHr) *outHr = E_POINTER;
    if (!cmdList) return false;
    __try {
        HRESULT hr = cmdList->Close();
        if (outHr) *outHr = hr;
        return SUCCEEDED(hr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outHr) *outHr = E_FAIL;
        return false;
    }
}

inline bool SafeExecuteCommandLists(
    ID3D12CommandQueue* queue,
    UINT count,
    ID3D12CommandList* const* lists)
{
    if (!queue || count == 0u || !lists) return false;
    __try {
        queue->ExecuteCommandLists(count, lists);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool SafeCopyResource(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* dst, ID3D12Resource* src) {
    if (!cmdList || !dst || !src) return false;
    __try {
        cmdList->CopyResource(dst, src);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool SafeCopyTextureRegion(
    ID3D12GraphicsCommandList* cmdList,
    const D3D12_TEXTURE_COPY_LOCATION* dstLoc,
    UINT dstX,
    UINT dstY,
    UINT dstZ,
    const D3D12_TEXTURE_COPY_LOCATION* srcLoc,
    const D3D12_BOX* srcBox)
{
    if (!cmdList || !dstLoc || !srcLoc) return false;
    __try {
        cmdList->CopyTextureRegion(dstLoc, dstX, dstY, dstZ, srcLoc, srcBox);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool SafeCreateShaderResourceView(
    ID3D12Device* device,
    ID3D12Resource* resource,
    const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle)
{
    if (!device || !resource) return false;
    __try {
        device->CreateShaderResourceView(resource, desc, handle);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool SafeCreateUnorderedAccessView(
    ID3D12Device* device,
    ID3D12Resource* resource,
    ID3D12Resource* counterResource,
    const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE handle)
{
    if (!device || !resource) return false;
    __try {
        device->CreateUnorderedAccessView(resource, counterResource, desc, handle);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool SafeDispatchCompute(
    ID3D12GraphicsCommandList* cmdList,
    UINT threadGroupCountX,
    UINT threadGroupCountY,
    UINT threadGroupCountZ)
{
    if (!cmdList || threadGroupCountX == 0u || threadGroupCountY == 0u || threadGroupCountZ == 0u) {
        return false;
    }
    __try {
        cmdList->Dispatch(threadGroupCountX, threadGroupCountY, threadGroupCountZ);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

/// Safely increment COM reference count inside SEH only for resources verified live.
inline bool SafeAddRefResource(ID3D12Resource* res) {
    if (!HasPlausibleVtableSlot(res, 1u)) return false;
    ULONG newRef = 0u;
    __try {
        newRef = res->AddRef();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    // Any live D3D12 resource already held by a caller/swapchain starts with refcount >= 1
    // before AddRef(), yielding newRef >= 2. A result of 1 means pre-refcount was 0 (dead
    // COM zombie); never Release() it here or double-destruction hits heap __fastfail 0xC0000409.
    if (newRef < 2u || newRef > 0x00100000u) {
        return false;
    }
    return true;
}

/// Safely query command list type under SEH.
inline bool SafeCommandListGetType(ID3D12GraphicsCommandList* cmdList, D3D12_COMMAND_LIST_TYPE& outType) {
    outType = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (!cmdList) return false;
    __try {
        outType = cmdList->GetType();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace dx12_seh
} // namespace vrinject
