#include "draw.h"
namespace zorn::desktop {
HRESULT createStream(Immediate &s, const D3DDDI_DEVICECALLBACKS &cb,
                     const DXGI_DDI_BASE_CALLBACKS &dx) {
    if (!s.runtime || s.context || s.commands.list.operations || FAILED(s.status) ||
        !cb.pfnCreateContextCb || !cb.pfnDestroyContextCb || !cb.pfnRenderCb || !cb.pfnAllocateCb ||
        !cb.pfnDeallocateCb || !dx.pfnPresentCb)
        return E_INVALIDARG;
    D3DDDICB_CREATECONTEXT context{};
    context.EngineAffinity = 1;
    HRESULT hr = cb.pfnCreateContextCb(s.runtime, &context);
    if (FAILED(hr))
        return hr;
    if (!context.hContext)
        return E_FAIL;
    s.context = context.hContext;
    s.destroy = cb.pfnDestroyContextCb;
    if (!context.pCommandBuffer || context.CommandBufferSize < sizeof(List) ||
        !context.pAllocationList || context.AllocationListSize < limit ||
        !context.pPatchLocationList || context.PatchLocationListSize < limit) {
        hr = destroyStream(s);
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    s.buffers = {context.pCommandBuffer,     context.CommandBufferSize,
                 context.pAllocationList,    context.AllocationListSize,
                 context.pPatchLocationList, context.PatchLocationListSize};
    if (s.pipeline)
        s.pipeline->paging = {cb.pfnCreatePagingQueueCb, cb.pfnDestroyPagingQueueCb,
                              cb.pfnMakeResidentCb, cb.pfnWaitForSynchronizationObjectFromGpuCb,
                              cb.pfnWaitForSynchronizationObjectFromCpuCb};
    s.render = cb.pfnRenderCb;
    s.allocate = cb.pfnAllocateCb;
    s.deallocate = cb.pfnDeallocateCb;
    s.lock = cb.pfnLockCb;
    s.unlock = cb.pfnUnlockCb;
    s.present = dx.pfnPresentCb;
    return S_OK;
}
// Reclaim can be the first paging operation on a device. Keep one queue
// and one monitored fence shared with MakeResident until destroyStream.
HRESULT ensurePaging(Immediate &s, bool cpu) {
    if (!s.pipeline)
        return E_INVALIDARG;
    auto &p = s.pipeline->paging;
    if (!p.create || !p.destroy || (!p.cpu && (cpu || !p.gpu)))
        return E_NOINTERFACE;
    if (!p.queue) {
        D3DDDICB_CREATEPAGINGQUEUE q{};
        q.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
        HRESULT hr = p.create(s.runtime, &q);
        if (FAILED(hr))
            return hr;
        p.queue = q.hPagingQueue;
        p.sync = q.hSyncObject;
    }
    if (!p.queue || !p.sync)
        return E_FAIL;
    return S_OK;
}
HRESULT waitPaging(Immediate &s, UINT64 fence, bool cpu) {
    auto &p = s.pipeline->paging;
    if (!fence)
        return E_FAIL;
    if (cpu || !p.gpu) {
        // Explicit initial upload needs the mapping before the DDI returns.
        D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU w{};
        w.ObjectCount = 1;
        w.ObjectHandleArray = &p.sync;
        w.FenceValueArray = &fence;
        return p.cpu(s.runtime, &w);
    }
    D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU w{};
    w.hContext = s.context;
    w.ObjectCount = 1;
    w.ObjectHandleArray = &p.sync;
    w.MonitoredFenceValueArray = &fence;
    return p.gpu(s.runtime, &w);
}
// VidMm checks the device's residency reference before referencing DMA.
// A physical address in DxgkDdiRender alone cannot establish this reference.
// Request once per new handle, including imports and renamed allocations.
// A normal Deallocate retires the device handle with its outstanding uses.
static HRESULT requestPages(Immediate &s, const U *allocations, U count, bool cpu) {
    if (!count || !s.pipeline || !s.pipeline->paging.request)
        return E_NOINTERFACE;
    HRESULT ready = ensurePaging(s, cpu);
    if (FAILED(ready))
        return ready;
    auto &p = s.pipeline->paging;
    D3DDDI_MAKERESIDENT r{};
    r.hPagingQueue = p.queue;
    r.NumAllocations = count;
    r.AllocationList = allocations;
    HRESULT hr = p.request(s.runtime, &r);
    if (hr != E_PENDING)
        return hr;
    return waitPaging(s, r.PagingFenceValue, cpu);
}
HRESULT makeResident(Immediate &s, U allocation, bool cpu) {
    return allocation ? requestPages(s, &allocation, 1, cpu) : E_INVALIDARG;
}
HRESULT prepareBatch(Immediate &s) {
    auto p = s.pipeline;
    const auto &b = s.commands;
    if (!p || !p->pendingCount || !b.list.operations)
        return S_OK;
    if (!b.list.resources || b.list.resources > limit)
        return E_INVALIDARG;
    U batch[64], count = 0;
    for (U i = 0; i < p->pendingCount; ++i)
        for (U j = 0; j < b.list.resources; ++j)
            if (p->pending[i] == b.handles[j]) {
                batch[count++] = p->pending[i];
                break;
            }
    if (!count)
        return S_OK;
    // On failure leave the list intact. drain latches the error and never
    // invokes RenderCb on a batch whose residency or fence wait failed.
    HRESULT hr = requestPages(s, batch, count, false);
    if (SUCCEEDED(hr)) {
        for (U i = 0; i < count; ++i)
            p->forgetPending(batch[i]);
        p->gpuRequests++;
        p->gpuObjects += count;
    }
    return hr;
}
HRESULT destroyStream(Immediate &s) {
    if (!s.context || !s.runtime || !s.destroy || s.writers || s.stagingMaps)
        return E_INVALIDARG;
    if (s.commands.list.operations && SUCCEEDED(s.status) && !drain(s))
        return s.status;
    if (s.pipeline && s.pipeline->paging.queue) {
        auto &p = s.pipeline->paging;
        D3DDDI_DESTROYPAGINGQUEUE close{p.queue};
        HRESULT hr = p.destroy(s.runtime, &close);
        if (FAILED(hr))
            return hr;
        p.queue = p.sync = 0;
    }
    D3DDDICB_DESTROYCONTEXT r{s.context};
    HRESULT hr = s.destroy(s.runtime, &r);
    if (SUCCEEDED(hr)) {
        s.context = nullptr;
        s.commands = {};
        s.buffers = {};
        s.render = nullptr;
        s.allocate = nullptr;
        s.deallocate = nullptr;
        s.lock = nullptr;
        s.unlock = nullptr;
        s.present = nullptr;
        s.destroy = nullptr;
    }
    return hr;
}
} // namespace zorn::desktop
