#include "draw.h"
#include "../allocation.h"
namespace zorn::desktop {
namespace {
using H = D3D10DDI_HDEVICE;
Immediate &device(H h) { return *static_cast<Immediate *>(h.pDrvPrivate); }
// Application maps access the final allocation through the runtime's
// synchronized Lock. This driver never maintains a staging shadow.
// A texture upload supplies its own source pitch. t.bytes stays buffer-only.
HRESULT lockResource(Immediate &s, Texture &t, bool discard, bool noWait, void *&data,
                     U access = D3D10_DDI_CPU_ACCESS_WRITE, bool appendIA = false) {
    if (t.ubwc266 || !s.lock || !s.unlock || !s.runtime || s.runtime != t.owner || t.mapped || t.readOnly ||
        !t.allocation)
        return E_INVALIDARG;
    const bool referenced = needsDrain(s.commands, t);
    // Only IA inputs to graphics are read-only here. Copies (including
    // byte copies) may be GPU writers. NO_OVERWRITE protects the input
    // range only. Do not reuse this permission for a discard or texture.
    appendIA = appendIA && !discard && !noWait && t.privateIA && t.bytes &&
               t.usage == D3D10_DDI_USAGE_DYNAMIC && !t.shared && !t.presentable &&
               access == D3D10_DDI_CPU_ACCESS_WRITE &&
               (!referenced || (s.commands.list.magic == graphics &&
                 s.commands.list.resources && s.commands.list.resources <= limit &&
                 s.commands.handles[0] != t.allocation));
    if (FAILED(s.status) || (!appendIA && referenced && !drain(s)))
        return s.status;
    bool privateStaging = false;
    if (auto p = s.pipeline; p && p->pendingCount) {
        for (U i = 0; i < p->pendingCount; ++i)
            if (p->pending[i] == t.allocation) {
                if (t.usage == D3D10_DDI_USAGE_STAGING) {
                    privateStaging = true;
                    break;
                }
                // Default buffers may receive UpdateSubresource before a
                // GPU operation. Do not touch the allocation before its fence.
                if (noWait)
                    return DXGI_ERROR_WAS_STILL_DRAWING;
                HRESULT ready = makeResident(s, t.allocation, true);
                if (FAILED(ready))
                    return ready;
                p->forgetPending(t.allocation);
                p->cpuObjects++;
                break;
            }
    }
    D3DDDICB_LOCK request{};
    request.hAllocation = t.allocation;
    request.Flags.ReadOnly = access == D3D10_DDI_CPU_ACCESS_READ;
    request.Flags.WriteOnly = access == D3D10_DDI_CPU_ACCESS_WRITE;
    request.Flags.LockEntire = 1;
    // Noncached linear allocations on aperture segment 1. Still use
    // LockCb/UnlockCb for lifetime and publication. No persistent CPU VA.
    request.Flags.IgnoreSync = appendIA;
    request.Flags.Discard = discard;
    request.Flags.DonotWait = noWait;
    const auto original = request;
    HRESULT hr = s.lock(s.runtime, &request);
    if (appendIA && (hr == E_INVALIDARG || hr == DXGI_ERROR_INVALID_CALL ||
                     hr == D3DERR_NOTAVAILABLE)) {
        if (referenced && !drain(s))
            return s.status;
        request = original;
        request.Flags.IgnoreSync = 0;
        appendIA = false;
        hr = s.lock(s.runtime, &request);
    }
    if (privateStaging && !noWait && (hr == E_INVALIDARG || hr == DXGI_ERROR_INVALID_CALL)) {
        // If the runtime requires a resident lock, wait before a single
        // retry. Never convert a nonblocking map into a blocking request.
        ++s.pipeline->stagingRetry;
        hr = makeResident(s, t.allocation, true);
        if (FAILED(hr))
            return hr;
        s.pipeline->forgetPending(t.allocation);
        s.pipeline->cpuObjects++;
        request = original;
        hr = s.lock(s.runtime, &request);
    }
    if (FAILED(hr))
        return hr;
    if (!request.hAllocation || !request.pData ||
        (!discard && t.allocation != request.hAllocation)) {
        auto id = request.hAllocation ? request.hAllocation : t.allocation;
        D3DDDICB_UNLOCK undo{1, &id};
        hr = s.unlock(s.runtime, &undo);
        return FAILED(hr) ? hr : E_FAIL;
    }
    if (request.hAllocation != t.allocation) {
        // Discard may return a different VidMm allocation.
        hr = makeResident(s, request.hAllocation, true);
        if (FAILED(hr)) {
            D3DDDICB_UNLOCK undo{1, &request.hAllocation};
            s.unlock(s.runtime, &undo);
            return hr;
        }
        if (auto p = s.pipeline) {
            for (auto &v : p->vertices)
                if (v.id == t.allocation)
                    v.id = request.hAllocation;
            if (p->index.id == t.allocation)
                p->index.id = request.hAllocation;
        }
        t.allocation = request.hAllocation;
    }
    t.mapKind = appendIA ? (referenced ? 6 : 7) : discard ? (referenced ? 4 : 5) : 0;
    data = request.pData;
    t.mapped = true;
    (t.usage == D3D10_DDI_USAGE_STAGING ? s.stagingMaps : s.writers)++;
    return S_OK;
}
HRESULT publish(Immediate &s, Texture &t, U bytes, U category) {
    U &count = t.usage == D3D10_DDI_USAGE_STAGING ? s.stagingMaps : s.writers;
    if (!t.mapped || !count || t.owner != s.runtime || !s.unlock)
        return E_INVALIDARG;
    D3DDDICB_UNLOCK request{1, &t.allocation};
    HRESULT hr = s.unlock(s.runtime, &request);
    if (SUCCEEDED(hr)) {
        if (s.stats)
            s.stats(s, 0, bytes, category);
        t.mapped = false;
        count--;
    }
    return hr;
}
// LockCb and the application use different HRESULT namespaces from
// pfnSetErrorCb. Only the DDI code leaves a busy Map retryable in D3D11.
void mapError(Immediate &s, HRESULT hr, bool noWait, bool dynamic) {
    if (!noWait || FAILED(s.status) ||
        (hr != D3DERR_WASSTILLDRAWING && hr != DXGI_ERROR_WAS_STILL_DRAWING &&
         hr != DXGI_DDI_ERR_WASSTILLDRAWING))
        return fail(s, hr);
    if (auto p = s.pipeline) {
        p->mapBusyDxgi += hr == DXGI_ERROR_WAS_STILL_DRAWING;
        p->mapBusyDdi += hr == DXGI_DDI_ERR_WASSTILLDRAWING;
        p->mapBusyDynamic += dynamic;
        if (++p->mapBusy == 1 && p->inspect)
            p->inspect(p->owner, {16, {}});
    }
    if (s.error)
        s.error(s.core, DXGI_DDI_ERR_WASSTILLDRAWING);
}
void APIENTRY mapWrite(H h, D3D10DDI_HRESOURCE r, U sub, D3D10_DDI_MAP mode, U flags,
                       D3D10DDI_MAPPED_SUBRESOURCE *out) {
    auto &s = device(h);
    auto t = static_cast<Texture *>(r.pDrvPrivate);
    if (out)
        *out = {};
    if (out && t && t->usage == D3D10_DDI_USAGE_STAGING) {
        const U access = mode == D3D10_DDI_MAP_READ        ? 2u
                         : mode == D3D10_DDI_MAP_WRITE     ? 1u
                         : mode == D3D10_DDI_MAP_READWRITE ? 3u
                                                           : 0u;
        if (!access || (access & ~t->mapAccess) || sub >= t->levels ||
            (flags & ~U(D3D10_DDI_MAP_FLAG_DONOTWAIT)))
            return fail(s);
        void *data = nullptr;
        if (flags && s.pipeline)
            ++s.pipeline->mapNoWait;
        HRESULT hr = lockResource(s, *t, false, flags != 0, data, access);
        if (FAILED(hr))
            return mapError(s, hr, flags != 0, false);
        if (t->bytes) {
            t->mappedSub = 0;
            *out = {data, t->bytes, t->bytes};
            return;
        }
        auto m = wd::level(t->width, t->height, sub);
        U pitch = t->levels > 1 ? m.pitch : t->pitch;
        t->mappedSub = sub;
        *out = {static_cast<unsigned char *>(data) + m.offset, pitch, pitch * m.height};
        return;
    }
    if (!out || sub || !t || !t->bytes || t->usage != D3D10_DDI_USAGE_DYNAMIC ||
        (mode != D3D10_DDI_MAP_WRITE_DISCARD && mode != D3D10_DDI_MAP_WRITE_NOOVERWRITE) ||
        (flags & ~U(D3D10_DDI_MAP_FLAG_DONOTWAIT)))
        return fail(s);
    void *data = nullptr;
    if (flags && s.pipeline)
        ++s.pipeline->mapNoWait;
    HRESULT hr = lockResource(s, *t, mode == D3D10_DDI_MAP_WRITE_DISCARD, flags != 0, data,
                              D3D10_DDI_CPU_ACCESS_WRITE, mode == D3D10_DDI_MAP_WRITE_NOOVERWRITE);
    if (FAILED(hr))
        return mapError(s, hr, flags != 0, true);
    *out = {data, t->bytes, t->bytes};
}
void APIENTRY unmapWrite(H h, D3D10DDI_HRESOURCE r, U sub) {
    auto &s = device(h);
    auto t = static_cast<Texture *>(r.pDrvPrivate);
    HRESULT hr = t ? closeMap(s, *t, sub) : E_INVALIDARG;
    if (FAILED(hr))
        fail(s, hr);
}
void APIENTRY update(H h, D3D10DDI_HRESOURCE r, U sub, const D3D10_DDI_BOX *box, const void *data,
                     U pitch, U) {
    auto &s = device(h);
    auto t = static_cast<Texture *>(r.pDrvPrivate);
    if (!t || sub >= t->levels || t->usage != D3D10_DDI_USAGE_DEFAULT)
        return fail(s);
    if (!t->bytes) {
        U x = 0, y = 0, w = wd::minify(t->width, sub), rows = wd::minify(t->height, sub);
        if (box) {
            if (box->left < 0 || box->top < 0 || box->front || box->back != 1 ||
                box->right <= box->left || box->bottom <= box->top)
                return fail(s);
            x = U(box->left);
            y = U(box->top);
            w = U(box->right) - x;
            rows = U(box->bottom) - y;
        }
        HRESULT hr = uploadRows(s, *t, data, pitch, x, y, w, rows, sub);
        if (FAILED(hr))
            fail(s, hr);
        return;
    }
    U start = 0, n = t->bytes;
    if (box) {
        if (box->top || box->front || box->bottom != 1 || box->back != 1 || box->left < 0 ||
            box->right <= box->left || U(box->right) > n)
            return fail(s);
        start = U(box->left);
        n = U(box->right) - start;
    }
    HRESULT hr = upload(s, *t, data, start, n);
    if (FAILED(hr))
        fail(s, hr);
}
} // namespace
HRESULT upload(Immediate &s, Texture &t, const void *src, U start, U n) {
    if (!src || !n || n > t.bytes || start > t.bytes - n)
        return E_INVALIDARG;
    void *data = nullptr;
    HRESULT hr = lockResource(s, t, false, false, data);
    if (FAILED(hr))
        return hr;
    __builtin_memcpy(static_cast<unsigned char *>(data) + start, src, n);
    return publish(s, t, n, 1);
}
HRESULT uploadRows(Immediate &s, Texture &t, const void *source, U pitch, U x, U y, U width,
                   U height, U sub, bool initial) {
    if (sub >= t.levels || sub >= 14)
        return E_INVALIDARG;
    const auto m = wd::level(t.width, t.height, sub);
    U row = t.levels > 1 ? m.pitch : t.pitch;
    // The caller explicitly supplied application data. A complete UP upload
    // includes UV rows at SysMemPitch * height. No scanout-time CPU mapping.
    if(t.format==DXGI_FORMAT_NV12){
        if(!source || x || y || sub || width!=t.width || height!=t.height ||
           !width || !height || width>1920 || height>3200 || ((width|height)&1) ||
           pitch<width || row!=wd::videoPitch(width,height) ||
           Fence(pitch)*(height+height/2)>~U(0))return E_INVALIDARG;
        void *data=nullptr;
        auto rc=lockResource(s,t,false,false,data);
        if(FAILED(rc))return rc;
        for(U i=0;i<height+height/2;i++)
            __builtin_memcpy(static_cast<unsigned char*>(data)+i*row,
                             static_cast<const unsigned char*>(source)+i*pitch,width);
        rc=publish(s,t,width*(height+height/2),2);
        if(SUCCEEDED(rc))t.uploaded=true;
        return rc;
    }
    const U unit = wd::texelBytes(t.format);
    if (!source || !width || !height || t.bytes || (!linearSurface(t.format) && !wd::sampledColor(t.format)) ||
        width > m.width || height > m.height || x > m.width - width || y > m.height - height ||
        row < m.width * unit || pitch < width * unit ||
        Fence(pitch) * (height - 1) + width * unit > ~U(0))
        return E_INVALIDARG;
    if(t.ubwc266)return uploadTile(s,t,{x,y,width,height},source,pitch);
    void *data = nullptr;
    HRESULT hr = lockResource(s, t, false, false, data);
    if (FAILED(hr))
        return hr;
    // The application's UP pointer expires on return. Copy only the declared
    // row bytes into the final allocation. No shadow and no render-time map.
    auto dst = static_cast<unsigned char *>(data) + m.offset + y * row + x * unit;
    auto src = static_cast<const unsigned char *>(source);
    const U line = width * unit;
    const bool tight = line == row && line == pitch;
    if (tight)
        __builtin_memcpy(dst, src, line * height);
    else
        for (U i = 0; i < height; ++i)
            __builtin_memcpy(dst + i * row, src + i * pitch, line);
    // The low byte is the original traffic bucket. The rest describes
    // the successful upload without retaining the UP pointer or pixels.
    U kind = initial ? 0u : (width == m.width && height == m.height ? 1u : 2u);
    U profile = kind | (U(tight) << 2) | (U(t.shared) << 3) |
                (U(t.presentable) << 4) | (U(t.uploaded) << 5) | (U(unit == 1) << 6);
    const U bucket = width == 1440 && height == 3200 ? 3 : 2;
    HRESULT rc = publish(s, t, line * height, bucket | (profile << 8));
    if (SUCCEEDED(rc))
        t.uploaded = true;
    return rc;
}
// The runtime owns the UP pointers only until CreateResource returns.
// Every source and row pitch was validated by describe before allocation.
HRESULT uploadChain(Immediate &s, Texture &t, const D3D10_DDIARG_SUBRESOURCE_UP *up) {
    void *data = nullptr;
    HRESULT hr = lockResource(s, t, false, false, data);
    if (FAILED(hr))
        return hr;
    U bytes = 0;
    for (U i = 0; i < t.levels; ++i) {
        const auto m = wd::level(t.width, t.height, i);
        auto dst = static_cast<unsigned char *>(data) + m.offset;
        auto src = static_cast<const unsigned char *>(up[i].pSysMem);
        for (U y = 0; y < m.height; ++y)
            __builtin_memcpy(dst + y * m.pitch, src + y * up[i].SysMemPitch, m.width * 4);
        bytes += m.width * m.height * 4;
    }
    HRESULT rc = publish(s, t, bytes, 2 | (3u << 8));
    if (SUCCEEDED(rc))
        t.uploaded = true;
    return rc;
}
HRESULT closeMap(Immediate &s, Texture &t, U sub) {
    if (!t.mapped || sub != t.mappedSub || sub >= t.levels)
        return E_INVALIDARG;
    if (t.usage == D3D10_DDI_USAGE_STAGING) {
        if (t.bytes)
            return publish(s, t, t.bytes, 0);
        const auto m = wd::level(t.width, t.height, sub);
        return publish(s, t, (t.levels > 1 ? m.pitch : t.pitch) * m.height, 0);
    }
    if (sub || t.usage != D3D10_DDI_USAGE_DYNAMIC)
        return E_INVALIDARG;
    return publish(s, t, t.bytes, t.mapKind);
}
void registerUploads(D3D11DDI_DEVICEFUNCS &f) {
    f.pfnStagingResourceMap = mapWrite;
    f.pfnStagingResourceUnmap = unmapWrite;
    f.pfnResourceUpdateSubresourceUP = f.pfnDefaultConstantBufferUpdateSubresourceUP = update;
    f.pfnResourceMap = f.pfnDynamicIABufferMapNoOverwrite = f.pfnDynamicIABufferMapDiscard =
        f.pfnDynamicConstantBufferMapDiscard = f.pfnDynamicResourceMapDiscard = mapWrite;
    f.pfnResourceUnmap = f.pfnDynamicIABufferUnmap = f.pfnDynamicConstantBufferUnmap =
        f.pfnDynamicResourceUnmap = unmapWrite;
}
} // namespace zorn::desktop
