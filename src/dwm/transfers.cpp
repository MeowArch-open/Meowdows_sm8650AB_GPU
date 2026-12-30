#include "draw.h"
#include "../allocation.h"
namespace zorn::desktop {
namespace {
Immediate &stream(D3D10DDI_HDEVICE h) {
    return *static_cast<Immediate *>(h.pDrvPrivate);
}
} // namespace
void fail(Immediate &s, HRESULT hr, const char *fn, U line) {
    if (FAILED(s.status))
        return;
    s.status = hr;
    if (s.stats)
        s.stats(s, U(hr), s.site ? s.site : siteHash(fn, line), 0);
    if (s.error)
        s.error(s.core, hr);
}
bool drain(Immediate &s) {
    if (FAILED(s.status))
        return false;
    HRESULT hr = prepareBatch(s);
    if (SUCCEEDED(hr))
        hr = flush(s.commands, s.buffers, s.width, s.height, s.runtime, s.context, s.render);
    if (FAILED(hr))
        fail(s, hr);
    return SUCCEEDED(hr);
}
namespace {
bool usable(Immediate &, Texture *t) {
    return t && t->levels == 1 && t->allocation && t->width && t->width <= 8192 && t->height && t->height <= 8192 &&
           (linearSurface(t->format) || wd::sampledColor(t->format));
}
void emit(Immediate &s, U dst, Kind op, Rect r, U src, U x, U y, U color) {
    if (FAILED(s.status))
        return;
    auto &b = s.commands;
    if (b.list.operations && (b.list.magic != api || b.handles[0] != dst) && !drain(s))
        return;
    for (unsigned i = 0; i < 2; i++) {
        if (!b.list.operations && !b.begin(dst))
            break;
        auto result = b.add(op, r, src, x, y, color);
        if (result == Added::Ok)
            return;
        if (result != Added::Flush || !drain(s))
            break;
    }
    fail(s);
}
void APIENTRY flushDriver(D3D10DDI_HDEVICE h) {
    drain(stream(h));
}
U channel(float value) {
    if (!(value > 0))
        return 0;
    if (value >= 1)
        return 255;
    // D3D float to UNORM, nearest-even. This is a single clear constant.
    float f = value * 255.0f;
    U n = U(f);
    float tie = f - float(n);
    return n + (tie > 0.5f || (tie == 0.5f && (n & 1)));
}
void APIENTRY clear(D3D10DDI_HDEVICE h, D3D10DDI_HRENDERTARGETVIEW view, FLOAT rgba[4]) {
    clearView(h, D3D10DDI_HT_RENDERTARGETVIEW, view.pDrvPrivate, rgba, nullptr, 0);
}
// CopySubresourceRegion1 may move a rectangle within one subresource.
// Keep the KMD's disjoint-binding rule. Take the complete source snapshot
// on the GPU before writing back, including when the rectangles intersect.
void moveRegion(Immediate &s, const Texture &image, Rect dst, U sx, U sy,
                const void *data=nullptr,U pitch=0) {
    if ((!data && dst.x == sx && dst.y == sy) || !drain(s))
        return;
    const U format = U(image.format);
    wd::Header header{wd::resourceMagic, dst.w, dst.h, wd::linearPitch(dst.w, format),
                      format, 0, (wd::byteSurface(format) || dst.w % 16) ? wd::paddedImage : 0, 0, 0};
    if (!s.allocate || !s.deallocate || !wd::validHeader(header) ||
        wd::storageBytes(header) > wd::maxStorage)
        return fail(s);
    auto payload = header;
    D3DDDI_ALLOCATIONINFO2 item{};
    item.pPrivateDriverData = &payload;
    item.PrivateDriverDataSize = sizeof payload;
    // Null hResource associates an unshared allocation with the device.
    D3DDDICB_ALLOCATE alloc{};
    alloc.pPrivateDriverData = &header;
    alloc.PrivateDriverDataSize = sizeof header;
    alloc.pAllocationInfo2 = &item;
    alloc.NumAllocations = 1;
    HRESULT hr = s.allocate(s.runtime, &alloc);
    if (FAILED(hr))
        return fail(s, hr);
    if (!item.hAllocation || item.hAllocation == image.allocation)
        return fail(s, E_FAIL);
    const auto scratch = item.hAllocation;
    hr = wd::sameHeader(header, payload) ? makeResident(s, scratch, data!=nullptr) : E_FAIL;
    if (SUCCEEDED(hr)) {
        if(data){
            // Lock only the declared update rectangle, never the UBWC
            // backing. The application pointer expires when this DDI returns.
            Texture input{scratch,dst.w,dst.h,image.format,false,0,nullptr,header.pitch};
            input.owner=s.runtime;
            hr=uploadRows(s,input,data,pitch,0,0,dst.w,dst.h);
        }else emit(s, scratch, Kind::Copy, {0, 0, dst.w, dst.h}, image.allocation, sx, sy, 0);
        if (SUCCEEDED(hr) && drain(s)) {
            emit(s, image.allocation, Kind::Copy, dst, scratch, 0, 0, 0);
            drain(s);
        }
        if(SUCCEEDED(hr))hr = s.status;
    }
    // Both runtime lists hold their own references after RenderCb. Release
    // only the scratch handle, even if residency or the second batch failed.
    D3DDDICB_DEALLOCATE release{};
    release.NumAllocations = 1;
    release.HandleList = &scratch;
    HRESULT close = s.deallocate(s.runtime, &release);
    if (FAILED(hr) || FAILED(close))
        return fail(s, FAILED(hr) ? hr : close);
    auto p = s.pipeline;
    if (!data && p && p->inspect)
        p->inspect(p->owner, {17, {format, dst.w, dst.h}});
}
void APIENTRY region(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE dst, UINT di, UINT x, UINT y, UINT z,
                     D3D10DDI_HRESOURCE src, UINT si, const D3D10_DDI_BOX *box) {
    auto &s = stream(h);
    auto d = static_cast<Texture *>(dst.pDrvPrivate);
    auto a = static_cast<Texture *>(src.pDrvPrivate);
    auto observe = [&](U kind, U reason, U offset, U size) {
        auto p = s.pipeline;
        if (p && p->inspect)
            p->inspect(p->owner, {kind, {reason, di, si, x, y, z, offset, size, d ? d->bytes : 0,
                                         a ? a->bytes : 0, U(!!box), U(d && d->readOnly),
                                         U(d && a && d->allocation == a->allocation),
                                         U((d && d->mapped) || (a && a->mapped))}});
    };
    auto reject = [&](U reason) {
        observe(10, reason, box ? U(box->left) : 0,
                box ? U(box->right) - U(box->left) : (a ? a->bytes : 0));
        fail(s);
    };
    if (di || si || z || !a || !d || !a->allocation || !d->allocation ||
        d->readOnly || a->mapped || d->mapped)
        return reject(1);
    if (a->bytes || d->bytes) {
        if (!a->bytes || !d->bytes || y || a->allocation == d->allocation)
            return reject(2);
        U offset = 0, n = a->bytes;
        if (box) {
            if (box->right <= box->left || box->bottom <= box->top || box->back <= box->front)
                return;
            if (box->left < 0 || U(box->right) > a->bytes || box->top || box->bottom != 1 ||
                box->front || box->back != 1)
                return reject(3);
            offset = U(box->left);
            n = U(box->right) - offset;
        }
        if (n > d->bytes || x > d->bytes - n)
            return reject(4);
        // A submitted byte copy can outlive the UMD list. This resource
        // no longer qualifies as a pure IA reader, including after a rename.
        d->privateIA = false;
        if (!drain(s))
            return;
        auto &b = s.commands;
        if (!b.begin(d->allocation) ||
            b.add(Kind::Copy, {x, 0, n, 1}, a->allocation, offset, 0, 0) != Added::Ok)
            return reject(6);
        b.list.magic = byteCopy;
        observe(9, 0, offset, n);
        // Publish before a following Map or a draw referencing this buffer.
        drain(s);
        return;
    }
    if (!usable(s, d) || !usable(s, a) || d->format != a->format)
        return reject(7);
    U sx = 0, sy = 0, w = a->width, height = a->height;
    if (box) {
        auto r = *box;
        if (r.right <= r.left || r.bottom <= r.top || r.back <= r.front)
            return;
        if (r.front || r.back != 1 || r.left < 0 || r.top < 0 || U(r.right) > w ||
            U(r.bottom) > height)
            return fail(s);
        sx = U(r.left);
        sy = U(r.top);
        w = U(r.right) - sx;
        height = U(r.bottom) - sy;
    }
    if (w > d->width || height > d->height || x > d->width - w || y > d->height - height)
        return fail(s);
    if (a->allocation == d->allocation) {
        // A composition back buffer can also be a scrolling texture. PRESENT
        // is a bind capability, not a request to move the active display.
        // Preserve the usual two GPU passes and disjoint DMA bindings.
        if (a->width != d->width || a->height != d->height || a->pitch != d->pitch)
            return reject(8);
        return moveRegion(s, *d, {x, y, w, height}, sx, sy);
    }
    emit(s, d->allocation, Kind::Copy, {x, y, w, height}, a->allocation, sx, sy, 0);
}
void APIENTRY copy(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE d, D3D10DDI_HRESOURCE a) {
    auto dst = static_cast<Texture *>(d.pDrvPrivate);
    auto src = static_cast<Texture *>(a.pDrvPrivate);
    if (src && dst && (src->levels > 1 || dst->levels > 1)) {
        auto &s = stream(h);
        wd::Header chain{wd::resourceMagic, src->width, src->height, src->pitch, U(src->format),
                         src->levels, wd::mipImage, 0, 0};
        U n = U(wd::storageBytes(chain));
        if (!wd::validHeader(chain) || !n || n > (16u << 20) ||
            (!linearColor(src->format) && !wd::sampledColor(src->format)) || dst->format != src->format ||
            dst->levels != src->levels || dst->pitch != src->pitch ||
            dst->width != src->width || dst->height != src->height || dst->readOnly ||
            src->mapped || dst->mapped || !src->allocation || !dst->allocation ||
            src->allocation == dst->allocation)
            return fail(s);
        if (!drain(s))
            return;
        auto &b = s.commands;
        if (!b.begin(dst->allocation) ||
            b.add(Kind::Copy, {0, 0, n, 1}, src->allocation, 0, 0, 0) != Added::Ok)
            return fail(s);
        b.list.magic = byteCopy;
        drain(s);
        return;
    }
    region(h, d, 0, 0, 0, 0, a, 0, nullptr);
}
} // namespace
HRESULT uploadTile(Immediate &s,Texture &image,Rect dst,const void *data,U pitch){
    if(!image.ubwc266 || image.readOnly || image.mapped || image.owner!=s.runtime ||
       !image.allocation || !data || !pitch)return E_INVALIDARG;
    moveRegion(s,image,dst,0,0,data,pitch);
    if(SUCCEEDED(s.status))image.uploaded=true;
    return s.status;
}
void APIENTRY clearView(D3D10DDI_HDEVICE h, D3D11DDI_HANDLETYPE type, void *handle,
                        const FLOAT rgba[4], const D3D10_DDI_RECT *rects, U count) {
    auto &s = stream(h);
    if (type != D3D10DDI_HT_RENDERTARGETVIEW)
        return fail(s, E_NOTIMPL);
    auto v = static_cast<TargetView *>(handle);
    if (!rgba || !v || !usable(s, v->surface) || v->surface->readOnly ||
        v->surface->mapped || v->surface->bytes || (count && !rects))
        return fail(s);
    auto &t = *v->surface;
    U color = 0;
    for (U i = 0; i < 4; i++)
        color |= channel(rgba[i]) << (8 * i);
    if (!count)
        return emit(s, t.allocation, Kind::Fill, {0, 0, t.width, t.height}, 0, 0, 0, color);
    // Signed intersection before subtraction. Empty rectangles are no-ops.
    for (U i = 0; i < count && SUCCEEDED(s.status); ++i) {
        const auto &r = rects[i];
        LONG x = r.left > 0 ? r.left : 0, y = r.top > 0 ? r.top : 0;
        LONG right = r.right < LONG(t.width) ? r.right : LONG(t.width);
        LONG bottom = r.bottom < LONG(t.height) ? r.bottom : LONG(t.height);
        if (right > x && bottom > y)
            emit(s, t.allocation, Kind::Fill, {U(x), U(y), U(right - x), U(bottom - y)},
                 0, 0, 0, color);
    }
}
void registerTransfers(D3D11DDI_DEVICEFUNCS &f) {
    f.pfnFlush = flushDriver;
    f.pfnClearRenderTargetView = clear;
    f.pfnResourceCopy = copy;
    f.pfnResourceCopyRegion = region;
}
} // namespace zorn::desktop
