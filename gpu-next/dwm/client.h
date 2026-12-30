#pragma once
#include "draw.h"
#include "control.h"
namespace zorn::desktop {
struct Client {
    Immediate s;
    Pipeline p;
    Draw scratch;
    HANDLE adapter;
    PFND3DDDI_ESCAPECB escape;
    PFND3DDDI_SETPRIORITYCB priority;
    PFND3DDDI_QUERYRESIDENCYCB residency;
    PFND3DDDI_SETDISPLAYMODECB mode;
    Register registration;
    MapReport maps;
    D3D11DDI_DEVICEFUNCS legacy;
    PFNDDXGIDDI_PRESENT_MULTIPLANE_OVERLAYCB overlay;
    PFND3DDDI_OFFERALLOCATIONSCB offer;
    PFND3DDDI_RECLAIMALLOCATIONS2CB reclaim;
    U planeEvents;
    U dxClients, dxFailures;
    U pendingUploads:7, repeatCount279:5, repeatWords279:20;
    Fence pendingBytes;
};
// First use and first failure per device. No logging of resource pointers.
// A failed diagnostic escape must not change what DXGI sees.
inline HRESULT reportDx(DXGI_DDI_HDEVICE h, DxSlot slot, HRESULT hr) {
    auto s = reinterpret_cast<Immediate *>(h);
    if (!s || !s->pipeline || !s->pipeline->inspect || s->pipeline->owner != s)
        return hr;
    auto &c = *reinterpret_cast<Client *>(s);
    static_assert(U(DxSlot::Count) <= 32 && U(PlaneEvent::Count) <= 32);
    const U bit = 1u << U(slot);
    bool first = !(c.dxClients & bit);
    if (first || (FAILED(hr) && !(c.dxFailures & bit))) {
        c.dxClients |= bit;
        if (FAILED(hr))
            c.dxFailures |= bit;
        c.p.inspect(&c, {18, {U(slot), U(hr), U(first)}});
    }
    return hr;
}
template<DxSlot slot, typename Arg>
HRESULT dxResult(Arg *r, HRESULT hr) {
    return reportDx(r ? r->hDevice : 0, slot, hr);
}
extern "C" HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *);
} // namespace zorn::desktop
