if (fixture[0] == 13) {
    auto items = reinterpret_cast<Texture *>(fixture + 512);
    static_assert(sizeof(Texture) * 65 <= sizeof(fixture) - 512);
    static DXGI_DDI_HRESOURCE ids[65];
    static BOOL discarded[66];
    UINT count = fixture[1] ? 65 : 1;
    for (U i = 0; i < count; ++i) {
        items[i].owner = HANDLE(2);
        items[i].allocation = 101 + i;
        ids[i] = reinterpret_cast<DXGI_DDI_HRESOURCE>(&items[i]);
        discarded[i] = 42;
    }
    if (fixture[1] == 7)
        items[64].owner = HANDLE(9);
    discarded[count] = 123;
    DXGI_DDI_ARG_OFFERRESOURCES offer{id, ids, count, D3DDDI_OFFER_PRIORITY_NORMAL};
    HRESULT hr = display.pfnOfferResources(&offer);
    if (fixture[1] == 7 || fixture[1] == 9) {
        CHECK(!offered && !oldCalls && !made && !calls2);
        return U(hr);
    }
    CHECK(hr == S_OK && offered == count);
    DXGI_DDI_ARG_RECLAIMRESOURCES reclaim{id, ids, fixture[1] == 3 ? nullptr : discarded, count};
    hr = display.pfnReclaimResources(&reclaim);
    CHECK(discarded[count] == 123);
    if (!fixture[1]) {
        CHECK(oldCalls == 1 && !calls2 && !made);
        return U(hr);
    }
    CHECK(!oldCalls && made == 1);
    if (fixture[1] <= 3) {
        CHECK(calls2 == 2 && recovered == 65 && waits == (fixture[1] == 1 ? 0 : 2));
        for (U i = 0; i < count; ++i)
            CHECK(discarded[i] == (fixture[1] == 3 ? 42 : int(i & 1)));
    } else {
        CHECK(calls2 == (fixture[1] == 8 ? 0u : 1u) && waits == U(fixture[1] == 6));
    }
    ext.pfnDestroyDevice(dh);
    CHECK(destroyed == 1 && dropped == U(fixture[1] != 8));
    return U(hr);
}
