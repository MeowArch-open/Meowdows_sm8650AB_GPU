// Synthetic Windows DDI. Scenario 0 exercises G227. All other scenarios
// require a real paging queue, the matching sync object and ordered results.
#define SLOT(x) (__builtin_offsetof(D3DDDI_DEVICECALLBACKS, x) - \
                 __builtin_offsetof(D3DDDI_DEVICECALLBACKS, pfnRenderCb))
static_assert(SLOT(pfnReclaimAllocationsCb) == 0x88 &&
              SLOT(pfnReclaimAllocations2Cb) == 0x150);
#undef SLOT
static U offered, recovered, made, dropped, waits, calls2, oldCalls;
static constexpr UINT64 stamp = 0x300000017ULL;
if (fixture[0] == 13) {
    cb.pfnCreatePagingQueueCb = [](HANDLE handle, D3DDDICB_CREATEPAGINGQUEUE *q) -> HRESULT {
        if (handle != HANDLE(2) || made++ || q->Priority || q->PhysicalAdapterIndex)
            return E_INVALIDARG;
        if (fixture[1] == 8)
            return E_OUTOFMEMORY;
        q->hPagingQueue = 0x41;
        q->hSyncObject = 0x42;
        return S_OK;
    };
    cb.pfnDestroyPagingQueueCb = [](HANDLE h, const D3DDDI_DESTROYPAGINGQUEUE *q) -> HRESULT {
        return h == HANDLE(2) && !dropped++ && q->hPagingQueue == 0x41 ? S_OK : E_FAIL;
    };
    cb.pfnOfferAllocationsCb = [](HANDLE h, const D3DDDICB_OFFERALLOCATIONS *p) -> HRESULT {
        if (h != HANDLE(2) || p->pResources || !p->HandleList || !p->NumAllocations ||
            p->Priority != D3DDDI_OFFER_PRIORITY_NORMAL)
            return E_INVALIDARG;
        for (U j = 0; j < p->NumAllocations; ++j)
            if (p->HandleList[j] != 101 + offered++)
                return E_INVALIDARG;
        return S_OK;
    };
    cb.pfnReclaimAllocationsCb = [](HANDLE h, const D3DDDICB_RECLAIMALLOCATIONS *p) -> HRESULT {
        ++oldCalls;
        if (h != HANDLE(2) || p->pResources || !p->HandleList || *p->HandleList != 101 ||
            p->NumAllocations != 1)
            return E_INVALIDARG;
        // Status derived separately from the local DXGDEVICE / VidMm replay.
        HRESULT result;
        memcpy(&result, fixture + 4, 4);
        return result;
    };
    if (fixture[1] != 9)
        cb.pfnReclaimAllocations2Cb = [](HANDLE h, D3DDDICB_RECLAIMALLOCATIONS2 *p) -> HRESULT {
            if (h != HANDLE(2) || p->PagingQueue != 0x41 || p->pResources ||
                !p->NumAllocations || !p->HandleList || p->PagingFenceValue ||
                !!p->pDiscarded != (fixture[1] != 3))
                return E_INVALIDARG;
            ++calls2;
            for (U j = 0; j < p->NumAllocations; ++j) {
                if (p->HandleList[j] != 101 + recovered || recovered >= offered)
                    return E_INVALIDARG;
                if (p->pDiscarded)
                    p->pDiscarded[j] = recovered & 1;
                ++recovered;
            }
            if (fixture[1] == 4) return D3DDDIERR_DEVICEREMOVED;
            if (fixture[1] == 5) return E_PENDING;
            if (fixture[1] == 1) return S_OK;
            p->PagingFenceValue = stamp + calls2;
            return fixture[1] == 3 ? S_OK : E_PENDING;
        };
    cb.pfnWaitForSynchronizationObjectFromGpuCb =
        [](HANDLE h, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *p) -> HRESULT {
            if (h != HANDLE(2) || p->hContext != HANDLE(3) || p->ObjectCount != 1 ||
                *p->ObjectHandleArray != 0x42 || *p->MonitoredFenceValueArray != stamp + ++waits)
                return E_INVALIDARG;
            return fixture[1] == 6 ? E_ABORT : S_OK;
        };
}
