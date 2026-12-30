// Exercise the signed UMD via UpdateSubresourceUP and the real reporting ABI.
// Keep backing memory and handle lifetimes inside this callback harness.
if (scenario == 2300) {
    static U packets, runs, amount;
    static U reports, calls, bytes, textures, kinds[2], totals[2], locks;
    cb.pfnLockCb = [](HANDLE, D3DDDICB_LOCK *r) -> HRESULT {
        if (!r->Flags.LockEntire || !r->Flags.WriteOnly || r->Flags.IgnoreSync ||
            r->hAllocation != active) return E_FAIL;
        r->pData = mapped;
        ++locks;
        return S_OK;
    };
    cb.pfnEscapeCb = [](HANDLE, const D3DDDICB_ESCAPE *r) -> HRESULT {
        auto &m = *static_cast<Control *>(r->pPrivateDriverData);
        if (m.action == Action::Repeated279) {
            ++packets; runs += m.done; amount += U(m.serial * m.done);
        } else if (m.action == Action::BufferUploads) {
            ++reports; calls += m.done; bytes += U(m.serial);
        } else if (m.action == Action::Upload && textures < 2) {
            kinds[textures] = m.module.id;
            totals[textures++] = U(m.serial);
        }
        return S_OK;
    };
    CHECK(!table.pfnCreateDevice(a, &deviceArgs));
    auto h = deviceArgs.hDrvDevice;
    active = 7;
    Texture t{7, 16, 4, DXGI_FORMAT_B8G8R8A8_UNORM};
    t.owner = device.s.runtime;
    t.pitch = 64;
    t.usage = D3D10_DDI_USAGE_DEFAULT;
    unsigned char src[256];
    for (U i=0;i<256;++i) src[i]=static_cast<unsigned char>(i);
    f.pfnResourceUpdateSubresourceUP(h,{&t},0,nullptr,src,64,0);
    CHECK(!status && !t.mapped && textures==1 && kinds[0]==5 && totals[0]==256);
    for (U i=0;i<256;++i) CHECK(mapped[i]==i);
    D3D10_DDI_BOX box{2,1,0,5,3,1};
    f.pfnResourceUpdateSubresourceUP(h,{&t},0,&box,src,16,0);
    CHECK(!status && !t.mapped && textures==2 && kinds[1]==34 && totals[1]==24);
    for (U i=0;i<256;++i) {
        const U x=i%64,y=i/64;
        CHECK(mapped[i]==((y==1 || y==2) && x>=8 && x<20 ? (y-1)*16+x-8 : i));
    }
    Texture b{};
    b.owner = device.s.runtime;
    b.bytes = 64;
    b.allocation = active;
    b.usage = D3D10_DDI_USAGE_DEFAULT;
    for (U i=0;i<65;++i)
        f.pfnResourceUpdateSubresourceUP(h,{&b},0,nullptr,src,0,0);
    CHECK(!status && reports==1 && calls==64 && locks==67 && unlocks==67);
    for (U k=0;k<17;++k) device.s.stats(device.s,0,262144,2|(37<<8));
    CHECK(packets==1 && runs==16);
    device.s.stats(device.s,0,65536,2|(37<<8));
    CHECK(packets==2 && runs==17);
    device.s.stats(device.s,0,65536,2|(45<<8)); // shared
    CHECK(packets==3 && runs==18);
    device.s.stats(device.s,0,262144,2|(37<<8));
    f.pfnDestroyDevice(h);
    CHECK(packets==4 && runs==19 && amount==18*262144+65536);
    CHECK(!status && destroyed && reports==2 && calls==65 && bytes==4160);
    return 0;
}
