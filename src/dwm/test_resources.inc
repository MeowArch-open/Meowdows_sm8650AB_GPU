// Compiled with the user headers, called by the kernel-side ARM64 test.
#include "../allocation.h"
#include "test_paging.h"
namespace zorn::desktop {
extern "C" bool allocateInKernel(const wd::Header *, const wd::Header *, U *);
extern "C" bool dropInKernel();
static wd::Header lastResource;
static U allocatedCount, freedCount;
static HRESULT APIENTRY allocateTest(HANDLE dev, D3DDDICB_ALLOCATE *a) {
    if (dev != HANDLE(24) || !a->hResource || a->NumAllocations != 1 || !a->pAllocationInfo2 ||
        a->PrivateDriverDataSize != sizeof(wd::Header))
        return E_FAIL;
    auto &item = a->pAllocationInfo2[0];
    if (item.PrivateDriverDataSize != sizeof(wd::Header))
        return E_FAIL;
    auto head = static_cast<const wd::Header *>(a->pPrivateDriverData);
    auto single = static_cast<const wd::Header *>(item.pPrivateDriverData);
    if (!wd::sameHeader(*head, *single) || item.Flags.Primary != (head->flags == wd::primaryImage))
        return E_FAIL;
    if (!allocateInKernel(head, single, &item.hAllocation))
        return E_FAIL;
    lastResource = *head;
    allocatedCount++;
    return S_OK;
}
static HRESULT APIENTRY freeTest(HANDLE dev, const D3DDDICB_DEALLOCATE *d) {
    if (dev != HANDLE(24) || !d->hResource || d->NumAllocations)
        return E_FAIL;
    if (d->hResource == HANDLE(2))
        return S_OK; // local open only
    if (!dropInKernel())
        return E_FAIL;
    freedCount++;
    return S_OK;
}
extern "C" bool testResources() {
    static D3D11DDI_DEVICEFUNCS f;
    static Immediate s;
    static Pipeline pipeline;
    pipeline.paging = immediatePaging();
    s.pipeline = &pipeline;
    registerResources(f);
    s.runtime = HANDLE(24);
    s.allocate = allocateTest;
    s.deallocate = freeTest;
    D3D10DDI_HDEVICE dev{&s};
    Texture t{}, other{};
    D3D10DDI_MIPINFO mip{};
    D3D11DDIARG_CREATERESOURCE d{};
    d.pMipInfoList = &mip;
    d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.BindFlags = D3D10_DDI_BIND_CONSTANT_BUFFER;
    d.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
    auto allocate = [&](U w, U h) {
        mip = {w, h, 1, w, h, 1};
        f.pfnCreateResource(dev, &d, {&t}, {HANDLE(1)});
    };
    allocate(17, 1);
    if (!FAILED(s.status) || allocatedCount)
        return false;
    s.status = S_OK;
    allocate(16, 1);
    if (s.status || t.bytes != 16 || !t.allocation || t.pitch != 64)
        return false;
    f.pfnDestroyResource(dev, {&t});
    if (s.status || t.allocation || freedCount != 1)
        return false;
    d.BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE | D3D10_DDI_BIND_RENDER_TARGET;
    d.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    d.MiscFlags = D3D10_DDI_RESOURCE_MISC_SHARED;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    allocate(193, 127);
    if (s.status || !t.allocation || t.pitch != 832 || t.bytes || t.width != 193 || t.height != 127)
        return false;
    wd::Header payload = lastResource;
    D3DDDI_OPENALLOCATIONINFO2 info{};
    info.hAllocation = 1001;
    info.pPrivateDriverData = &payload;
    info.PrivateDriverDataSize = sizeof payload;
    D3D10DDIARG_OPENRESOURCE open{};
    open.NumAllocations = 1;
    open.pOpenAllocationInfo2 = &info;
    open.pPrivateDriverData = &lastResource;
    open.PrivateDriverDataSize = sizeof lastResource;
    payload.pitch++;
    f.pfnOpenResource(dev, &open, {&other}, {HANDLE(2)});
    if (!FAILED(s.status) || other.allocation)
        return false;
    s.status = S_OK;
    payload = lastResource;
    f.pfnOpenResource(dev, &open, {&other}, {HANDLE(2)});
    if (s.status || other.allocation != 1001 || other.pitch != 832 || other.width != 193)
        return false;
    f.pfnDestroyResource(dev, {&other});
    f.pfnDestroyResource(dev, {&t});
    if (s.status || other.allocation || t.allocation)
        return false;
    DXGI_DDI_PRIMARY_DESC primary{};
    d.pPrimaryDesc = &primary;
    d.BindFlags |= D3D10_DDI_BIND_PRESENT;
    allocate(1440, 3200);
    if (s.status || !t.allocation || lastResource.flags != wd::primaryImage)
        return false;
    f.pfnDestroyResource(dev, {&t});
    D3D10DDI_MIPINFO levels[11]{};
    for (U i = 0; i < 11; ++i) {
        U w = 1024 >> i, h = i < 10 ? 512 >> i : 1;
        levels[i] = {w, h, 1, w, h, 1};
    }
    d.pPrimaryDesc = nullptr;
    d.MiscFlags = 0;
    d.BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE;
    d.pMipInfoList = levels;
    d.MipLevels = 11;
    f.pfnCreateResource(dev, &d, {&t}, {HANDLE(1)});
    if (s.status || !t.allocation || t.levels != 11 || t.pitch != 4096 ||
        lastResource.flags != wd::mipImage || wd::storageBytes(lastResource) != 2805760)
        return false;
    f.pfnDestroyResource(dev, {&t});
    return !s.status && allocatedCount == 4 && freedCount == 4;
}
} // namespace zorn::desktop
