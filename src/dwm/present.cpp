#include "client.h"
#include "../allocation.h"
namespace zorn::desktop {
namespace {
Texture *image(Immediate &s, DXGI_DDI_HRESOURCE handle) {
    auto v = reinterpret_cast<Texture *>(handle);
    if (!v || !v->allocation || !v->runtime || v->owner != s.runtime || v->bytes ||
        !v->width || !v->height)
        return nullptr;
    // DXGI can queue a YUV surface without using the RGB blit engine.
    // Reuse the allocation contract for both created and opened handles.
    if (v->format == DXGI_FORMAT_NV12) {
        wd::Header h{wd::resourceMagic, v->width, v->height, v->pitch, 103, 0,
                     wd::paddedImage, 0, 0};
        if (v->mapped || v->ubwc266 || v->levels != 1 || (!v->presentable && !v->shared) ||
            !wd::validHeader(h))
            return nullptr;
        return v;
    }
    return linearSurface(v->format) && v->format != DXGI_FORMAT_R8_UNORM ? v : nullptr;
}
// The DXGI callback submits the OS present on the same engine context.
// This does not imply DMA completion, a vblank or permission to recycle.
HRESULT submit(DXGI_DDI_HDEVICE handle, DXGI_DDI_HRESOURCE source, DXGI_DDI_HRESOURCE dest,
               void *token,
               DXGI_DDI_PRESENT_FLAGS flags, DXGI_DDI_FLIP_INTERVAL_TYPE interval) {
    auto s = reinterpret_cast<Immediate *>(handle);
    if (!s || !s->present || !s->runtime || !s->context)
        return E_INVALIDARG;
    auto v = image(*s, source);
    auto result = [&](HRESULT hr) {
        auto p = s->pipeline;
        if (p && p->inspect)
            p->inspect(p->owner, {FAILED(hr) ? 8u : 7u,
                                  {flags.Value, U(interval), U(!!v), U(v && !v->readOnly),
                                   U(v && v->presentable), U(hr)}});
        return hr;
    };
    auto dst = dest ? image(*s, dest) : nullptr;
    if (!v || (v->format == DXGI_FORMAT_NV12 && (dest || v->readOnly)) ||
        (dest && (!dst || dst->format == DXGI_FORMAT_NV12 || (dst->format == DXGI_FORMAT_A8_UNORM) !=
                                    (v->format == DXGI_FORMAT_A8_UNORM) || dst->readOnly || dst->allocation == v->allocation)) ||
        (flags.Flip && (dest || v->readOnly || !v->presentable)))
        return result(E_INVALIDARG);
    // Let DXGI schedule zero-interval flips. This does not enable tearing
    // or change the panel's latch or release conditions.
    // For DXGI blits, pass the destination through (zero lets DXGK supply
    // the current primary). The KMD validates rectangles and builds GPU DMA.
    if (flags.Blt == flags.Flip || (flags.Value & ~0x43u) ||
        U(interval) > DXGI_DDI_FLIP_INTERVAL_FOUR)
        return result(E_NOTIMPL);
    if (!drain(*s))
        return result(s->status);
    DXGIDDICB_PRESENT cb{};
    cb.hContext = s->context;
    cb.hSrcAllocation = v->allocation;
    cb.hDstAllocation = dst ? dst->allocation : 0;
    cb.pDXGIContext = token;
    return result(s->present(s->runtime, &cb));
}
HRESULT APIENTRY flip(DXGI_DDI_ARG_PRESENT *r) {
    return reportDx(r ? r->hDevice : 0, DxSlot::Present, [&]() -> HRESULT {
        if (!r || r->SrcSubResourceIndex || r->DstSubResourceIndex)
            return E_INVALIDARG;
        return submit(r->hDevice, r->hSurfaceToPresent, r->hDstResource, r->pDXGIContext, r->Flags, r->FlipInterval);
    }());
}
// D3D11 PresentCompositionBuffers packages multiple completed surfaces into
// one redirected blit. The runtime owns the group through pDXGIContext.
// Its legacy loop suppresses all but the final PresentCB. Present1 instead
// requires a single callback on this thread, after draining the context.
HRESULT groupPresent(DXGI_DDI_ARG_PRESENT1 &r) {
    auto s = reinterpret_cast<Immediate *>(r.hDevice);
    auto list = r.phSurfacesToPresent;
    auto reject = [&](U reason, U index = 0) {
        auto p = s ? s->pipeline : nullptr;
        if (p && p->inspect)
            p->inspect(p->owner, {8, {r.Flags.Value, U(r.FlipInterval), 0, 0, 0,
                                      U(E_INVALIDARG), r.SurfacesToPresent, reason, index,
                                      reason == 4 ? list[index].SubResourceIndex : 0,
                                      r.DstSubResourceIndex, r.DirtyRects, U(!!r.pDirtyRects), U(!!r.hDstResource)}});
        return E_INVALIDARG;
    };
    if (!s || !s->present || !s->runtime || !s->context)
        return reject(1);
    if (!list || !r.SurfacesToPresent || r.DstSubResourceIndex || (r.DirtyRects && !r.pDirtyRects))
        return reject(2);
    if (r.SurfacesToPresent > 1 && (!r.Flags.Blt || r.Flags.Flip || r.hDstResource || !r.pDXGIContext))
        return reject(3);
    for (U i = 0; i < r.SurfacesToPresent; ++i) {
        if (list[i].SubResourceIndex)
            return reject(4, i);
        auto v = image(*s, list[i].hSurface);
        if (!v || v->mapped)
            return reject(5, i);
    }
    return submit(r.hDevice, list[r.SurfacesToPresent - 1].hSurface, r.hDstResource,
                  r.pDXGIContext, r.Flags, r.FlipInterval);
}
HRESULT APIENTRY flip1(DXGI_DDI_ARG_PRESENT1 *r) {
    if (!r)
        return E_INVALIDARG;
    HRESULT hr = groupPresent(*r);
    if (r->SurfacesToPresent > 1)
        reportDx(r->hDevice, DxSlot::ArrayPresent, hr);
    return reportDx(r->hDevice, DxSlot::Present1, hr);
}
HRESULT APIENTRY resolve(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *r) {
    return reportDx(r ? r->hDevice : 0, DxSlot::Resolve, [&]() -> HRESULT {
        auto s = r ? reinterpret_cast<Immediate *>(r->hDevice) : nullptr;
        if (!s || !image(*s, r->hResource))
            return E_INVALIDARG;
        // Linear NV12 has no auxiliary surface to resolve either.
        return drain(*s) ? S_OK : s->status;
    }());
}
HRESULT APIENTRY rotate(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *r) {
    return reportDx(r ? r->hDevice : 0, DxSlot::Rotate, [&]() -> HRESULT {
        auto s = r ? reinterpret_cast<Immediate *>(r->hDevice) : nullptr;
        if (!s || !r->pResources || r->Resources < 2 || r->Resources > 16)
            return E_INVALIDARG;
        Texture *items[16]{};
        for (U i = 0; i < r->Resources; i++) {
            auto t = items[i] = image(*s, r->pResources[i]);
            if (!t || t->readOnly || !t->presentable || t->width != items[0]->width ||
                t->format != items[0]->format || t->height != items[0]->height || t->pitch != items[0]->pitch)
                return E_INVALIDARG;
            for (U j = 0; j < i; j++)
                if (t->allocation == items[j]->allocation || t->runtime == items[j]->runtime)
                    return E_INVALIDARG;
        }
        if (!drain(*s))
            return s->status;
        // Views keep their logical resource pointers. The allocation and its
        // deallocation identity must travel together, 0 <- 1, ..., last <- 0.
        auto first = *items[0];
        for (U i = 1; i < r->Resources; i++)
            *items[i - 1] = *items[i];
        *items[r->Resources - 1] = first;
        return S_OK;
    }());
}
} // namespace
void registerPresentation(DXGI1_3_DDI_BASE_FUNCTIONS &f) {
    f.pfnPresent = flip;
    f.pfnPresent1 = flip1;
    f.pfnRotateResourceIdentities = rotate;
    f.pfnResolveSharedResource = resolve;
}
} // namespace zorn::desktop
