// Validate both RenderCb lists and the lifetime of a device-private allocation.
if (fixture[0] == 11) {
    const U mode = fixture[2];
    t.presentable = fixture[4] != 0;
    t.allocation = 7;
    t.width = 512;
    t.height = 128;
    t.format = static_cast<DXGI_FORMAT>(fixture[1]);
    t.pitch = wd::linearPitch(t.width, t.format);
    static U allocs, made, submitted, released, waited;
    auto &s = device.s;
    s.allocate = [](HANDLE, D3DDDICB_ALLOCATE *r) -> HRESULT {
        if (allocs++ || r->hResource || r->NumAllocations != 1 ||
            r->PrivateDriverDataSize != sizeof(wd::Header))
            return E_INVALIDARG;
        if (fixture[2] == 1)
            return E_OUTOFMEMORY;
        auto v = static_cast<const wd::Header *>(r->pPrivateDriverData);
        auto &entry = *r->pAllocationInfo2;
        if (!wd::validHeader(*v) || entry.Flags.Primary ||
            !wd::sameHeader(*v, *static_cast<wd::Header *>(entry.pPrivateDriverData)) ||
            v->w != (fixture[4] == 2 ? 285u : 165u) || v->h != 34 || v->format != fixture[1])
            return E_INVALIDARG;
        entry.hAllocation = 8;
        return S_OK;
    };
    s.deallocate = [](HANDLE, const D3DDDICB_DEALLOCATE *r) -> HRESULT {
        if (r->hResource || r->NumAllocations != 1 || *r->HandleList != 8 || released++)
            return E_INVALIDARG;
        return fixture[2] == 5 ? E_FAIL : S_OK;
    };
    auto &paging = device.p.paging;
    paging.create = [](HANDLE, D3DDDICB_CREATEPAGINGQUEUE *q) -> HRESULT {
        q->hPagingQueue = 9;
        q->hSyncObject = 10;
        return S_OK;
    };
    paging.destroy = [](HANDLE, const D3DDDI_DESTROYPAGINGQUEUE *) -> HRESULT {return S_OK;};
    paging.request = [](HANDLE, D3DDDI_MAKERESIDENT *r) -> HRESULT {
        if (r->NumAllocations != 1 || *r->AllocationList != 8 || r->hPagingQueue != 9 || made++)
            return E_INVALIDARG;
        if (fixture[2] == 2)
            return E_OUTOFMEMORY;
        r->PagingFenceValue = 0x100000001ull;
        return E_PENDING;
    };
    paging.gpu = [](HANDLE, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *r) -> HRESULT {
        if (r->ObjectCount != 1 || *r->ObjectHandleArray != 10 ||
            *r->MonitoredFenceValueArray != 0x100000001ull || waited++)
            return E_INVALIDARG;
        return fixture[2] == 6 ? E_FAIL : S_OK;
    };
    s.render = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
        if (waited != 1 || released || submitted > 1 || r->CommandLength != sizeof(command) ||
            r->NumAllocations != 2 || r->NumPatchLocations != 2 || command.operations != 1 ||
            allocations[0].hAllocation != 8-submitted || allocations[1].hAllocation != 7+submitted ||
            !allocations[0].WriteOperation || allocations[1].WriteOperation)
            return E_INVALIDARG;
        auto dst = fixture + 4096 + submitted * 2048;
        __builtin_memcpy(dst, &command, sizeof(command));
        __builtin_memcpy(dst+1356, allocations, 2 * sizeof(*allocations));
        __builtin_memcpy(dst+1372, patches, 2 * sizeof(*patches));
        ++submitted;
        if (fixture[2] == submitted + 2)
            return E_FAIL;
        r->pNewCommandBuffer = &command;
        r->NewCommandBufferSize = sizeof(command);
        r->pNewAllocationList = allocations;
        r->pNewPatchLocationList = patches;
        r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
        return S_OK;
    };
    const int left = mode == 8 ? 63 : 0;
    const int top = mode == 8 ? 17 : 0;
    D3D10_DDI_BOX box{left,top,0,left+(fixture[4] == 2 ? 285 : 165),top+34,1};
    U x = mode == 7 ? 12 : mode == 8 || mode == 9 ? 0 : mode == 10 ? 348 : 165;
    if (fixture[4] == 2) {
        t.width = 640;
        t.pitch = wd::linearPitch(t.width, t.format);
        x = 285;
    }
    if (mode == 11)
        t.mapped = true;
    if (mode == 12)
        t.readOnly = true;
    ext.pfnResourceCopyRegion(dh,{&t},0,x,0,0,{&t},0,&box,0);
    if (fixture[3]) {
        CHECK(status == E_INVALIDARG && !allocs && !submitted);
        return 0;
    }
    if (mode >= 9) {
        CHECK(status == (mode == 9 ? S_OK : E_INVALIDARG) && !allocs && !submitted);
        return 0;
    }
    CHECK(allocs == 1 && released == (mode != 1) && made == (mode != 1));
    CHECK(waited == (mode != 1 && mode != 2));
    CHECK(submitted == (mode == 1 || mode == 2 || mode == 6 ? 0u : mode == 3 ? 1u : 2u));
    CHECK(status == (mode == 1 || mode == 2 ? E_OUTOFMEMORY :
                     mode >= 3 && mode <= 6 ? E_FAIL : S_OK));
    return 0;
}
