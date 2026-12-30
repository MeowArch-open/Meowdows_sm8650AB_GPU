// Freestanding QEMU runner. All Linux syscalls are confined to this test TU.
#include "client.h"
#include "test_paging.h"
using namespace zorn;
using namespace zorn::desktop;
static bool io(bool writing, void *data, U size) {
    auto p = static_cast<unsigned char *>(data);
    while (size) {
        register ULONG_PTR result __asm__("x0") = writing;
        register void *buf __asm__("x1") = p;
        register ULONG_PTR n __asm__("x2") = size;
        register ULONG_PTR op __asm__("x8") = writing ? 64 : 63;
        __asm__ volatile("svc #0" : "+r"(result) : "r"(buf), "r"(n), "r"(op) : "memory");
        if (!result || result > size)
            return false;
        size -= U(result);
        p += result;
    }
    return true;
}
template <class T> static bool read(T &v) {
    return io(false, &v, sizeof v);
}
static Source request;
static U words[maxWords];
static Usage reply;
static D3D11DDI_DEVICEFUNCS f;
#ifdef ZORN_BRIDGE
static Client session;
static Pipeline &p = session.p;
static Immediate &s = session.s;
#else
static Pipeline p;
static Immediate s;
#endif
static D3D10DDI_HDEVICE h{&s};
static D3D10DDIARG_SIGNATURE_ENTRY inputs[maxIO], outputs[maxIO];
static Shader vs, ps;
static U created, released, submitted, errors;
static U allocated, freed;
static bool load(Shader &sh) {
    if (!read(request) || request.words > maxWords || !io(false, words, request.words * 4) ||
        !validSource(request, words) || !read(reply))
        return false;
    auto fill = [](const Signature &sig, D3D10DDIARG_SIGNATURE_ENTRY *dst) {
        for (U i = 0; i < sig.count; i++) {
            auto e = sig.entries[i];
            dst[i] = {D3D10_SB_NAME(e.system), e.reg, BYTE(e.mask)};
        }
    };
    fill(request.inputs, inputs);
    fill(request.outputs, outputs);
    D3D10DDIARG_STAGE_IO_SIGNATURES sig{inputs, request.inputs.count, outputs,
                                        request.outputs.count};
    if (f.pfnCalcPrivateShaderSize(h, words, &sig) != sizeof(Shader))
        return false;
    if (request.stage == Stage::Vertex)
        f.pfnCreateVertexShader(h, words, {&sh}, {}, &sig);
    else
        f.pfnCreatePixelShader(h, words, {&sh}, {}, &sig);
    return s.status == S_OK && sh.program.id && sh.stage == request.stage;
}
static HRESULT sendSource(void *, const Source &src, const U *code, Module &result, ResourceSlots &) {
    // Record what actually reached the callback for independent compilation.
    // The returned binding mask is supplied by the host compiler.
    if (!io(true, const_cast<Source *>(&src), sizeof src) ||
        !io(true, const_cast<U *>(code), src.words * 4))
        return E_FAIL;
    result = {++created, reply};
    return S_OK;
}
#define EXPECT(x)                                                                                  \
    do {                                                                                           \
        if (!(x))                                                                                  \
            return __LINE__ % 255 + 1;                                                             \
    } while (0)
