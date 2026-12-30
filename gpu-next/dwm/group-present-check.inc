// PresentCompositionBuffers. The opaque token describes the entire group.
// A draw precedes the callback so a loop over the surfaces cannot pass.
if (fixture[0] == 14) {
    auto list = reinterpret_cast<DXGI_DDI_ARG_PRESENTSURFACE *>(fixture + 128);
    auto items = reinterpret_cast<Texture *>(fixture + 1024);
    static_assert(1024 + 32 * sizeof(Texture) <= sizeof(fixture));
    static U rendered, presented;
    U mode = fixture[1], count = fixture[2];
    CHECK(count <= 32);
    for (U i = 0; i < count; ++i) {
        auto &v = items[i];
        v.owner = HANDLE(2);
        v.runtime = HANDLE(UINT_PTR(0x60+i));
        v.allocation = 91+i;
        v.width = 64+i;
        v.height = 32;
        v.presentable = true;
        v.levels = 1;
        v.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        list[i] = {UINT_PTR(&v), 0};
    }
    DXGI_DDI_ARG_PRESENT1 r{};
    r.hDevice = id;
    r.phSurfacesToPresent = list;
    r.SurfacesToPresent = count;
    r.pDXGIContext = HANDLE(9);
    r.Flags.Blt = 1;
    if (mode == 1) items[1].owner = HANDLE(3);
    if (mode == 2) list[count-1].SubResourceIndex = 1;
    if (mode == 3) items[1].mapped = true;
    if (mode == 4) r.hDstResource = list[1].hSurface;
    if (mode == 5) r.Flags.Value = 2;
    if (mode == 6) r.pDXGIContext = nullptr;
    if (mode == 7) r.DirtyRects = 1;
    if (mode == 8) r.phSurfacesToPresent = nullptr;
    if (mode == 9) list[1].hSurface = 0;
    device.s.render = [](HANDLE h, D3DDDICB_RENDER *p) -> HRESULT {
        if (h != HANDLE(2) || p->NumAllocations != 1 || allocations[0].hAllocation != 91 ||
            presented || rendered++)
            return E_FAIL;
        if (fixture[1] == 10) return E_OUTOFMEMORY;
        p->pNewCommandBuffer = &command;
        p->NewCommandBufferSize = sizeof(command);
        p->pNewAllocationList = allocations;
        p->pNewPatchLocationList = patches;
        p->NewAllocationListSize = p->NewPatchLocationListSize = limit;
        return S_OK;
    };
    device.s.present = [](HANDLE h, DXGIDDICB_PRESENT *p) -> HRESULT {
        if (h != HANDLE(2) || p->hContext != HANDLE(3) || p->pDXGIContext != HANDLE(9) ||
            rendered != 1 || p->hDstAllocation || p->hSrcAllocation != U(90+fixture[2]) ||
            p->BroadcastContextCount || presented++)
            return E_FAIL;
        return fixture[1] == 11 ? D3DDDIERR_DEVICEREMOVED : S_OK;
    };
    if (count) {
        TargetView view{items};
        FLOAT value[] = {1,0,0,1};
        ext.pfnClearView(dh, D3D10DDI_HT_RENDERTARGETVIEW, &view, value, nullptr, 0);
        CHECK(!status && device.s.commands.list.operations == 1);
    }
    HRESULT hr = display.pfnPresent1(&r);
    const bool valid = count && (!mode || mode >= 10) && !fixture[3];
    CHECK(rendered == U(valid) && presented == U(valid && mode != 10));
    return U(hr);
}
