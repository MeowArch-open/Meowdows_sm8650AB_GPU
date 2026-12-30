#include "client.h"
#include "../../gpu266/crop.h"
#ifdef small
#undef small
#endif
#include "../../gpu266/modes266.h"
#include "plane_order.h"
namespace zorn::desktop {
namespace {
using H = D3D10DDI_HDEVICE;
using A = D3D10DDI_HADAPTER;
struct Event {
    Client *owner;
    Fence serial;
    bool issued;
};
Client &client(H h) {
    return *static_cast<Client *>(h.pDrvPrivate);
}
HRESULT message(Client &c, Control &a, UINT size = sizeof(Control)) {
    if (!c.s.context || !c.escape)
        return E_FAIL;
    D3DDDICB_ESCAPE cb{};
    cb.hDevice = c.s.runtime;
    cb.hContext = c.s.context;
    cb.pPrivateDriverData = &a;
    cb.PrivateDriverDataSize = size;
    return c.escape(c.adapter, &cb);
}
// A map notification is statistical only. Drop a rejected report rather
// than duplicating it on a retry. A crash can leave <64 records per device.
void sendMaps(Client &c) {
    auto &r = c.maps;
    if (!r.header.done)
        return;
    r.header.signature = controlVersion;
    r.header.action = Action::Maps;
    message(c, r.header, sizeof r);
    r = {};
}
// One escape per 64 small buffer updates instead of one per constant buffer.
// Drain tails before device release, errors or a texture report. No DDI
// resource, GPU command or unlock is delayed by batching diagnostics.
void sendRepeats279(Client &c) {
    if (!c.repeatCount279) return;
    Control r{controlVersion, Action::Repeated279, U(c.repeatWords279) * 4u};
    r.module.id = profile279;
    r.done = c.repeatCount279;
    c.repeatCount279 = c.repeatWords279 = 0;
    message(c, r);
}
void sendBuffers(Client &c) {
    if (!c.pendingUploads)
        return;
    Control r{controlVersion, Action::BufferUploads, c.pendingBytes};
    r.done = c.pendingUploads;
    c.pendingBytes = c.pendingUploads = 0;
    message(c, r);
}
#if defined(ZORN_NO_OS_UNWIND)
// The freestanding kernel/UMD bridge test does not link a user-mode OS.
void origin(Client &, U) {}
#else
extern "C" NTSYSAPI PIMAGE_NT_HEADERS NTAPI RtlImageNtHeader(PVOID);
// At most one sample per category per loaded UMD. Do not save stack bytes,
// return addresses, paths or handles. No loader calls to resolve symbols.
void origin(Client &c, U category) {
    static volatile LONG seen;
    LONG bit = LONG(1u << category);
    if (_InterlockedOr(&seen, bit) & bit)
        return;
    void *trace[36]{};
    auto count = RtlCaptureStackBackTrace(1, 36, trace, nullptr);
    Origin info{{controlVersion, Action::Origin}, category};
    for (U i = 0; i < count && info.count < 24; ++i) {
        void *base = nullptr;
        if (!RtlPcToFileHeader(trace[i], &base) || !base)
            continue;
        auto nt = RtlImageNtHeader(base);
        auto offset = ULONG_PTR(trace[i]) - ULONG_PTR(base);
        if (!nt || offset >= nt->OptionalHeader.SizeOfImage)
            continue;
        info.frames[info.count++] = {nt->FileHeader.TimeDateStamp,
                                     nt->OptionalHeader.SizeOfImage, U(offset)};
    }
    if (info.count)
        message(c, info.header, sizeof info);
}
#endif
HRESULT publish(void *arg, const Source &s, const U *code, Module &result, ResourceSlots &slots) {
    auto &c = *static_cast<Client *>(arg);
    if (!validSource(s, code))
        return E_INVALIDARG;
    auto &r = c.registration;
    r.header = {controlVersion, Action::Register};
    r.source = s;
    memcpy(r.tokens, code, s.words * 4);
    if (!slots.prepare(r.tokens, r.source.words) || !validSource(r.source,r.tokens))
        return E_INVALIDARG;
    HRESULT hr = message(c, r.header, UINT(sizeof(r.header) + sizeof(s) + 4 * r.source.words));
    if (FAILED(hr))
        return hr;
    if (!r.header.module.id) {
        if (!r.header.serial)
            return E_FAIL;
        r.header.action = Action::Compiled;
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 3000) {
            Sleep(1);
            hr = message(c, r.header);
            if (FAILED(hr))
                return hr;
            if (r.header.module.id)
                break;
        }
        if (!r.header.module.id) {
            r.header.action = Action::Abandon;
            message(c, r.header);
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
    }
    result = r.header.module;
    return S_OK;
}
void forget(void *arg, U id) {
    auto &c = *static_cast<Client *>(arg);
    if (!drain(c.s))
        return;
    Control a{controlVersion, Action::Forget};
    a.module.id = id;
    auto hr = message(c, a);
    if (FAILED(hr))
        fail(c.s, hr);
}
void getEvent(H h, D3D10DDI_HQUERY q, void *data, U bytes, U flags) {
    auto &c = client(h);
    auto e = static_cast<Event *>(q.pDrvPrivate);
    if (!e || e->owner != &c || !e->issued || (data ? bytes != sizeof(BOOL) : bytes != 0) ||
        flags & ~1u)
        return fail(c.s);
    Control a{controlVersion, Action::Poll, e->serial};
    auto hr = message(c, a);
    if (FAILED(hr))
        return fail(c.s, hr);
    if (!a.done) {
        c.s.error(c.s.core, DXGI_DDI_ERR_WASSTILLDRAWING);
        return;
    }
    if (data)
        *static_cast<BOOL *>(data) = TRUE;
}
// The first handle is the sole writer. For private resources an
// unrelated read-after-write notification cannot depend on this list.
// Already-submitted writers keep their ring order and normal cache flush.
void APIENTRY readHazard(H h, D3D10DDI_HRESOURCE r) {
    auto &s = client(h).s;
    auto t = static_cast<Texture *>(r.pDrvPrivate);
    if (!t || t->owner != s.runtime || !t->allocation || t->shared || t->presentable ||
        !s.commands.list.resources || s.commands.handles[0] == t->allocation)
        drain(s);
}
void endEvent(H h, D3D10DDI_HQUERY q) {
    auto &c = client(h);
    auto e = static_cast<Event *>(q.pDrvPrivate);
    if (!e || e->owner != &c)
        return fail(c.s);
    if (!drain(c.s))
        return;
    Control a{controlVersion, Action::Snapshot};
    auto hr = message(c, a);
    if (FAILED(hr))
        return fail(c.s, hr);
    e->serial = a.serial;
    e->issued = true;
}
// Always install a correctly typed failure path for unsupported DDI calls.
template <class T> void unsupported(T) {}
void unsupported(H h) {
    if (h.pDrvPrivate)
        fail(client(h).s, E_NOTIMPL);
}
template <U ordinal, class R, class T, class... Args> void slot(R(APIENTRY *&f)(T, Args...)) {
    f = [](T x, Args...) -> R {
        if constexpr (__is_same(T, H))
            if (x.pDrvPrivate)
                client(x).s.site = 0x80000000u | ordinal;
        unsupported(x);
        if constexpr (__is_same(R, HRESULT))
            return E_NOTIMPL;
        else if constexpr (!__is_same(R, void))
            return R{};
    };
}
// Hand-written callbacks must retain the slot number just like the default table.
template <U ordinal> void unsupportedAt(H h) {
    if (h.pDrvPrivate)
        client(h).s.site = 0x80000000u | ordinal;
    unsupported(h);
}
template <U ordinal> void unbind(H h, D3D10DDI_HSHADER v) {
    if (v.pDrvPrivate)
        unsupportedAt<ordinal>(h);
}
template <U ordinal, class T> void reset(H h, U, U n, const T *p) {
    for (U i = 0; p && i < n; i++)
        if (p[i].pDrvPrivate)
            return unsupportedAt<ordinal>(h);
}
void functions(D3D11DDI_DEVICEFUNCS &f) {
#define ZORN_DDI(index,field) slot<index>(field)
#include <slots.inc>
#undef ZORN_DDI
    registerDraws(f);
    registerResources(f);
    registerTransfers(f);
    registerUploads(f);
    f.pfnDestroyDevice = [](H h) {
        auto &s = client(h).s;
        const auto &p = client(h).p;
        if (p.stagingDeferred)
            origin(client(h), 3);
        if (p.inspect && (p.delayed || p.mapNoWait))
            p.inspect(p.owner, {14, {p.delayed, p.unused, p.gpuRequests, p.gpuObjects, p.cpuObjects,
                                    p.stagingDeferred, p.stagingSkipped, p.stagingRetry,
                                    p.mapNoWait, p.mapBusy, U(p.mapBusy != 0), p.mapBusyDxgi,
                                    p.mapBusyDdi, p.mapBusyDynamic}});
        sendRepeats279(client(h));
        sendBuffers(client(h));
        sendMaps(client(h));
        HRESULT hr = destroyStream(s);
        if (FAILED(hr) && s.context && !s.writers && !s.stagingMaps) {
            fail(s, hr);
            destroyStream(s);
        }
    };
    // No DDI function table pointers are retained by the driver.
    f.pfnRelocateDeviceFuncs = [](H, D3D11DDI_DEVICEFUNCS *) {};
    f.pfnCheckFormatSupport = [](H, DXGI_FORMAT fmt, U *out) {
        if (fmt == DXGI_FORMAT_R8_UNORM || wd::srgb(fmt)) {
            *out = D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;
            return;
        }
        *out = linearSurface(fmt)
                   ? D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |
                         D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET | D3D10_DDI_FORMAT_SUPPORT_BLENDABLE
                   : 0;
    };
    f.pfnCheckMultisampleQualityLevels = [](H h, DXGI_FORMAT fmt, U n, U *out) {
        *out = (linearSurface(fmt) || wd::sampledColor(fmt) || (fmt==DXGI_FORMAT_NV12 && client(h).overlay)) && n == 1;
    };
    f.pfnCheckCounterInfo = [](H, D3D10DDI_COUNTER_INFO *p) { *p = {}; };
    f.pfnCalcPrivateQuerySize = [](H, const D3D10DDIARG_CREATEQUERY *) { return sizeof(Event); };
    f.pfnCreateQuery = [](H h, const D3D10DDIARG_CREATEQUERY *d, D3D10DDI_HQUERY q,
                          D3D10DDI_HRTQUERY) {
        if (!q.pDrvPrivate || !d || d->Query != D3D10DDI_QUERY_EVENT || d->MiscFlags)
            return unsupportedAt<94>(h);
        *static_cast<Event *>(q.pDrvPrivate) = {&client(h)};
    };
    f.pfnDestroyQuery = [](H, D3D10DDI_HQUERY q) {
        if (q.pDrvPrivate)
            *static_cast<Event *>(q.pDrvPrivate) = {};
    };
    f.pfnQueryEnd = endEvent;
    f.pfnQueryGetData = getEvent;
    f.pfnSetPredication = [](H h, D3D10DDI_HQUERY q, BOOL) {
        if (q.pDrvPrivate)
            unsupportedAt<47>(h);
    };
    f.pfnCalcPrivateDepthStencilStateSize = [](H, const D3D10_DDI_DEPTH_STENCIL_DESC *) {
        return sizeof(BOOL);
    };
    f.pfnCreateDepthStencilState = [](H h, const D3D10_DDI_DEPTH_STENCIL_DESC *d,
                                      D3D10DDI_HDEPTHSTENCILSTATE a,
                                      D3D10DDI_HRTDEPTHSTENCILSTATE) {
        if (!d || !a.pDrvPrivate)
            return fail(client(h).s);
        *static_cast<BOOL *>(a.pDrvPrivate) = d->StencilEnable || d->DepthEnable;
    };
    f.pfnSetDepthStencilState = [](H, D3D10DDI_HDEPTHSTENCILSTATE, UINT) {};
    f.pfnDestroyDepthStencilState = [](H, D3D10DDI_HDEPTHSTENCILSTATE) {};
    // A depth-stencil attachment is rejected by SetRenderTargets. State alone
    // cannot affect rendering without a bound depth-stencil surface.
    f.pfnGsSetShader = unbind<23>;
    f.pfnHsSetShader = unbind<108>;
    f.pfnDsSetShader = unbind<112>;
    f.pfnCsSetShader = unbind<133>;
    f.pfnSoSetTargets = [](H h, U n, U, const D3D10DDI_HRESOURCE *r, const U *) {
        reset<41>(h, 0, n, r);
    };
    f.pfnCsSetUnorderedAccessViews = [](H h, U start, U n, const D3D11DDI_HUNORDEREDACCESSVIEW *v,
                                        const U *) { reset<142>(h, start, n, v); };
    f.pfnShaderResourceViewReadAfterWriteHazard = [](H h, D3D10DDI_HSHADERRESOURCEVIEW,
                                                     D3D10DDI_HRESOURCE r) { readHazard(h, r); };
    f.pfnResourceReadAfterWriteHazard = readHazard;
    f.pfnSetResourceMinLOD = [](H h, D3D10DDI_HRESOURCE, float lod) {
        if (lod > 0)
            unsupportedAt<145>(h);
    };
}
Texture *resource(Client *c, DXGI_DDI_HRESOURCE resource) {
    auto r = reinterpret_cast<Texture *>(resource);
    return c && r && r->owner == c->s.runtime && r->allocation ? r : nullptr;
}
#include "dxgi.inc"
void presentation(DXGI1_1_DDI_BASE_FUNCTIONS &f) {
    DXGI1_3_DDI_BASE_FUNCTIONS x{};
    registerPresentation(x);
    f.pfnPresent = x.pfnPresent;
    f.pfnRotateResourceIdentities = x.pfnRotateResourceIdentities;
    f.pfnResolveSharedResource = x.pfnResolveSharedResource;
    f.pfnGetGammaCaps = [](DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *r) -> HRESULT {
        return dxResult<DxSlot::Gamma>(r, [&]() -> HRESULT {
            if (!r || !r->pGammaCapabilities)
                return E_INVALIDARG;
            // No programmable LUT. GetGammaCaps treats any failure as a fatal
            // driver error on this runtime, then clears exactly this structure.
            *r->pGammaCapabilities = {};
            return S_OK;
        }());
    };
    f.pfnSetDisplayMode = [](DXGI_DDI_ARG_SETDISPLAYMODE *r) -> HRESULT {
        return dxResult<DxSlot::Mode>(r, [&]() -> HRESULT {
            auto c = r ? reinterpret_cast<Client *>(r->hDevice) : nullptr;
            auto t = c ? resource(c, r->hResource) : nullptr;
            if (!t || !t->presentable || r->SubResourceIndex || !c->mode)
                return E_INVALIDARG;
            if (!drain(c->s))
                return c->s.status;
            D3DDDICB_SETDISPLAYMODE m{t->allocation};
            return c->mode(c->s.runtime, &m);
        }());
    };
    f.pfnSetResourcePriority = [](DXGI_DDI_ARG_SETRESOURCEPRIORITY *r) -> HRESULT {
        return dxResult<DxSlot::Priority>(r, [&]() -> HRESULT {
            auto c = r ? reinterpret_cast<Client *>(r->hDevice) : nullptr;
            auto t = c ? resource(c, r->hResource) : nullptr;
            if (!t || !c->priority)
                return E_INVALIDARG;
            D3DDDICB_SETPRIORITY a{nullptr, 1, &t->allocation, &r->Priority};
            return c->priority(c->s.runtime, &a);
        }());
    };
    f.pfnQueryResourceResidency = [](DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *r) -> HRESULT {
        return dxResult<DxSlot::Residency>(r, [&]() -> HRESULT {
            auto c = r ? reinterpret_cast<Client *>(r->hDevice) : nullptr;
            if (!c || !c->residency || !r->pResources || !r->pStatus || !r->Resources)
                return E_INVALIDARG;
            for (SIZE_T i = 0; i < r->Resources; i++) {
                auto t = resource(c, r->pResources[i]);
                if (!t)
                    return E_INVALIDARG;
                D3DDDI_RESIDENCYSTATUS status{};
                D3DDDICB_QUERYRESIDENCY a{nullptr, 1, &t->allocation, &status};
                HRESULT hr = c->residency(c->s.runtime, &a);
                if (FAILED(hr))
                    return hr;
                if (U(status) < 1 || U(status) > 3)
                    return E_FAIL;
                r->pStatus[i] = DXGI_DDI_RESIDENCY(status);
            }
            return S_OK;
        }());
    };
    f.pfnBlt = [](DXGI_DDI_ARG_BLT *r) -> HRESULT {
        return dxResult<DxSlot::Blt>(r, [&]() -> HRESULT {
            auto src = r ? resource(reinterpret_cast<Client *>(r->hDevice), r->hSrcResource) : nullptr;
            return src ? blit(*r, *src, 0, 0, src->width, src->height) : E_INVALIDARG;
        }());
    };

}
#include "modern.inc"
SIZE_T privateSize(A a, const D3D10DDIARG_CALCPRIVATEDEVICESIZE *d) {
    return a.pDrvPrivate && d && supported(d->Interface) ? sizeof(Client) : 0;
}
HRESULT create(A a, D3D10DDIARG_CREATEDEVICE *d) {
    if (!a.pDrvPrivate || !d || !supported(d->Interface) ||
        !d->hRTDevice.handle || !d->hDrvDevice.pDrvPrivate || !d->pKTCallbacks ||
        !d->p11DeviceFuncs || !d->DXGIBaseDDI.pDXGIDDIBaseFunctions2 ||
        !d->DXGIBaseDDI.pDXGIBaseCallbacks || !d->p11UMCallbacks ||
        !d->p11UMCallbacks->pfnSetErrorCb || !d->pKTCallbacks->pfnEscapeCb)
        return E_INVALIDARG;
    if (D3D11DDI_EXTRACT_3DPIPELINELEVEL_FROM_FLAGS(d->Flags) != D3D11DDI_3DPIPELINELEVEL_10_0)
        return DXGI_ERROR_UNSUPPORTED;
    auto &c = *static_cast<Client *>(d->hDrvDevice.pDrvPrivate);
    memset(&c, 0, sizeof(c));
    auto &cb = *d->pKTCallbacks;
    c.s.runtime = d->hRTDevice.handle;
    c.s.stats = [](Immediate &s, U hr, U detail, U category) {
        if (!s.context)
            return;
        auto &c = reinterpret_cast<Client &>(s);
        if (!hr && (!category || (category >= 4 && category <= 7))) {
            auto &r = c.maps;
            ++r.modes[category ? category - 3 : 0];
            r.header.serial += detail;
            if (++r.header.done == 64)
                sendMaps(c);
            return;
        }
        if (!hr && category == 1) {
            c.pendingBytes += detail;
            if (++c.pendingUploads == 64 || detail >= 65536)
                sendBuffers(c);
            return;
        }
        sendBuffers(c);
        if (hr)
            sendMaps(c);
        else if (detail >= 256 * 1024)
            origin(c, 7 + ((category >> 8) & 3));
        // publish() has already unlocked the actual resource. Only combine
        // the counters. Never retain source addresses or delay a GPU command.
        if (!hr && (category & 255u) == 2 && repeat279(category >> 8, detail)) {
            if (detail / 4 != c.repeatWords279) sendRepeats279(c);
            c.repeatWords279 = detail / 4;
            if (++c.repeatCount279 == maxReports279) sendRepeats279(c);
            return;
        }
        sendRepeats279(c);
        Control a{controlVersion, hr ? Action::ClientError : Action::Upload};
        a.module.id = hr ? 0 : category >> 8;
        a.done = hr ? hr : category & 255u;
        a.serial = detail;
        message(reinterpret_cast<Client &>(s), a);
    };
    c.s.core = d->hRTCoreLayer;
    c.s.error = d->p11UMCallbacks->pfnSetErrorCb;
    c.adapter = a.pDrvPrivate;
    c.escape = cb.pfnEscapeCb;
    c.mode = cb.pfnSetDisplayModeCb;
    c.priority = cb.pfnSetPriorityCb;
    c.residency = cb.pfnQueryResidencyCb;
    c.s.pipeline = &c.p;
    c.s.width = 1440;
    c.s.height = 3200;
    c.p.owner = &c;
    c.p.resourceInfo = [](void *owner, const D3D11DDIARG_CREATERESOURCE &a, U flags) {
        ResourceInfo x{{controlVersion, Action::ResourceInfo},
                       U(a.ResourceDimension), U(a.Format), a.Usage, a.BindFlags, a.MapFlags,
                       a.MiscFlags, a.SampleDesc.Count, a.ByteStride, a.MipLevels, a.ArraySize, flags};
        auto &c = *static_cast<Client *>(owner);
        message(c, x.header, sizeof x);
        if ((flags >> 30) == 1)
            origin(c, 0);
        if (!(flags >> 30)) {
            auto m = a.pMipInfoList;
            if (c.p.inspect)
                c.p.inspect(owner, {15, {m ? m->TexelWidth : 0, m ? m->TexelHeight : 0,
                                         U(a.Format), a.BindFlags, a.MiscFlags, flags}});
        }
    };
    c.p.samplerInfo = [](void *owner, U detail) {
        Control info{controlVersion, Action::SamplerInfo, detail};
        message(*static_cast<Client *>(owner), info);
    };
    c.p.inspect = [](void *owner, const Inspection &v) {
        auto &c = *static_cast<Client *>(owner);
        U bit = 1u << v.kind;
        if (v.kind != 18 && (c.p.seen & bit))
            return;
        c.p.seen |= bit;
        if (v.kind == 16)
            return origin(c, 6);
        Observation item{{controlVersion, Action::Inspect}, v};
        message(c, item.header, sizeof item);
        if (v.kind == 11)
            origin(c, 4);
        if (v.kind == 13 || v.kind == 15)
            origin(c, v.kind == 13 ? 1 : 2);
    };
    c.p.compile = publish;
    c.p.release = forget;
    c.p.system = &c.scratch;
    c.p.samples = ~0u;
    for (float &v : c.p.factor)
        v = 1;
    HRESULT hr = createStream(c.s, cb, *d->DXGIBaseDDI.pDXGIBaseCallbacks);
    if (FAILED(hr))
        return hr;
    // Sample a repeated initialization, not the initial startup path.
    static volatile LONG opened;
    if (_InterlockedIncrement(&opened) == 16)
        origin(c, 5);
    if (d->Interface == D3DWDDM1_3_DDI_INTERFACE_VERSION) {
        c.overlay = d->DXGIBaseDDI.pDXGIBaseCallbacks->pfnPresentMultiplaneOverlayCb;
        c.offer = cb.pfnOfferAllocationsCb;
        // The DXGI 1.3 table is independent of the kernel's WDDM 2 paging ABI.
        c.reclaim = cb.pfnReclaimAllocations2Cb;
        functions(c.legacy);
        modern(*d->pWDDM1_3DeviceFuncs, c.legacy);
        present13(*d->DXGIBaseDDI.pDXGIDDIBaseFunctions4);
        observed(c, PlaneEvent::Modern);
        if (c.overlay) observed(c, PlaneEvent::Callback);
    } else {
        functions(*d->p11DeviceFuncs);
        presentation(*d->DXGIBaseDDI.pDXGIDDIBaseFunctions2);
        observed(c, PlaneEvent::Legacy);
    }
    return S_OK;
}
HRESULT versions(A a, UINT32 *n, UINT64 *v) {
    if (!a.pDrvPrivate || !n)
        return E_INVALIDARG;
    UINT32 capacity = v ? *n : 0;
    *n = 2;
    if (!v)
        return S_OK;
    if (capacity < 2)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    v[0] = D3DWDDM1_3_DDI_SUPPORTED;
    v[1] = D3D11_0_DDI_SUPPORTED;
    return S_OK;
}
HRESULT caps(A a, const D3D10_2DDIARG_GETCAPS *d) {
    if (!a.pDrvPrivate || !d || !d->pData)
        return E_INVALIDARG;
    switch (d->Type) {
    case D3DWDDM1_3DDICAPS_MARKER:
    case D3DWDDM1_3DDICAPS_D3D11_OPTIONS1:
    case D3D11_1DDICAPS_D3D11_OPTIONS:
    case D3D11_1DDICAPS_ARCHITECTURE_INFO:
    case D3D11_1DDICAPS_SHADER_MIN_PRECISION_SUPPORT: {
        auto bytes = d->Type == D3D11_1DDICAPS_D3D11_OPTIONS ? sizeof(D3D11_1DDI_D3D11_OPTIONS_DATA)
                   : d->Type == D3DWDDM1_3DDICAPS_MARKER || d->Type == D3DWDDM1_3DDICAPS_D3D11_OPTIONS1 ? sizeof(U)
                   : d->Type == D3D11_1DDICAPS_ARCHITECTURE_INFO ? sizeof(D3D11_1DDI_ARCHITECTURE_INFO_DATA)
                   : sizeof(D3D11_DDI_SHADER_MIN_PRECISION_SUPPORT_DATA);
        if (d->DataSize != bytes) return E_INVALIDARG;
        memset(d->pData, 0, bytes);
        return S_OK;
    }
    case D3D11DDICAPS_THREADING:
    case D3D11DDICAPS_SHADER:
    case D3D11DDICAPS_3DPIPELINESUPPORT:
        if (d->DataSize != sizeof(U))
            return E_INVALIDARG;
        *static_cast<U *>(d->pData) =
            d->Type == D3D11DDICAPS_3DPIPELINESUPPORT
                ? D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0)
                : 0;
        return S_OK;
    default:
        return E_NOTIMPL;
    }
}
} // namespace
extern "C" HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *r) {
    if (!r || !r->pAdapterFuncs_2 || !r->hRTAdapter.handle)
        return E_INVALIDARG;
    r->hAdapter.pDrvPrivate = r->hRTAdapter.handle;
    *r->pAdapterFuncs_2 = {privateSize, create,
                           [](A a) -> HRESULT { return a.pDrvPrivate ? S_OK : E_INVALIDARG; },
                           versions, caps};
    return S_OK;
}
} // namespace zorn::desktop