#ifdef ZORN_BRIDGE
extern "C" void *startWrite(U);
extern "C" bool endWrite(U);
extern "C" bool allocateCoverage(const void *, U);
extern "C" bool queuePresent(HANDLE, U);
extern "C" bool deliverGraphics(HANDLE, U);
extern "C" HANDLE createGraphics(RuntimeBuffers *);
extern "C" bool destroyGraphics(HANDLE);
#include "test_adapter.inc"
extern "C" void enableService();
extern "C" U systemDraws() {
    s.render = [](HANDLE device, D3DDDICB_RENDER *r) -> HRESULT {
        if (device != HANDLE(1) || r->CommandLength != sizeof(List) ||
            r->NumPatchLocations != r->NumAllocations ||
            !deliverGraphics(r->hContext, r->NumAllocations))
            return E_FAIL;
        return S_OK;
    };
    s.lock = [](HANDLE device, D3DDDICB_LOCK *r) -> HRESULT {
        if (device != s.runtime || !r->Flags.WriteOnly || !r->Flags.LockEntire ||
            r->Flags.IgnoreSync || r->Flags.ReadOnly || r->Flags.IgnoreReadSync ||
            r->Flags.Discard != (r->hAllocation == 5))
            return E_FAIL;
        r->pData = startWrite(r->hAllocation);
        return r->pData ? S_OK : E_FAIL;
    };
    s.unlock = [](HANDLE device, const D3DDDICB_UNLOCK *r) -> HRESULT {
        return device == s.runtime && r->NumAllocations == 1 && endWrite(*r->phAllocations)
                   ? S_OK
                   : E_FAIL;
    };
    s.present = [](HANDLE device, DXGIDDICB_PRESENT *r) -> HRESULT {
        if (r->hDstAllocation == 900 && r->hSrcAllocation == 1 &&
            device == s.runtime && r->hContext == s.context && r->pDXGIContext == &p &&
            !s.commands.list.operations)
            return S_OK;
        if (device != s.runtime || r->hContext != s.context || r->pDXGIContext != &p ||
            r->BroadcastContextCount || r->hDstAllocation || r->PrivateDriverDataSize ||
            s.commands.list.operations || !queuePresent(r->hContext, r->hSrcAllocation))
            return E_FAIL;
        return S_OK;
    };
    constexpr U w = 1440, height = 3200;
#else
static U run() {
    constexpr U w = 64, height = 48;
#endif
#ifndef ZORN_BRIDGE
    s.pipeline = &p;
    p.paging = immediatePaging();
    p.samples = ~0u;
    p.compile = sendSource;
    p.release = [](void *, U) { released++; };
    p.submit = [](void *, const Draw &d) -> HRESULT {
        submitted++;
        return io(true, const_cast<Draw *>(&d), sizeof d) ? S_OK : E_FAIL;
    };
    s.error = [](D3D10DDI_HRTCORELAYER, HRESULT) { errors++; };
#endif
    s.runtime = HANDLE(1);
    s.allocate = [](HANDLE, D3DDDICB_ALLOCATE *a) -> HRESULT {
        if (!a->hResource || a->NumAllocations != 1 || !a->pAllocationInfo2)
            return E_FAIL;
#ifdef ZORN_BRIDGE
        if (allocated == 1 && !allocateCoverage(a->pPrivateDriverData, a->PrivateDriverDataSize))
            return E_FAIL;
#endif
        a->pAllocationInfo2->hAllocation = ++allocated;
        return S_OK;
    };
    s.deallocate = [](HANDLE, const D3DDDICB_DEALLOCATE *d) -> HRESULT {
        if (!d->hResource)
            return E_FAIL;
        freed++;
        return S_OK;
    };
#ifdef ZORN_BRIDGE
    D3DDDI_DEVICECALLBACKS callbacks{};
    DXGI_DDI_BASE_CALLBACKS dxgi{};
    callbacks.pfnRenderCb = s.render;
    auto paged = immediatePaging();
    callbacks.pfnCreatePagingQueueCb = paged.create;
    callbacks.pfnDestroyPagingQueueCb = paged.destroy;
    callbacks.pfnMakeResidentCb = paged.request;
    callbacks.pfnWaitForSynchronizationObjectFromGpuCb = paged.gpu;
    callbacks.pfnWaitForSynchronizationObjectFromCpuCb = paged.cpu;
    callbacks.pfnAllocateCb = s.allocate;
    callbacks.pfnDeallocateCb = s.deallocate;
    callbacks.pfnLockCb = s.lock;
    callbacks.pfnUnlockCb = s.unlock;
    dxgi.pfnPresentCb = s.present;
    callbacks.pfnCreateContextCb = [](HANDLE dev, D3DDDICB_CREATECONTEXT *r) -> HRESULT {
        static U attempt;
        if (dev != s.runtime || r->NodeOrdinal || r->EngineAffinity != 1 || r->Flags.Value)
            return E_FAIL;
        RuntimeBuffers buffers{};
        r->hContext = createGraphics(&buffers);
        r->pCommandBuffer = buffers.commands;
        r->CommandBufferSize = attempt++ ? buffers.bytes : 4;
        r->pAllocationList = buffers.allocations;
        r->AllocationListSize = buffers.entries;
        r->pPatchLocationList = buffers.locations;
        r->PatchLocationListSize = buffers.patches;
        return r->hContext ? S_OK : E_FAIL;
    };
    callbacks.pfnDestroyContextCb = [](HANDLE dev, const D3DDDICB_DESTROYCONTEXT *r) -> HRESULT {
        return dev == s.runtime && destroyGraphics(r->hContext) ? S_OK : E_FAIL;
    };
    if (U err = negotiate(callbacks, dxgi))
        return err;
#else
    registerResources(f);
    registerTransfers(f);
    registerDraws(f);
#endif
    U count;
    EXPECT(read(count));
#ifdef ZORN_BRIDGE
    if (count == 0x31435249) {
        enableService();
        count = 0;
    }
#endif
    bool extended = count == 0x31504d53;
    const bool coverage = count == 0x4b38414d; // synthetic A8 source
    if (extended || coverage)
        count = 0;
    EXPECT(count <= 256);
    if (count) {
        for (U i = 0; i < count; i++) {
            EXPECT(load(vs));
            f.pfnDestroyShader(h, {&vs});
        }
        EXPECT(released == count && !errors);
        return 0;
    }
    EXPECT(load(vs) && load(ps) && created == 2);
    f.pfnPsSetShader(h, {&vs});
    EXPECT(errors == 1 && !p.stages[0].shader);
    s.status = S_OK;
    f.pfnVsSetShader(h, {&vs});
    f.pfnPsSetShader(h, {&ps});
    Texture resources[8]{};
    auto make = [&](U width, U height, U flags) -> Texture & {
        D3D10DDI_MIPINFO mip{width, height, 1, width, height, 1};
        D3D11DDIARG_CREATERESOURCE d{};
        d.pMipInfoList = &mip;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.BindFlags = flags;
        d.ResourceDimension = height > 1 ? D3D10DDIRESOURCE_TEXTURE2D : D3D10DDIRESOURCE_BUFFER;
        d.Format = height > 1 ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_UNKNOWN;
        if (coverage && flags == D3D10_DDI_BIND_SHADER_RESOURCE)
            d.Format = DXGI_FORMAT_A8_UNORM;
#ifdef ZORN_BRIDGE
        const unsigned short index[] = {0, 0, 1, 2, 3, 4};
        D3D10_DDIARG_SUBRESOURCE_UP initial{const_cast<unsigned short *>(index), sizeof index,
                                            sizeof index};
        if (flags == D3D10_DDI_BIND_INDEX_BUFFER) {
            d.Usage = D3D10_DDI_USAGE_IMMUTABLE;
            d.pInitialDataUP = &initial;
        }
        if (allocated == 4) {
            d.Usage = D3D10_DDI_USAGE_DYNAMIC;
            d.MapFlags = D3D10_DDI_CPU_ACCESS_WRITE;
        }
#endif
        auto &t = resources[allocated];
        f.pfnCreateResource(h, &d, {&t}, {&t});
        return t;
    };
    auto &output =
        make(w, height, D3D10_DDI_BIND_RENDER_TARGET | (p.system ? D3D10_DDI_BIND_PRESENT : 0));
    auto &tex = make(coverage ? 32 : p.system ? w : 2,
                     coverage ? 32 : p.system ? height : 2, D3D10_DDI_BIND_SHADER_RESOURCE);
    auto &vertices = make(80, 1, D3D10_DDI_BIND_VERTEX_BUFFER);
    auto &indices = make(12, 1, D3D10_DDI_BIND_INDEX_BUFFER);
    auto &vc = make(16, 1, D3D10_DDI_BIND_CONSTANT_BUFFER);
    auto &pc = make(16, 1, D3D10_DDI_BIND_CONSTANT_BUFFER);
    auto &vc2 = make(16, 1, D3D10_DDI_BIND_CONSTANT_BUFFER);
    auto &pc2 = make(16, 1, D3D10_DDI_BIND_CONSTANT_BUFFER);
    EXPECT(!s.status && allocated == 8 && tex.pitch == (p.system && !coverage ? 5760 : 64));
#ifdef ZORN_BRIDGE
    const float vb[] = {0, 0, 0, 0, -1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1};
    constexpr float q = 128.f / 255.f;
    const float values[][4] = {{1, 1, 0, 0}, {q, q, 0, q}, {.5f, .5f, .125f, 0}, {0, 1, 0, 1}};
    f.pfnResourceUpdateSubresourceUP(h, {&vertices}, 0, nullptr, vb, 0, 0);
    D3D10DDI_MAPPED_SUBRESOURCE mem{};
    f.pfnDynamicConstantBufferMapDiscard(h, {&vc}, 0, D3D10_DDI_MAP_WRITE_DISCARD, 0, &mem);
    EXPECT(!s.status && mem.pData && mem.RowPitch == 16 && s.writers == 1);
    __builtin_memcpy(mem.pData, values[0], 16);
    f.pfnDynamicConstantBufferUnmap(h, {&vc}, 0);
    f.pfnDefaultConstantBufferUpdateSubresourceUP(h, {&pc}, 0, nullptr, values[1], 0, 0);
    f.pfnDefaultConstantBufferUpdateSubresourceUP(h, {&vc2}, 0, nullptr, values[2], 0, 0);
    f.pfnDefaultConstantBufferUpdateSubresourceUP(h, {&pc2}, 0, nullptr, values[3], 0, 0);
    EXPECT(!s.status && !s.writers && upload(s, pc, values[1], 1, 16) == E_INVALIDARG &&
           upload(s, output, values[1], 0, 16) == E_INVALIDARG &&
           upload(s, tex, values[1], 0, 16) == E_INVALIDARG);
#endif
    TargetView rtv{}, srv{};
    D3D10DDIARG_CREATERENDERTARGETVIEW rt{};
    rt.hDrvResource = {&output};
    rt.Format = output.format;
    rt.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    rt.Tex2D.ArraySize = 1;
    f.pfnCreateRenderTargetView(h, &rt, {&rtv}, {});
    D3D10DDI_HRENDERTARGETVIEW target{&rtv};
    f.pfnSetRenderTargets(h, &target, 1, 0, {}, nullptr, nullptr, 1, 0, 0, 0);
    D3D11DDIARG_CREATESHADERRESOURCEVIEW sr{};
    sr.hDrvResource = {&tex};
    sr.Format = tex.format;
    sr.ResourceDimension = rt.ResourceDimension;
    sr.Tex2D.ArraySize = 1;
    sr.Tex2D.MipLevels = 1;
    f.pfnCreateShaderResourceView(h, &sr, {&srv}, {});
    D3D10DDI_HSHADERRESOURCEVIEW texture{&srv};
    f.pfnPsSetShaderResources(h, 5, 1, &texture);
    D3D10_DDI_SAMPLER_DESC sample{};
    sample.AddressU = sample.AddressV = sample.AddressW = D3D10_DDI_TEXTURE_ADDRESS_CLAMP;
    if (extended) {
        sample.AddressU = D3D10_DDI_TEXTURE_ADDRESS_BORDER;
        sample.AddressV = D3D10_DDI_TEXTURE_ADDRESS_MIRRORONCE;
        sample.BorderColor[3] = 1;
        sample.Filter = D3D10_DDI_FILTER_ANISOTROPIC;
        sample.MaxAnisotropy = 8;
        sample.MipLODBias = -0.5f;
    }
    D3D10_DDI_SAMPLER_DESC sampler{};
    f.pfnCreateSampler(h, &sample, {&sampler}, {});
    D3D10DDI_HSAMPLER samp{&sampler};
    f.pfnPsSetSamplers(h, 3, 1, &samp);
    D3D10DDI_HRESOURCE vertex{&vertices};
    U stride = 16, offset = 16;
    f.pfnIaSetVertexBuffers(h, 2, 1, &vertex, &stride, &offset);
    f.pfnIaSetIndexBuffer(h, {&indices}, DXGI_FORMAT_R16_UINT, 2);
    Layout layout{};
    D3D10DDIARG_INPUT_ELEMENT_DESC attribs[] = {
        {2, 0, DXGI_FORMAT_R32G32_FLOAT, D3D10_DDI_INPUT_PER_VERTEX_DATA, 0, 0},
        {2, 8, DXGI_FORMAT_R32G32_FLOAT, D3D10_DDI_INPUT_PER_VERTEX_DATA, 0, 1}};
    D3D10DDIARG_CREATEELEMENTLAYOUT in{attribs, 2};
    f.pfnCreateElementLayout(h, &in, {&layout}, {});
    f.pfnIaSetInputLayout(h, {&layout});
    f.pfnIaSetTopology(h, D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    D3D10_DDI_RASTERIZER_DESC raster{}, r{};
    r.FillMode = D3D10_DDI_FILL_SOLID;
    r.CullMode = D3D10_DDI_CULL_NONE;
    r.ScissorEnable = r.DepthClipEnable = TRUE;
    f.pfnCreateRasterizerState(h, &r, {&raster}, {});
    f.pfnSetRasterizerState(h, {&raster});
    D3D10_1_DDI_BLEND_DESC blend{};
    blend.RenderTarget[0] = {TRUE,
                             D3D10_DDI_BLEND_ONE,
                             D3D10_DDI_BLEND_INV_SRC_ALPHA,
                             D3D10_DDI_BLEND_OP_ADD,
                             D3D10_DDI_BLEND_ONE,
                             D3D10_DDI_BLEND_INV_SRC_ALPHA,
                             D3D10_DDI_BLEND_OP_ADD,
                             15};
    Blend state{};
    f.pfnCreateBlendState(h, &blend, {&state}, {});
    f.pfnSetBlendState(h, {&state}, nullptr, ~0u);
    D3D10_DDI_VIEWPORT vp{0, 0, 64, 48, 0, 1};
    if (p.system) {
        vp.Width = float(w);
        vp.Height = float(height);
    }
    f.pfnSetViewports(h, 1, 0, &vp);
    RECT clip = p.system ? RECT{180, 240, 1260, 2960} : RECT{8, 4, 56, 44};
    f.pfnSetScissorRects(h, 1, 0, &clip);
    auto use = [](Texture &v, Texture &pix) {
        D3D10DDI_HRESOURCE a{&v}, b{&pix};
        f.pfnVsSetConstantBuffers(h, 2, 1, &a);
        f.pfnPsSetConstantBuffers(h, 2, 1, &b);
    };
    use(vc, pc);
    EXPECT(s.status == S_OK);
    f.pfnDraw(h, 4, 0);
    EXPECT((p.system ? s.commands.list.operations : submitted) == 1 && !s.status);
    use(vc2, pc2);
    clip = p.system ? RECT{-7, 1000, 1550, 2200} : RECT{-7, 16, 70, 32};
    f.pfnSetScissorRects(h, 1, 0, &clip);
    f.pfnDrawIndexedInstanced(h, 4, 1, 1, -1, 0);
    EXPECT((p.system ? s.commands.list.operations : submitted) == 2 && !s.status);
#ifdef ZORN_BRIDGE
    {
        EXPECT(s.commands.list.resources == 8 && !submitted);
        DXGI1_3_DDI_BASE_FUNCTIONS dx{};
        registerPresentation(dx);
        DXGI_DDI_ARG_PRESENT1 call{};
        call.hDevice = UINT_PTR(&s);
        call.Flags.Flip = 1;
        call.FlipInterval = DXGI_DDI_FLIP_INTERVAL_ONE;
        call.pDXGIContext = &p;
        call.SurfacesToPresent = 1;
        DXGI_DDI_ARG_PRESENTSURFACE surf{UINT_PTR(&output), 0};
        call.phSurfacesToPresent = &surf;
        RECT dirty{180, 240, 1260, 2960};
        call.DirtyRects = 1;
        EXPECT(dx.pfnPresent1(&call) == E_INVALIDARG);
        call.pDirtyRects = &dirty;
        call.Flags.AllowTearing = 1;
        EXPECT(dx.pfnPresent1(&call) == E_NOTIMPL && s.commands.list.operations == 2);
        call.Flags.AllowTearing = 0;
        EXPECT(dx.pfnPresent1(&call) == S_OK && !s.status && !s.commands.list.operations);
        D3D10DDIARG_CREATEQUERY desc{D3D10DDI_QUERY_EVENT};
        EXPECT(f.pfnCalcPrivateQuerySize(h, &desc) <= sizeof(query));
        f.pfnCreateQuery(h, &desc, {query}, {});
        f.pfnQueryEnd(h, {query});
        f.pfnQueryGetData(h, {query}, nullptr, 0, D3D10_DDI_GET_DATA_DO_NOT_FLUSH);
        EXPECT(waiting && !s.status && polls == 1);
        Texture back = output;
        back.allocation = 900;
        back.runtime = HANDLE(900);
        DXGI_DDI_HRESOURCE surfaces[] = {UINT_PTR(&output), UINT_PTR(&output)};
        DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES rotation{call.hDevice, surfaces, 2};
        EXPECT(dx.pfnRotateResourceIdentities(&rotation) == E_INVALIDARG && output.allocation == 1);
        surfaces[1] = UINT_PTR(&back);
        EXPECT(!dx.pfnRotateResourceIdentities(&rotation) && rtv.surface == &output &&
               rtv.surface->allocation == 900 && back.allocation == 1);
        EXPECT(!dx.pfnRotateResourceIdentities(&rotation) && output.runtime == &output &&
               output.allocation == 1);
        DXGI_DDI_ARG_PRESENT old{};
        old.hDevice = call.hDevice;
        old.hSurfaceToPresent = UINT_PTR(&output);
        old.pDXGIContext = call.pDXGIContext;
        old.Flags = call.Flags;
        old.FlipInterval = DXGI_DDI_FLIP_INTERVAL_IMMEDIATE;
        EXPECT(surfaceTable.dx.pfnPresent(&old) ==
               E_FAIL); // mock runtime rejects a second pending flip
        old.hDstResource = UINT_PTR(&back);
        EXPECT(surfaceTable.dx.pfnPresent(&old) == E_INVALIDARG);
        old.Flags.Value = 1;
        EXPECT(surfaceTable.dx.pfnPresent(&old) == S_OK);
        call.hDstResource = UINT_PTR(&back);
        call.Flags.Value = 1;
        EXPECT(dx.pfnPresent1(&call) == S_OK);
        call.hDstResource = call.phSurfacesToPresent->hSurface;
        EXPECT(dx.pfnPresent1(&call) == E_INVALIDARG);
        DXGI_DDI_ARG_RESOLVESHAREDRESOURCE shared{call.hDevice, UINT_PTR(&tex)};
        EXPECT(!dx.pfnResolveSharedResource(&shared));
    }
#endif
    // All remaining requests must fail closed without another draw.
    f.pfnDrawIndexed(h, 4, 2, 0);
    EXPECT(FAILED(s.status));
    s.status = S_OK;
    f.pfnDraw(h, 5, ~U(0));
    EXPECT(FAILED(s.status));
    s.status = S_OK;
    srv.surface = &output;
    f.pfnDraw(h, 4, 0);
    EXPECT(FAILED(s.status));
    s.status = S_OK;
    srv.surface = &tex;
    f.pfnDestroySampler(h, samp);
    f.pfnDraw(h, 4, 0);
    EXPECT(FAILED(s.status));
    s.status = S_OK;
    f.pfnDestroyShaderResourceView(h, texture);
    f.pfnDestroyRenderTargetView(h, target);
    f.pfnDestroyElementLayout(h, {&layout});
    f.pfnDestroyRasterizerState(h, {&raster});
    f.pfnDestroyBlendState(h, {&state});
    f.pfnDestroyShader(h, {&vs});
    f.pfnDestroyShader(h, {&ps});
    for (auto &t : resources)
        f.pfnDestroyResource(h, {&t});
    EXPECT(!s.status && freed == 8 && !p.vertices[2].id && !p.index.id &&
           !p.stages[1].constants[2]);
    EXPECT(!p.color && !p.layout && !p.raster && !p.blend && !p.stages[0].images[5] &&
           !p.stages[0].shader && !p.stages[1].shader && submitted == (p.system ? 0 : 2) &&
           released == 2 && errors == 5);
    return 0;
}
#ifndef ZORN_BRIDGE
extern "C" void start() {
    U result = run();
    __asm__ volatile("mov w0, %w0\nmov x8, #93\nsvc #0" ::"r"(result) : "x0", "x8", "memory");
    __builtin_unreachable();
}
extern "C" {
ULONG_PTR __security_cookie = 0x4374bd2456ull;
void __security_check_cookie(ULONG_PTR value) {
    if (value != __security_cookie)
        __builtin_trap();
}
}
#endif
