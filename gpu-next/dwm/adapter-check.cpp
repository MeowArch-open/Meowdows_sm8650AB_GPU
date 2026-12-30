// Windows PE loader + ABI test. The callback host is local, not a graphics device.
#include "client.h"
extern "C" { int _fltused = 0; }
using namespace zorn;
using namespace zorn::desktop;
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return __LINE__;                                                                       \
    } while (0)
static Client device;
static D3D11DDI_DEVICEFUNCS f;
static D3D11DDI_CORELAYER_DEVICECALLBACKS core;
static DXGI_DDI_BASE_CALLBACKS dx;
static DXGI1_1_DDI_BASE_FUNCTIONS present;
static D3DDDI_DEVICECALLBACKS cb;
static List command;
static D3DDDI_ALLOCATIONLIST allocations[limit];
static D3DDDI_PATCHLOCATIONLIST patches[limit];
static HRESULT status;
static U destroyed;
#ifdef ZORN_RESOURCE_CHECK
#include "resource-check.inc"
#endif
static DWORD run() {
    auto dll = LoadLibraryExW(L"ZornDX11.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    CHECK(dll);
    auto open = reinterpret_cast<PFND3D10DDI_OPENADAPTER>(GetProcAddress(dll, "OpenAdapter10_2"));
    CHECK(open);
    D3D10_2DDI_ADAPTERFUNCS table{};
    D3D10DDIARG_OPENADAPTER arg{};
    arg.hRTAdapter.handle = HANDLE(1);
    arg.pAdapterFuncs_2 = &table;
    CHECK(open(&arg) == S_OK);
    auto a = arg.hAdapter;
    UINT32 n = 0;
    UINT64 versions[2]{};
    CHECK(!table.pfnGetSupportedVersions(a, &n, nullptr) && (n==1 || n==2));
    CHECK(!table.pfnGetSupportedVersions(a, &n, versions) && versions[n-1]==D3D11_0_DDI_SUPPORTED);
    UINT64 version = versions[n-1];
    D3D10DDIARG_CALCPRIVATEDEVICESIZE size{};
    size.Interface = UINT(version >> 32);
    size.Version = UINT(version);
    const auto bytes = table.pfnCalcPrivateDeviceSize(a, &size);
    CHECK(bytes && bytes <= sizeof(device));
    cb.pfnCreateContextCb = [](HANDLE, D3DDDICB_CREATECONTEXT *c) -> HRESULT {
        c->hContext = HANDLE(3);
        c->pCommandBuffer = &command;
        c->CommandBufferSize = sizeof(command);
        c->pAllocationList = allocations;
        c->AllocationListSize = limit;
        c->pPatchLocationList = patches;
        c->PatchLocationListSize = limit;
        return S_OK;
    };
    cb.pfnDestroyContextCb = [](HANDLE, const D3DDDICB_DESTROYCONTEXT *c) -> HRESULT {
        if (c->hContext != HANDLE(3))
            return E_FAIL;
        destroyed++;
        return S_OK;
    };
    cb.pfnRenderCb = [](HANDLE, D3DDDICB_RENDER *) -> HRESULT { return E_NOTIMPL; };
    cb.pfnAllocateCb = [](HANDLE, D3DDDICB_ALLOCATE *) -> HRESULT { return E_NOTIMPL; };
    cb.pfnDeallocateCb = [](HANDLE, const D3DDDICB_DEALLOCATE *) -> HRESULT { return E_NOTIMPL; };
    cb.pfnEscapeCb = [](HANDLE, const D3DDDICB_ESCAPE *) -> HRESULT { return E_NOTIMPL; };
    dx.pfnPresentCb = [](HANDLE, DXGIDDICB_PRESENT *) -> HRESULT { return E_NOTIMPL; };
    core.pfnSetErrorCb = [](D3D10DDI_HRTCORELAYER, HRESULT hr) { status = hr; };
    D3D10DDIARG_CREATEDEVICE d{};
    d.hRTDevice.handle = HANDLE(2);
    d.Interface = size.Interface;
    d.Version = size.Version;
    d.pKTCallbacks = &cb;
    d.p11UMCallbacks = &core;
    d.p11DeviceFuncs = &f;
    d.DXGIBaseDDI.pDXGIBaseCallbacks = &dx;
    d.DXGIBaseDDI.pDXGIDDIBaseFunctions2 = &present;
    d.hDrvDevice.pDrvPrivate = &device;
#ifdef ZORN_RESOURCE_CHECK
    return resourceCases(table, a, d);
#endif
#ifdef ZORN_MPO_CHECK
    {
#include "mpo-check.inc"
    }
#endif
    CHECK(!table.pfnCreateDevice(a, &d));
    auto h = d.hDrvDevice;
    CHECK(device.s.context == HANDLE(3) && device.s.pipeline && present.pfnPresent && f.pfnDestroyDevice);
    U bits = 0;
    f.pfnCheckFormatSupport(h, DXGI_FORMAT_B8G8R8A8_UNORM, &bits);
    CHECK(bits == 7 && !status);
    // CContext::InitializeDefaults sets 16 slots per stage. The runtime
    // translates a null application sampler to its default sampler object.
    D3D10_DDI_SAMPLER_DESC desc{};
    desc.Filter = D3D10_DDI_FILTER_MIN_MAG_MIP_LINEAR;
    desc.AddressU = desc.AddressV = desc.AddressW = D3D10_DDI_TEXTURE_ADDRESS_CLAMP;
    desc.MaxLOD = 1000.0f;
    D3D10_DDI_SAMPLER_DESC sampler{};
    D3D10DDI_HSAMPLER bindings[16]{};
    for (auto &entry : bindings)
        entry.pDrvPrivate = &sampler;
    f.pfnCreateSampler(h, &desc, bindings[0], {});
    CHECK(!status);
    const decltype(f.pfnPsSetSamplers) bind[] = {f.pfnPsSetSamplers, f.pfnVsSetSamplers, f.pfnGsSetSamplers,
                       f.pfnHsSetSamplers, f.pfnDsSetSamplers, f.pfnCsSetSamplers};
    U stage = 0;
    for (auto set : bind) {
        set(h, 0, 16, bindings);
        CHECK(!status);
        CHECK(device.s.pipeline->stages[stage].samplers[15] == &sampler);
        D3D10DDI_HSAMPLER empty{};
        set(h, 5, 1, &empty);
        CHECK(!status && !device.s.pipeline->stages[stage].samplers[5]);
        stage++;
    }
    f.pfnDestroySampler(h, bindings[0]);
    for (const auto &st : device.s.pipeline->stages)
        for (auto value : st.samplers)
            CHECK(!value);
    // These are legal DDI states even if no active shader uses them.
    desc.AddressU = desc.AddressV = D3D10_DDI_TEXTURE_ADDRESS_BORDER;
    f.pfnCreateSampler(h, &desc, bindings[0], {});
    CHECK(!status && sampler.AddressU == D3D10_DDI_TEXTURE_ADDRESS_BORDER);
    CHECK(f.pfnCalcPrivateSamplerSize(h, &desc) == sizeof(sampler));
    f.pfnDestroySampler(h, bindings[0]);
    desc.AddressW = D3D10_DDI_TEXTURE_ADDRESS_MIRRORONCE;
    desc.MipLODBias = -0.5f;
    desc.MaxAnisotropy = 16;
    desc.ComparisonFunc = D3D10_DDI_COMPARISON_LESS_EQUAL;
    constexpr U filters[] = {0, 1, 4, 5, 16, 17, 20, 21, 85};
    for (U reduction = 0; reduction <= 0x180; reduction += 0x80) {
        for (U mode : filters) {
            desc.Filter = D3D10_DDI_FILTER(mode | reduction);
            f.pfnCreateSampler(h, &desc, bindings[0], {});
            CHECK(!status && sampler.Filter == desc.Filter && sampler.AddressW == desc.AddressW);
            f.pfnPsSetSamplers(h, 0, 1, bindings);
            CHECK(device.s.pipeline->stages[0].samplers[0] == &sampler);
            f.pfnDestroySampler(h, bindings[0]);
            CHECK(!device.s.pipeline->stages[0].samplers[0]);
        }
    }
    D3D11DDI_HUNORDEREDACCESSVIEW cleared[8]{};
    D3D10DDI_HRENDERTARGETVIEW rt[8]{};
    f.pfnSetRenderTargets(h, rt, 8, 0, {}, nullptr, nullptr, 8, 0, 0, 0);
    f.pfnSetRenderTargets(h, nullptr, 0, 8, {}, cleared, nullptr, 0, 8, 0, 8);
    f.pfnIaSetVertexBuffers(h, 0, 32, nullptr, nullptr, nullptr);
    f.pfnCsSetShaderResources(h, 0, 8, nullptr);
    f.pfnVsSetConstantBuffers(h, 0, 14, nullptr);
    CHECK(!status);
    f.pfnDispatch(h, 1, 1, 1);
    CHECK(status == E_NOTIMPL);
    f.pfnDestroyDevice(h);
    CHECK(destroyed == 1 && !device.s.context && !table.pfnCloseAdapter(a));
    CHECK(FreeLibrary(dll));
    return 0;
}
#ifdef ZORN_RESOURCE_CHECK
extern "C" void start(U arg) {scenario = arg;ExitProcess(run());}
#else
extern "C" void start() {
    ExitProcess(run());
}
#endif
