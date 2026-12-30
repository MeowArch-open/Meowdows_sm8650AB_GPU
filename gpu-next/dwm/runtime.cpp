#include "d3d.h"
namespace zorn::desktop {
HRESULT flush(Builder &b, RuntimeBuffers &buffers, U w, U h, HANDLE device, HANDLE context,
              PFND3DDDI_RENDERCB send) {
    if (!b.list.operations)
        return S_OK;
    if (!device || !context || !send || !record(b, buffers, w, h))
        return E_INVALIDARG;
    D3DDDICB_RENDER r{};
    r.hContext = context;
    r.CommandLength = sizeof b.list;
    r.NumAllocations = r.NumPatchLocations = b.list.resources;
    HRESULT status = send(device, &r);
    if (SUCCEEDED(status)) {
        buffers = {r.pNewCommandBuffer,     r.NewCommandBufferSize,  r.pNewAllocationList,
                   r.NewAllocationListSize, r.pNewPatchLocationList, r.NewPatchLocationListSize};
        b = {};
    }
    return status;
}
} // namespace zorn::desktop
#ifdef ZORN_UMD_TEST
namespace zorn::desktop {
static List mem[2];
static D3DDDI_PATCHLOCATIONLIST patches[limit];
static D3DDDI_ALLOCATIONLIST entries[limit];
static int called;
static HRESULT APIENTRY mock(HANDLE device, D3DDDICB_RENDER *r) {
    if (device != HANDLE(1) || r->hContext != HANDLE(2) || r->CommandLength != sizeof(List) ||
        r->NumAllocations != 2 || r->NumPatchLocations != 2 || !entries[0].WriteOperation ||
        entries[1].WriteOperation || entries[1].hAllocation != 14 ||
        patches[1].AllocationIndex != 1 || !validList(mem[0], 1440, 3200))
        return E_FAIL;
    if (!called++)
        return E_OUTOFMEMORY;
    r->pNewCommandBuffer = &mem[1];
    r->NewCommandBufferSize = sizeof(List);
    r->pNewAllocationList = entries;
    r->pNewPatchLocationList = patches;
    r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
    return S_OK;
}
extern "C" bool testRuntime() {
    static Builder b;
    RuntimeBuffers r{mem, sizeof(List), entries, limit, patches, limit};
    auto send = [&]() { return flush(b, r, 1440, 3200, HANDLE(1), HANDLE(2), mock); };
    return b.begin(11) && b.add(Kind::Copy, {0, 0, 1440, 3200}, 14, 0, 0, 0) == Added::Ok &&
           send() == E_OUTOFMEMORY && b.list.operations == 1 && r.commands == mem &&
           send() == S_OK && !b.list.operations && r.commands == &mem[1] && r.patches == limit &&
           send() == S_OK && called == 2;
}
} // namespace zorn::desktop
#endif
#ifdef ZORN_UMD_TEST
namespace zorn::desktop {
extern "C" bool deliverTransfer(HANDLE, U);
static HRESULT APIENTRY dispatch(HANDLE device, D3DDDICB_RENDER *r) {
    if (device != HANDLE(9) || !r->hContext || r->CommandLength != sizeof(List) ||
        r->NumAllocations != r->NumPatchLocations)
        return E_FAIL;
    return deliverTransfer(r->hContext, r->NumAllocations) ? S_OK : E_FAIL;
}
static U errors;
static void APIENTRY onError(D3D10DDI_HRTCORELAYER, HRESULT hr) {
    if (hr == E_INVALIDARG)
        errors++;
}
extern "C" bool testTransfer(RuntimeBuffers *buf, HANDLE context, bool producer) {
    static D3D11DDI_DEVICEFUNCS f;
    static Immediate s;
    registerTransfers(f);
    s = {};
    s.render = dispatch;
    s.buffers = *buf;
    s.context = context;
    s.runtime = HANDLE(9);
    s.width = 1440;
    s.height = 3200;
    s.error = onError;
    Texture a{1, 1440, 3200, DXGI_FORMAT_B8G8R8A8_UNORM, !producer}, b = a;
    b.allocation = 2;
    b.readOnly = false;
    TargetView v{&a};
    D3D10DDI_HDEVICE h{&s};
    if (producer) {
        FLOAT rgba[4] = {1, 0.5f, -1, 2};
        f.pfnClearRenderTargetView(h, {&v}, rgba);
        if (s.commands.list.ops[0].rgba != 0xff0080ff)
            return false;
    } else {
        D3D10_DDI_BOX box{1, 2, 0, 61, 82, 1};
        f.pfnResourceCopy(h, {&b}, {&a});
        f.pfnResourceCopyRegion(h, {&b}, 0, 20, 40, 0, {&a}, 0, &box);
        auto &l = s.commands.list;
        if (l.operations != 2 || l.resources != 2 || l.ops[1].to.h != 80 || l.ops[1].sx != 1 ||
            l.ops[1].sy != 2 || l.ops[1].to.x != 20)
            return false;
    }
    f.pfnFlush(h);
    if (s.status != S_OK || s.commands.list.operations)
        return false;
    errors = 0;
    f.pfnResourceCopyRegion(h, {&b}, 0, 1, 0, 0, {&a}, 0, nullptr);
    if (s.status != E_INVALIDARG || errors != 1 || s.commands.list.operations)
        return false;
    s.status = S_OK;
    b.readOnly = true;
    f.pfnResourceCopy(h, {&b}, {&a});
    return s.status == E_INVALIDARG && errors == 2 && !s.commands.list.operations;
}
} // namespace zorn::desktop
#endif
#ifdef ZORN_UMD_TEST
#include "test_resources.inc"
#endif
