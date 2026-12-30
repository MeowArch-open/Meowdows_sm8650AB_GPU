// Full device negotiation by the QEMU runtime. No OS imports.
static D3D10_2DDI_ADAPTERFUNCS adapterFuncs;
static D3D10DDIARG_OPENADAPTER openArgs;
static struct {
    DXGI1_1_DDI_BASE_FUNCTIONS dx;
    Fence sentinel;
} surfaceTable;
extern "C" bool sendControl(HANDLE, Control *, U, const Module *);
static bool waiting;
static U polls;
static Fence query[4];
static HRESULT escape(HANDLE a, const D3DDDICB_ESCAPE *r) {
    if (a != HANDLE(9) || !r || r->Flags.Value || r->hDevice != s.runtime ||
        r->hContext != s.context || !r->pPrivateDriverData ||
        r->PrivateDriverDataSize < sizeof(Control))
        return E_FAIL;
    auto &c = *static_cast<Control *>(r->pPrivateDriverData);
    if (c.signature != controlVersion)
        return E_FAIL;
    if (c.action == Action::Register) {
        auto request = static_cast<Register *>(r->pPrivateDriverData);
        auto &src = request->source;
        if (r->PrivateDriverDataSize < sizeof(Control) + sizeof(Source) || src.words > maxWords ||
            r->PrivateDriverDataSize != sizeof(Control) + sizeof(Source) + 4 * src.words ||
            !validSource(src, request->tokens))
            return E_FAIL;
        Module program{};
        ResourceSlots slots{};
        if (FAILED(sendSource(nullptr, src, request->tokens, program, slots)) ||
            !sendControl(r->hContext, &c, r->PrivateDriverDataSize, &program) ||
            (program.id != c.module.id && (c.module.id || !c.serial)))
            return E_FAIL;
        return S_OK;
    }
    if (!sendControl(r->hContext, &c, r->PrivateDriverDataSize, nullptr))
        return E_FAIL;
    if (c.action == Action::Forget)
        released++;
    if (c.action == Action::Poll)
        polls++;
    return S_OK;
}
static U negotiate(D3DDDI_DEVICECALLBACKS &cb, DXGI_DDI_BASE_CALLBACKS &dx) {
    openArgs.hRTAdapter.handle = HANDLE(9);
    openArgs.pAdapterFuncs_2 = &adapterFuncs;
    EXPECT(!OpenAdapter10_2(&openArgs));
    auto a = openArgs.hAdapter;
    UINT32 n = 0;
    UINT64 v[2] = {0, 13};
    EXPECT(!adapterFuncs.pfnGetSupportedVersions(a, &n, nullptr) && n == 2);
    n = 1;
    EXPECT(FAILED(adapterFuncs.pfnGetSupportedVersions(a, &n, v)) && n == 2 && !v[0]);
    EXPECT(!adapterFuncs.pfnGetSupportedVersions(a, &n, v) && v[0] == D3DWDDM1_3_DDI_SUPPORTED &&
           v[1] == D3D11_0_DDI_SUPPORTED);
    U bits = 99;
    D3D10_2DDIARG_GETCAPS caps{D3D11DDICAPS_3DPIPELINESUPPORT, nullptr, &bits, 4};
    EXPECT(!adapterFuncs.pfnGetCaps(a, &caps) && bits == 1);
    caps.Type = D3D11DDICAPS_THREADING;
    EXPECT(!adapterFuncs.pfnGetCaps(a, &caps) && !bits);
    D3D10DDIARG_CALCPRIVATEDEVICESIZE sizes{};
    EXPECT(!adapterFuncs.pfnCalcPrivateDeviceSize(a, &sizes));
    sizes.Interface = D3D11_0_DDI_INTERFACE_VERSION;
    EXPECT(adapterFuncs.pfnCalcPrivateDeviceSize(a, &sizes) == sizeof(session));
    D3D11DDI_CORELAYER_DEVICECALLBACKS core{};
    core.pfnSetErrorCb = [](D3D10DDI_HRTCORELAYER, HRESULT hr) {
        if (hr == DXGI_DDI_ERR_WASSTILLDRAWING)
            waiting = true;
        else
            errors++;
    };
    cb.pfnEscapeCb = escape;
    D3D10DDIARG_CREATEDEVICE arg{};
    arg.pKTCallbacks = &cb;
    arg.p11UMCallbacks = &core;
    arg.hDrvDevice = h;
    arg.hRTDevice.handle = HANDLE(1);
    arg.Interface = sizes.Interface;
    arg.Version = D3D11_0_DDI_BUILD_VERSION << 16;
    arg.DXGIBaseDDI.pDXGIBaseCallbacks = &dx;
    arg.DXGIBaseDDI.pDXGIDDIBaseFunctions2 = &surfaceTable.dx;
    arg.p11DeviceFuncs = &f;
    surfaceTable.sentinel = 0x1122334455667788ull;
    EXPECT(adapterFuncs.pfnCreateDevice(a, &arg) == E_OUTOFMEMORY && !s.context);
    EXPECT(!adapterFuncs.pfnCreateDevice(a, &arg) && s.context && s.render && s.pipeline == &p);
    EXPECT(surfaceTable.sentinel == 0x1122334455667788ull && surfaceTable.dx.pfnPresent);
    auto slot = [](auto ptr) {
        if (!ptr)
            errors++;
    };
#define ZORN_DDI(index,field) slot(field)
#include <slots.inc>
#undef ZORN_DDI
    EXPECT(!errors);
    f.pfnCheckFormatSupport(h, DXGI_FORMAT_B8G8R8A8_UNORM, &bits);
    EXPECT(bits == 7);
    f.pfnCheckMultisampleQualityLevels(h, DXGI_FORMAT_B8G8R8A8_UNORM, 4, &bits);
    EXPECT(!bits);
    f.pfnGsSetShader(h, {});
    f.pfnCsSetShaderResources(h, 0, 8, nullptr);
    EXPECT(!s.status && !errors);
    return 0;
}
extern "C" bool endStream() {

    BOOL ready = 0;
    waiting = false;
    f.pfnQueryGetData(h, {query}, &ready, sizeof(ready), 0);
    if (!ready || waiting || polls != 2 || s.status)
        return false;
    f.pfnDestroyQuery(h, {query});
    f.pfnDestroyDevice(h);
    return !s.context && !s.render && !s.status && !adapterFuncs.pfnCloseAdapter(openArgs.hAdapter);
}
