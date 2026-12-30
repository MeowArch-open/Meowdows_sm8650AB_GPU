// Signed UMD, synthetic runtime. A prepared two-handle list is used only to
// test flush decisions. validate_group separately exercises the real codecs.
if (scenario >= 2110 && scenario <= 2119) {
    static U ignored, reports, mappedCount, bad;
    cb.pfnLockCb = [](HANDLE, D3DDDICB_LOCK *r) -> HRESULT {
        ++lockAttempts;
        ignored += r->Flags.IgnoreSync;
        if (scenario == 2113 && r->Flags.IgnoreSync)
            return E_INVALIDARG;
        if (!r->Flags.LockEntire || !r->Flags.WriteOnly || r->Flags.ReadOnly ||
            r->Flags.Discard != (scenario == 2112) || r->hAllocation != active ||
            r->Flags.DonotWait != (scenario == 2116))
            return E_FAIL;
        r->pData = mapped;
        return S_OK;
    };
    cb.pfnEscapeCb = [](HANDLE, const D3DDDICB_ESCAPE *r) -> HRESULT {
        auto &msg = *static_cast<Control *>(r->pPrivateDriverData);
        if (msg.action == Action::Maps) {
            if (r->PrivateDriverDataSize != sizeof(MapReport))
                return E_FAIL;
            auto &v = *static_cast<MapReport *>(r->pPrivateDriverData);
            U n = 0;
            for (auto count : v.modes)
                n += count;
            bad += !n || n > 64 || msg.done != n || msg.serial != n * 256;
            if (scenario == 2111)
                bad += v.modes[3] != n;
            if (scenario == 2112)
                bad += v.modes[1] != n;
            mappedCount += n;
            ++reports;
        }
        return S_OK;
    };
    cb.pfnRenderCb = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
        ++sends;
        r->pNewCommandBuffer = &command;
        r->NewCommandBufferSize = sizeof(command);
        r->pNewAllocationList = allocations;
        r->pNewPatchLocationList = patches;
        r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
        return S_OK;
    };
    CHECK(!table.pfnCreateDevice(a, &deviceArgs));
    auto h = deviceArgs.hDrvDevice;
    D3D10DDI_MIPINFO m{256, 1, 1, 256, 1, 1};
    D3D11DDIARG_CREATERESOURCE r{};
    r.pMipInfoList = &m;
    r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
    r.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
    r.Format = DXGI_FORMAT_UNKNOWN;
    r.Usage = D3D10_DDI_USAGE_DYNAMIC;
    r.BindFlags = scenario == 2114 ? 4 : scenario == 2115 ? 2 : 1;
    r.MapFlags = D3D10_DDI_CPU_ACCESS_WRITE;
    Texture t{};
    f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
    CHECK(!status && t.allocation && !t.mapped);
    const bool legacy = scenario == 2110;
    auto &b = device.s.commands;
    b.list.magic = graphics;
    b.list.operations = 1;
    b.list.resources = 2;
    b.list.indices[1] = 1;
    b.list.payload.size = 100;
    b.handles[0] = 6;
    b.handles[1] = active;
    if (scenario == 2117)
        t.shared = true;
    if (scenario == 2118 || scenario == 2119) {
        f.pfnResourceReadAfterWriteHazard(h, {&t});
        CHECK(!status && !sends && b.list.operations == 1);
        t.shared = scenario == 2119;
        if (!t.shared)
            t.allocation = 6;
        f.pfnShaderResourceViewReadAfterWriteHazard(h, {}, {&t});
        CHECK(!status && sends == 1 && !b.list.operations);
        t.allocation = active;
    } else {
        const U n = scenario == 2111 ? 65 : 1;
        for (U i = 0; i < n; ++i) {
            D3D10DDI_MAPPED_SUBRESOURCE out{};
            auto mode = scenario == 2112 ? D3D10_DDI_MAP_WRITE_DISCARD : D3D10_DDI_MAP_WRITE_NOOVERWRITE;
            f.pfnResourceMap(h, {&t}, 0, mode, scenario == 2116 ? D3D10_DDI_MAP_FLAG_DONOTWAIT : 0, &out);
            CHECK(!status && out.pData == mapped && out.RowPitch == 256 && t.mapped);
            f.pfnResourceUnmap(h, {&t}, 0);
            CHECK(!status && !t.mapped);
        }
        bool kept = scenario == 2111 || scenario == 2115;
        CHECK(sends == U(!kept) && b.list.operations == U(kept));
        CHECK(lockAttempts == n + (scenario == 2113) && unlocks == n);
        CHECK(ignored == (kept ? n : U(scenario == 2113)));
        CHECK(reports == n / 64 && !bad);
    }
    t.shared = false;
    f.pfnDestroyResource(h, {&t});
    f.pfnDestroyDevice(h);
    CHECK(!status && !bad && destroyed && sends == 1);
    if (!legacy && scenario < 2118)
        CHECK(mappedCount == unlocks && reports == 1 + (scenario == 2111));
    return 0;
}
