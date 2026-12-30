#include "draw.h"
#include "../allocation.h"
namespace zorn::desktop {
namespace {
using namespace wd;
using H = D3D10DDI_HDEVICE;
Immediate &device(H h) { return *static_cast<Immediate *>(h.pDrvPrivate); }
bool allowed(const Header &a) {
    if (!validHeader(a))
        return false;
    if (storageBytes(a) > maxStorage)
        return false;
    if (a.format==103 || (a.format==28 && a.flags==primaryImage) || a.flags == bufferData || a.flags == paddedImage || a.flags == mipImage)
        return true;
    return a.w <= 8192 && a.h <= 8192 && a.pitch == linearPitch(a.w, a.format) &&
           (a.flags == primaryImage || a.pitch == a.w * 4);
}
bool describe(const D3D11DDIARG_CREATERESOURCE &a, Header &out) {
    if (!a.pMipInfoList || a.ArraySize != 1 || !a.MipLevels || a.MipLevels > 14 ||
        a.SampleDesc.Count != 1 || a.SampleDesc.Quality || a.ByteStride ||
        (a.MiscFlags & ~U(D3D10_DDI_RESOURCE_MISC_SHARED | D3D10_DDI_RESOURCE_AUTO_GEN_MIP_MAP |
                          D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE)))
        return false;
    auto &m = a.pMipInfoList[0];
    U w = m.TexelWidth, h = m.TexelHeight;
    if (!w || !h || m.TexelDepth != 1)
        return false;
    if(a.pPrimaryDesc && a.pPrimaryDesc->ModeDesc.Format!=DXGI_FORMAT_UNKNOWN &&
       a.pPrimaryDesc->ModeDesc.Format!=a.Format &&
       (a.Format==DXGI_FORMAT_NV12 || a.Format==DXGI_FORMAT_R8G8B8A8_UNORM))return false;
    if(a.Format==DXGI_FORMAT_NV12) {
        // DXGI requests RT_OUTPUT on a YUV presentation surface. This
        // permits allocation only. No RGB shader, RTV or decoder binding.
        if(a.ResourceDimension!=D3D10DDIRESOURCE_TEXTURE2D || a.MipLevels!=1 ||
           a.Usage!=D3D10_DDI_USAGE_DEFAULT || a.MapFlags ||
           (a.BindFlags & ~U(D3D10_DDI_BIND_PRESENT|D3D10_DDI_BIND_RENDER_TARGET)) ||
           ((a.BindFlags&D3D10_DDI_BIND_RENDER_TARGET) && !(a.BindFlags&D3D10_DDI_BIND_PRESENT) &&
            !(a.MiscFlags&D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE)) ||
           (a.MiscFlags & D3D10_DDI_RESOURCE_AUTO_GEN_MIP_MAP) ||
           (a.pInitialDataUP && (!a.pInitialDataUP->pSysMem || a.pInitialDataUP->SysMemPitch<w ||
                               a.pPrimaryDesc)))return false;
        out={resourceMagic,w,h,videoPitch(w,h),103,0,paddedImage,0,0};
        if(a.pPrimaryDesc){
            if(!a.BindFlags || a.pPrimaryDesc->VidPnSourceId)return false;
            out.flags=primaryImage;
            out.refreshN=a.pPrimaryDesc->ModeDesc.RefreshRate.Numerator;
            out.refreshD=a.pPrimaryDesc->ModeDesc.RefreshRate.Denominator;
        }
        return allowed(out);
    }
    if (a.ResourceDimension == D3D10DDIRESOURCE_BUFFER) {
        if (a.MipLevels != 1 || a.Format != DXGI_FORMAT_UNKNOWN || a.pPrimaryDesc || h != 1 ||
            w > 16 * 1024 * 1024 || a.MiscFlags || (a.pInitialDataUP && !a.pInitialDataUP->pSysMem))
            return false;
        if (a.Usage == D3D10_DDI_USAGE_STAGING) {
            // Byte-addressed CPU access only. No IA, CB or SRV binding.
            if (a.BindFlags || !a.MapFlags ||
                (a.MapFlags & ~U(D3D10_DDI_CPU_ACCESS_READ | D3D10_DDI_CPU_ACCESS_WRITE)))
                return false;
        } else if (a.Usage > D3D10_DDI_USAGE_DYNAMIC ||
                   (a.Usage == D3D10_DDI_USAGE_IMMUTABLE && !a.pInitialDataUP) ||
                   a.MapFlags != (a.Usage == D3D10_DDI_USAGE_DYNAMIC ?
                                      U(D3D10_DDI_CPU_ACCESS_WRITE) : 0u) ||
                   !(a.BindFlags & 15) || (a.BindFlags & ~15u) ||
                   ((a.BindFlags & 4) && ((w & 15) || a.BindFlags != 4)))
            return false;
        out = {resourceMagic, w, 1, (w + 63) & ~63u, 0, 0, bufferData, 0, 0};
    } else {
        // Displayable is an allocation property, not proof of a VidPn source.
        // A one-level resource has no lower mips to generate.
        // R8 is a single-level shader input or staging resource. No RTV,
        // primary scan, shared alias or mip-chain layout is advertised.
        // Sampled images and matching staging buffers only. Never promise
        // sRGB stores, compressed targets, display sharing or autogeneration.
        if (sampledColor(a.Format) && (a.pPrimaryDesc || a.MiscFlags ||
            (a.Usage!=D3D10_DDI_USAGE_STAGING && a.BindFlags!=D3D10_DDI_BIND_SHADER_RESOURCE)))
            return false;
        const bool red = a.Format == DXGI_FORMAT_R8_UNORM;
        if (red && (a.pPrimaryDesc || a.MipLevels != 1 || a.MiscFlags ||
                    (a.BindFlags & ~U(D3D10_DDI_BIND_SHADER_RESOURCE))))
            return false;
        const bool alpha = a.Format == DXGI_FORMAT_A8_UNORM;
        if (alpha && (a.pPrimaryDesc || a.MipLevels != 1 ||
                      (a.MiscFlags & ~U(D3D10_DDI_RESOURCE_MISC_SHARED))))
            return false;
        const bool immutable = a.Usage == D3D10_DDI_USAGE_IMMUTABLE;
        const bool staging = a.Usage == D3D10_DDI_USAGE_STAGING;
        if (staging && (a.BindFlags || a.MiscFlags || a.pPrimaryDesc || !a.MapFlags ||
                        (a.MapFlags & ~U(D3D10_DDI_CPU_ACCESS_READ | D3D10_DDI_CPU_ACCESS_WRITE))))
            return false;
        if ((!staging && ((a.Usage != D3D10_DDI_USAGE_DEFAULT && !immutable) || a.MapFlags)) ||
            (immutable && (!a.pInitialDataUP || a.BindFlags != D3D10_DDI_BIND_SHADER_RESOURCE ||
                           a.MiscFlags || a.pPrimaryDesc)) ||
            (a.pInitialDataUP &&
             (!a.pInitialDataUP->pSysMem || a.pInitialDataUP->SysMemPitch < Fence(w) * texelBytes(a.Format) ||
              a.pPrimaryDesc)) ||
            ((a.MiscFlags & D3D10_DDI_RESOURCE_AUTO_GEN_MIP_MAP) && (a.BindFlags & 40) != 40) ||
            a.ResourceDimension != D3D10DDIRESOURCE_TEXTURE2D ||
            (!linearSurface(a.Format) && !sampledColor(a.Format)) || w > 8192 || h > 8192 ||
            (a.BindFlags & ~0xa8u))
            return false;
        out = {resourceMagic, w, h, linearPitch(w, a.Format), U(a.Format), 0,
               red || alpha || w % 16 ? paddedImage : 0, 0, 0};
        if (a.MipLevels > 1) {
            if (a.pPrimaryDesc || a.MiscFlags ||
                (!staging && a.BindFlags != D3D10_DDI_BIND_SHADER_RESOURCE) ||
                !((w | h) >> (a.MipLevels - 1)))
                return false;
            out.flags = mipImage;
            out.stride = a.MipLevels;
            out.pitch = mipPitch(w);
            for (U i = 0; i < a.MipLevels; ++i) {
                const auto &mi = a.pMipInfoList[i];
                if (mi.TexelWidth != minify(w, i) || mi.TexelHeight != minify(h, i) ||
                    mi.TexelDepth != 1)
                    return false;
                if (a.pInitialDataUP) {
                    const auto &up = a.pInitialDataUP[i];
                    if (!up.pSysMem || up.SysMemPitch < mi.TexelWidth * 4 ||
                        Fence(up.SysMemPitch) * (mi.TexelHeight - 1) + mi.TexelWidth * 4 > ~U(0))
                        return false;
                }
            }
        }
        if (a.pPrimaryDesc) {
            auto &desc = *a.pPrimaryDesc;
            // DXGI also describes window-sized swap-chain buffers as primaries.
            // Preserve the primary allocation and the logical width. Only the
            // scanout paths decide if the surface can drive the whole panel.
            if (!(a.BindFlags & D3D10_DDI_BIND_PRESENT) || desc.VidPnSourceId ||
                (out.flags && out.flags != paddedImage) || (out.format != 87 && out.format != 28))
                return false;
            out.flags = primaryImage;
            out.refreshN = desc.ModeDesc.RefreshRate.Numerator;
            out.refreshD = desc.ModeDesc.RefreshRate.Denominator;
        }
        if((a.BindFlags&D3D10_DDI_BIND_RENDER_TARGET) && !a.MapFlags && !a.pInitialDataUP &&
           a.MipLevels==1 && a.Usage==D3D10_DDI_USAGE_DEFAULT &&
           (out.flags==primaryImage || ((!out.flags || out.flags==paddedImage) && ((a.BindFlags&D3D10_DDI_BIND_PRESENT) || (w==1440 && h==3200) ||
             (w==3200 && h==1440) ||
             (!a.MiscFlags && w>=256 && h>=128 &&
              !(a.BindFlags & ~(D3D10_DDI_BIND_RENDER_TARGET|D3D10_DDI_BIND_SHADER_RESOURCE))))))){
            out.stride=1;
            if(!renderOnly(out))out.stride=0;
        }
    }
    return allowed(out);
}
void init(Texture &t, const Header &a, U id, HANDLE runtime) {
    if (a.flags == bufferData)
        t = {id, 0, 0, DXGI_FORMAT_UNKNOWN, false, a.w, runtime, a.pitch};
    else
        t = {id, a.w, a.h, DXGI_FORMAT(a.format), false, 0, runtime, a.pitch};
    t.ubwc266 = renderOnly(a);
    t.levels = levelCount(a);
}
void APIENTRY create(H h, const D3D11DDIARG_CREATERESOURCE *a, D3D10DDI_HRESOURCE out,
                     D3D10DDI_HRTRESOURCE rt) {
    auto &dev = device(h);
    auto t = static_cast<Texture *>(out.pDrvPrivate);
    if (!t)
        return fail(dev);
    *t = {};
    Header info{};
    if (!dev.allocate || !dev.deallocate || !dev.runtime || !a || !rt.handle ||
        !describe(*a, info)) {
        if (a && dev.pipeline && dev.pipeline->resourceInfo) {
            U flags = U(!!a->pPrimaryDesc) | U(!!a->pInitialDataUP) << 1 |
                      U(!a->pMipInfoList) << 2 | U(!rt.handle) << 3 |
                      U(!dev.allocate || !dev.deallocate || !dev.runtime) << 4 |
                      U(!!a->SampleDesc.Quality) << 5;
            dev.pipeline->resourceInfo(dev.pipeline->owner, *a, flags);
        }
        return fail(dev);
    }
    Header payload = info;
    D3DDDI_ALLOCATIONINFO2 item{};
    item.pPrivateDriverData = &payload;
    item.PrivateDriverDataSize = sizeof payload;
    item.Flags.Primary = info.flags == primaryImage;
    D3DDDICB_ALLOCATE call{};
    call.hResource = rt.handle;
    call.NumAllocations = 1;
    call.pAllocationInfo2 = &item;
    call.pPrivateDriverData = &info;
    call.PrivateDriverDataSize = sizeof info;
    HRESULT hr = dev.allocate(dev.runtime, &call);
    if (FAILED(hr))
        return fail(dev, hr);
    if (!item.hAllocation || !sameHeader(info, payload)) {
        D3DDDICB_DEALLOCATE undo{};
        undo.hResource = rt.handle;
        hr = dev.deallocate(dev.runtime, &undo);
        return fail(dev, FAILED(hr) ? hr : E_FAIL);
    }
    init(*t, info, item.hAllocation, rt.handle);
    t->owner = dev.runtime;
    t->presentable = (a->BindFlags & D3D10_DDI_BIND_PRESENT) != 0 ||
        (a->Format == DXGI_FORMAT_NV12 &&
         (a->MiscFlags & D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE));
    t->shared = (a->MiscFlags & D3D10_DDI_RESOURCE_MISC_SHARED) != 0 || a->pPrimaryDesc;
    t->usage = a->Usage;
    t->mapAccess = a->MapFlags;
    t->privateIA = info.flags == bufferData && t->usage == D3D10_DDI_USAGE_DYNAMIC &&
                   !t->presentable && !t->shared && a->BindFlags && !(a->BindFlags & ~3u);
    auto up = a->pInitialDataUP;
    // A synchronized Lock can access a private staging allocation before
    // its first GPU use. Keep its handle pending through maps and unmaps.
    // drain() acquires residency and a paging fence before any DMA.
    auto p = dev.pipeline;
    const bool staging = a->Usage == D3D10_DDI_USAGE_STAGING;
    const bool buffer = info.flags == bufferData && a->Usage == D3D10_DDI_USAGE_DEFAULT;
    if (p && (staging || buffer) && !up && !t->shared && !t->presentable && p->pendingCount < 64) {
        if (staging)
            ++p->stagingDeferred;
        p->pending[p->pendingCount++] = t->allocation;
        p->delayed++;
        hr = S_OK;
    } else
        hr = makeResident(dev, t->allocation, up != nullptr);
    if (SUCCEEDED(hr) && up)
        hr = t->levels > 1 ? uploadChain(dev, *t, up)
             : t->bytes
                 ? upload(dev, *t, up->pSysMem, 0, t->bytes)
                 : uploadRows(dev, *t, up->pSysMem, up->SysMemPitch, 0, 0, t->width, t->height, 0, true);
    if (FAILED(hr)) {
        if (!t->mapped) {
            D3DDDICB_DEALLOCATE undo{};
            undo.hResource = t->runtime;
            HRESULT rc = dev.deallocate(dev.runtime, &undo);
            if (FAILED(rc))
                hr = rc;
            else
                *t = {};
        }
        return fail(dev, hr);
    }
    t->readOnly = a->Usage == D3D10_DDI_USAGE_IMMUTABLE;
    // At most three messages per DDI device. Include the first successful
    // geometry rather than forcing a screen capture or an extra resource map.
    U kind = !t->bytes && t->usage == D3D10_DDI_USAGE_STAGING ? 1 : t->levels > 1 ? 2 :
             t->format == DXGI_FORMAT_R8G8B8A8_UNORM ? 4 : 0;
    if (kind && !(dev.reportedImages & kind) && dev.pipeline && dev.pipeline->resourceInfo) {
        dev.reportedImages |= kind;
        U tag = ((kind == 4 ? 3u : kind) << 30) | ((t->height - 1) << 13) | (t->width - 1);
        dev.pipeline->resourceInfo(dev.pipeline->owner, *a, tag);
    }
}
void APIENTRY open(H h, const D3D10DDIARG_OPENRESOURCE *a, D3D10DDI_HRESOURCE out,
                   D3D10DDI_HRTRESOURCE rt) {
    auto &dev = device(h);
    auto t = static_cast<Texture *>(out.pDrvPrivate);
    if (!t)
        return fail(dev);
    *t = {};
    if (!a || !rt.handle || !dev.deallocate || !dev.runtime || a->NumAllocations != 1 ||
        !a->pOpenAllocationInfo2 || !a->pPrivateDriverData ||
        a->PrivateDriverDataSize != sizeof(Header))
        return fail(dev);
    auto &item = a->pOpenAllocationInfo2[0];
    if (!item.hAllocation || !item.pPrivateDriverData ||
        item.PrivateDriverDataSize != sizeof(Header))
        return fail(dev);
    Header group{}, single{};
    __builtin_memcpy(&group, a->pPrivateDriverData, sizeof group);
    __builtin_memcpy(&single, item.pPrivateDriverData, sizeof single);
    if (!sameHeader(group, single) || !allowed(single))
        return fail(dev);
    HRESULT hr = makeResident(dev, item.hAllocation, false);
    if (FAILED(hr))
        return fail(dev, hr);
    init(*t, group, item.hAllocation, rt.handle);
    t->owner = dev.runtime;
    t->presentable = group.flags == primaryImage;
    t->shared = true;
}
void APIENTRY destroy(H h, D3D10DDI_HRESOURCE in) {
    auto &dev = device(h);
    auto t = static_cast<Texture *>(in.pDrvPrivate);
    if (!t)
        return fail(dev);
    // The runtime owns the private storage and may reclaim it immediately
    // after this callback. Never leave a lock waiting for a later Unmap.
    auto inspect = [&](U kind, U outcome) {
        if (auto p = dev.pipeline; p && p->inspect)
            p->inspect(p->owner, {kind, {t->usage, t->width, t->height, t->bytes, t->levels,
                                         t->mappedSub, t->mapAccess, outcome}});
    };
    if (!t->runtime && !t->allocation && !t->mapped && !t->owner) {
        // Empty private storage after a failed create/open owns no handles.
        inspect(12, 0);
        return;
    }
    if (!t->runtime || !t->allocation || !dev.deallocate || t->owner != dev.runtime)
        return fail(dev);
    if (t->mapped) {
        const auto hr = closeMap(dev, *t, t->mappedSub);
        inspect(11, U(hr));
        if (FAILED(hr))
            return fail(dev, hr);
    }
    // A failed device still owes the runtime its resource releases.
    if (SUCCEEDED(dev.status) && needsDrain(dev.commands, *t))
        drain(dev);
    if (auto p = dev.pipeline) {
        if (p->forgetPending(t->allocation)) {
            ++p->unused;
            if (t->usage == D3D10_DDI_USAGE_STAGING)
                ++p->stagingSkipped;
        }
        if (p->color && p->color->surface == t)
            p->color = nullptr;
        for (auto &stage : p->stages) {
            for (auto &v : stage.constants)
                if (v == t)
                    v = nullptr;
            for (auto &v : stage.images)
                if (v && v->surface == t)
                    v = nullptr;
        }
        for (auto &v : p->vertices)
            if (v.id == t->allocation)
                v = {};
        if (p->index.id == t->allocation)
            p->index = {};
    }
    D3DDDICB_DEALLOCATE call{};
    call.hResource = t->runtime;
    HRESULT hr = dev.deallocate(dev.runtime, &call);
    if (FAILED(hr))
        return fail(dev, hr);
    *t = {};
}
} // namespace
void registerResources(D3D11DDI_DEVICEFUNCS &f) {
    registerUploads(f);
    f.pfnCalcPrivateResourceSize = [](H, const D3D11DDIARG_CREATERESOURCE *) {
        return sizeof(Texture);
    };
    f.pfnCalcPrivateOpenedResourceSize = [](H, const D3D10DDIARG_OPENRESOURCE *) {
        return sizeof(Texture);
    };
    f.pfnCreateResource = create;
    f.pfnOpenResource = open;
    f.pfnDestroyResource = destroy;
}
} // namespace zorn::desktop
