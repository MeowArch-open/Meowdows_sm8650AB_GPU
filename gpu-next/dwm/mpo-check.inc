CHECK(n == 2 && versions[0] == D3DWDDM1_3_DDI_SUPPORTED);
static D3DWDDM1_3DDI_DEVICEFUNCS ext;
static DXGI1_3_DDI_BASE_FUNCTIONS display;
static UINT calls, oneExpected;
dx.pfnPresentMultiplaneOverlayCb =
    [](HANDLE h, const DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY *p) -> HRESULT {
  if (fixture[0]==35) {
    if(p->AllocationInfoCount!=8 || p->hContext!=HANDLE(3))return E_FAIL;
    for(U i=0;i<8;i++)if(p->AllocationInfo[i].PresentAllocation!=8-i)return E_FAIL;
    ++calls;
    return S_OK;
  }
  if (h != HANDLE(2) || p->hContext != HANDLE(3) ||
      p->pDXGIContext != HANDLE(9) || p->BroadcastContextCount ||
      (oneExpected ?
        (p->AllocationInfoCount != 1 ||
         p->AllocationInfo[0].PresentAllocation != oneExpected - 1) :
        (p->AllocationInfoCount != 2 ||
         p->AllocationInfo[0].PresentAllocation != (calls ? 0u : 8u) ||
         p->AllocationInfo[1].PresentAllocation != 7)))
    return E_FAIL;
  ++calls;
  return S_OK;
};
size.Interface = d.Interface = UINT(versions[0] >> 32);
size.Version = d.Version = UINT(versions[0]);
// G228, G229 and G230 add telemetry only after the common prefix.
const auto required = table.pfnCalcPrivateDeviceSize(a, &size);
CHECK(required == sizeof(device) || required == sizeof(device) - 8 ||
      required == sizeof(device) - 16);
d.pWDDM1_3DeviceFuncs = &ext;
d.DXGIBaseDDI.pDXGIDDIBaseFunctions4 = &display;
#include "reclaim-check.inc"
CHECK(!table.pfnCreateDevice(a, &d));
auto dh = d.hDrvDevice;
CHECK(ext.pfnDestroyDevice &&display.pfnPresent &&display.pfnPresent1 &&
      !display.pfnReserved1);
CHECK(!display.pfnReserved2 && display.pfnPresentMultiplaneOverlay);
if (fixture[0]==37) {
    Texture cb{}; cb.bytes=1024;cb.allocation=17;
    D3D10DDI_HRESOURCE res{&cb};
    U start=16, count=32;
    ext.pfnPsSetConstantBuffers(dh,3,1,&res,&start,&count);
    auto &ps=device.p.stages[U(Stage::Pixel)].windows[3];
    auto &vs=device.p.stages[U(Stage::Vertex)].windows[3];
    CHECK(!status && ps.first==16 && ps.elements==32 && !vs.elements);
    start=48;
    ext.pfnVsSetConstantBuffers(dh,3,1,&res,&start,&count);
    CHECK(!status && vs.first==48 && vs.elements==16 && ps.first==16);
    ext.pfnPsSetConstantBuffers(dh,3,1,&res,nullptr,nullptr);
    CHECK(!status && !ps.first && !ps.elements && vs.elements==16);
    if(fixture[1]){
        const auto k=fixture[1];
        if(k==3 || k==4)cb.bytes=131072;
        start=k==1?1:k==3?4096:k==4?8176:k==5?0xfffffff0u:64;
        if(k==6){start=0;count=0;}
        if(k==7)count=4112;
        ext.pfnVsSetConstantBuffers(dh,3,1,&res,&start,&count);
        if(k==1 || k==7)CHECK(vs.first==48 && vs.elements==16);
        else if(k==3 || k==4)CHECK(!status && vs.first==start && vs.elements==(k==3?32u:16u));
        else CHECK(!status && vs.first==emptyConstant && !vs.elements);
    }
    ext.pfnDestroyDevice(dh);
    CHECK(!table.pfnCloseAdapter(a));
    return U(status);
}
if (fixture[0] == 32) {
  U support = 0;
  const DXGI_FORMAT others[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_A8_UNORM, DXGI_FORMAT_NV12};
  for (auto fmt : others) {
    ext.pfnCheckFormatSupport(dh, fmt, &support);
    CHECK(bool(support & D3D11_1DDI_FORMAT_SUPPORT_MULTIPLANE_OVERLAY)==(fmt!=DXGI_FORMAT_A8_UNORM));
  }
  ext.pfnCheckFormatSupport(dh, DXGI_FORMAT_B8G8R8A8_UNORM, &support);
  CHECK(!status);
  ext.pfnDestroyDevice(dh);
  CHECK(!table.pfnCloseAdapter(a));
  return support;
}
auto id = reinterpret_cast<DXGI_DDI_HDEVICE>(&device);
if (fixture[0] == 36) {
    U mode = fixture[1];
    Texture items[2]{};
    DXGI_DDI_HRESOURCE handles[2]{};
    for (U i=0; i<2; ++i) {
        auto &t=items[i];
        t.owner=HANDLE(2);
        t.runtime=HANDLE(UINT_PTR(0x60+i));
        t.allocation=91+i;
        t.width=1280;
        t.height=720;
        t.pitch=1280;
        t.presentable=true;
        t.format=DXGI_FORMAT_NV12;
        handles[i]=UINT_PTR(&t);
    }
    device.s.present=[](HANDLE h, DXGIDDICB_PRESENT *p)->HRESULT {
        if (h!=HANDLE(2) || p->hContext!=HANDLE(3) || p->hSrcAllocation!=91 ||
            p->hDstAllocation || p->pDXGIContext!=HANDLE(9) || p->BroadcastContextCount || calls++)
            return E_FAIL;
        return S_OK;
    };
    auto &v=items[0];
    if (mode==4) v.pitch-=64;
    if (mode==5) --v.height;
    if (mode==6) v.mapped=true;
    if (mode==7) v.owner=HANDLE(4);
    if (mode==8) items[1].format=DXGI_FORMAT_B8G8R8A8_UNORM;
    if (mode==9) v.readOnly=true;
    if (mode==10) v.presentable=false;
    if (mode==11) v.levels=2;
    if (mode==12) v.ubwc266=true;
    if (mode==14) {v.presentable=false; v.shared=true;}
    HRESULT hr;
    if (mode==1) {
        DXGI_DDI_ARG_PRESENTSURFACE list[]={{handles[0],0}};
        DXGI_DDI_ARG_PRESENT1 r{};
        r.hDevice=id; r.phSurfacesToPresent=list; r.SurfacesToPresent=1;
        r.pDXGIContext=HANDLE(9); r.Flags.Blt=1;
        hr=display.pfnPresent1(&r);
    } else if (mode==2 || mode==14) {
        DXGI_DDI_ARG_RESOLVESHAREDRESOURCE r{id,handles[0]};
        hr=display.pfnResolveSharedResource(&r);
    } else if (mode==3) {
        DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES r{id,handles,2};
        hr=display.pfnRotateResourceIdentities(&r);
        if (!hr) CHECK(v.allocation==92 && v.runtime==HANDLE(0x61) &&
                       items[1].allocation==91 && items[1].runtime==HANDLE(0x60));
    } else {
        DXGI_DDI_ARG_PRESENT r{};
        r.hDevice=id; r.hSurfaceToPresent=handles[0]; r.pDXGIContext=HANDLE(9);
        if (mode==8) {r.Flags.Blt=1; r.hDstResource=handles[1];}
        else r.Flags.Flip=1;
        if (mode==13) r.SrcSubResourceIndex=1;
        r.FlipInterval=DXGI_DDI_FLIP_INTERVAL_ONE;
        hr=display.pfnPresent(&r);
    }
    CHECK(calls==U(!hr && mode<2));
    return U(hr);
}
#include "reclaim-run.inc"
#include "group-present-check.inc"
#include "dx-check.inc"
DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS caps{id};
CHECK(!display.pfnGetMultiplaneOverlayCaps(&caps) &&
      caps.MultiplaneOverlayCaps.MaxPlanes == 8);
DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS group{id};
CHECK(!display.pfnGetMultiplaneOverlayGroupCaps(&group));
if (fixture[0]==38) {
  U bits=0;
  const auto &c=group.MultiplaneOverlayGroupCaps;
  const float value=fixture[1]?c.MaxStretchFactor:c.MaxShrinkFactor;
  __builtin_memcpy(&bits,&value,sizeof(bits));
  return bits;
}
CHECK(group.MultiplaneOverlayGroupCaps.MaxStretchFactor == 20.f &&
      group.MultiplaneOverlayGroupCaps.MaxShrinkFactor == .25f);
CHECK(group.MultiplaneOverlayGroupCaps.NumPlanes == 8 &&
      group.MultiplaneOverlayGroupCaps.OverlayCaps ==
          (DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB | DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_BILINEAR_FILTER |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_ROTATION | DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_YUV));
U quality = 0;
ext.pfnCheckMultisampleQualityLevels(dh, DXGI_FORMAT_B8G8R8A8_UNORM, 1, 0,
                                     &quality);
CHECK(quality == 1);
ext.pfnVsSetConstantBuffers(dh, 0, 14, nullptr, nullptr, nullptr);
ext.pfnPsSetConstantBuffers(dh, 0, 14, nullptr, nullptr, nullptr);
CHECK(!status && !ext.pfnFlush(dh, D3D11_1DDI_FLUSH_UNLESS_NO_COMMANDS));
D3D11_1_DDI_BLEND_DESC blend{};
blend.RenderTarget[0].RenderTargetWriteMask = 15;
U store[64]{};
CHECK(ext.pfnCalcPrivateBlendStateSize(dh, &blend) <= sizeof(store));
ext.pfnCreateBlendState(dh, &blend, {store}, {});
ext.pfnDestroyBlendState(dh, {store});
CHECK(!status);
if (fixture[0] >= 4 && fixture[0] != 33 && fixture[0] != 34 && fixture[0] != 35 && fixture[0]!=42) {
  static U site;
  device.s.stats = [](Immediate &, U, U detail, U) { site = detail; };
  Texture t{};
  t.width = 64;
  t.height = 32;
  t.format = DXGI_FORMAT_B8G8R8A8_UNORM;
  t.allocation = 4;
  TargetView view{&t};
#include "move-check.inc"
  if (fixture[0] == 10) {
    // Exercise the real ClearView and Flush DDIs on a synthetic open.
    t.allocation = 7;
    t.format = static_cast<DXGI_FORMAT>(fixture[1]);
    __builtin_memcpy(&t.width, fixture + 4, 4);
    __builtin_memcpy(&t.height, fixture + 8, 4);
    device.s.render = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
      if (r->CommandLength != sizeof(command) || r->NumAllocations != 1 ||
          r->NumPatchLocations != 1 || fixture[3])
        return E_FAIL;
      fixture[3] = 1;
      __builtin_memcpy(fixture + 4096, &command, sizeof(command));
      __builtin_memcpy(fixture + 6144, allocations, sizeof(*allocations));
      __builtin_memcpy(fixture + 6152, patches, sizeof(*patches));
      r->pNewCommandBuffer = &command;
      r->NewCommandBufferSize = sizeof(command);
      r->pNewAllocationList = allocations;
      r->pNewPatchLocationList = patches;
      r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
      return S_OK;
    };
    FLOAT value[] = {0.5f, 1, 0, 1};
    D3D10_DDI_RECT boxes[] = {{-7,3,5,12},{2,7,2,8},{16,LONG(t.height)-1,8400,8400},
                             {-20,-10,-1,-2}};
    ext.pfnClearView(dh, D3D10DDI_HT_RENDERTARGETVIEW, &view, value,
                     fixture[2] ? boxes : nullptr, fixture[2] ? 4 : 0);
    CHECK(!status && ext.pfnFlush(dh, D3D11_1DDI_FLUSH_UNLESS_NO_COMMANDS));
    CHECK(!status && fixture[3] == 1 && command.operations == (fixture[2] ? 2u : 1u));
    return 0;
  }
  if (fixture[0] == 9) {
    FLOAT value[] = {0.5f, 1, 0, 1};
    D3D10_DDI_RECT rects[] = {{-7,3,5,12},{2,7,2,8},{16,31,85,46},{-20,-10,-1,-2}};
    ext.pfnClearView(dh, D3D10DDI_HT_RENDERTARGETVIEW, &view, value, rects, 4);
    if (status)
      return site;
    auto &list = device.s.commands.list;
    CHECK(list.operations == 2 && list.resources == 1 && device.s.commands.handles[0] == 4);
    auto &op = list.ops[0];
    CHECK(op.kind == Kind::Fill && op.rgba == 0xff00ff80 && !op.to.x &&
          op.to.y == 3 && op.to.w == 5 && op.to.h == 9);
    auto &second = list.ops[1].to;
    CHECK(second.x == 16 && second.y == 31 && second.w == 48 && second.h == 1);
    ext.pfnClearView(dh, D3D10DDI_HT_RENDERTARGETVIEW, &view, value, nullptr, 0);
    CHECK(!status && list.operations == 3 && list.ops[2].to.w == 64 && list.ops[2].to.h == 32);
    t.readOnly = true;
    ext.pfnClearView(dh, D3D10DDI_HT_RENDERTARGETVIEW, &view, value, nullptr, 0);
    CHECK(status == E_INVALIDARG && list.operations == 3);
    return 0;
  }
  // Only the external ARM64 emulator supplies these private test inputs.
  // Re-enter the signed miniport at the compiler request boundary.
  if (fixture[0] != 8)
    return 0xff01;
  device.escape = *reinterpret_cast<PFND3DDDI_ESCAPECB *>(fixture + 8);
  CHECK(device.escape);
  struct Case {
    U inputs, outputs;
    D3D11_1DDIARG_SIGNATURE_ENTRY2 in[4], out[4];
    U code[128];
  };
  static_assert(sizeof(Case) == 680);
  auto pair = reinterpret_cast<const Case *>(fixture + 16);
  Shader shaders[2]{};
  for (U j = 0; j != 2; ++j) {
    auto &a = pair[j];
    CHECK(a.inputs <= 4 && a.outputs <= 4 && a.code[1] <= 128);
    D3D11_1DDIARG_STAGE_IO_SIGNATURES sig{};
    sig.NumInputSignatureEntries = a.inputs;
    sig.NumOutputSignatureEntries = a.outputs;
    sig.pInputSignature = const_cast<D3D11_1DDIARG_SIGNATURE_ENTRY2 *>(a.in);
    sig.pOutputSignature = const_cast<D3D11_1DDIARG_SIGNATURE_ENTRY2 *>(a.out);
    CHECK(ext.pfnCalcPrivateShaderSize(dh, a.code, &sig) == sizeof(Shader));
    auto create = j ? ext.pfnCreatePixelShader : ext.pfnCreateVertexShader;
    create(dh, a.code, {shaders + j}, {}, &sig);
    if (status)
      return status == E_FAIL ? site : U(status);
    CHECK(shaders[j].program.id);
  }
  ext.pfnVsSetShader(dh, {shaders});
  ext.pfnPsSetShader(dh, {shaders + 1});
  D3D11_1_DDI_RASTERIZER_DESC rd{};
  rd.FillMode = D3D10_DDI_FILL_SOLID;
  rd.CullMode = D3D10_DDI_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  rd.ForcedSampleCount = 1;
  U rs[12]{};
  ext.pfnCreateRasterizerState(dh, &rd, {rs}, {});
  ext.pfnSetRasterizerState(dh, {rs});
  Layout layout{};
  layout.count = 2;
  layout.list[0] = {0,0,16,0,0};
  layout.list[1] = {0,8,38,0,1};
  ext.pfnIaSetInputLayout(dh, {&layout});
  Texture buffers[3]{};
  for (U j = 0; j < 3; ++j) {
    buffers[j].allocation = 1+j;
    buffers[j].bytes = 4096;
  }
  D3D10DDI_HRESOURCE handles[] = {{buffers}, {buffers+1}, {buffers+2}};
  U stride = 12, offset = 0;
  ext.pfnIaSetVertexBuffers(dh, 0, 1, handles, &stride, &offset);
  ext.pfnVsSetConstantBuffers(dh, 0, 2, handles+1, nullptr, nullptr);
  device.p.topology = 4;
  const bool alpha = fixture[1] == 65;
  t.width = alpha ? 32 : 1440;
  t.height = alpha ? 32 : 3200;
  if (alpha)
    t.format = DXGI_FORMAT_A8_UNORM;
  device.p.viewport.Width = float(t.width);
  device.p.viewport.Height = float(t.height);
  device.p.viewport.MaxDepth = 1;
  device.p.color = &view;
  ext.pfnDraw(dh, 3, 0);
  if (status)
    return site;
  auto &b = device.s.commands;
  CHECK(b.list.magic == graphics && b.list.operations == 1 && b.list.resources == 4);
  static_assert(sizeof(Builder) <= 4096);
  __builtin_memcpy(fixture + 4096, &b, sizeof(b));
  return 0;
}
// Evaluate descriptors produced by the device's ARM64 d3d11.dll.
// Keep callback errors distinguishable from errors raised on actual use.
static_assert(__builtin_offsetof(D3DWDDM1_3DDI_DEVICEFUNCS, pfnCreateRasterizerState) == 0x280);
if (fixture[0] && fixture[0] != 33 && fixture[0] != 34 && fixture[0] != 35 && fixture[0]!=42) {
  auto in = reinterpret_cast<const D3D11_1_DDI_RASTERIZER_DESC *>(fixture + 8);
  if (fixture[0] == 2)
    in = nullptr;
  static U site;
  device.s.stats = [](Immediate &, U, U detail, U) { site = detail; };
  U raster[12]{}, other[12]{};
  auto bytes = ext.pfnCalcPrivateRasterizerStateSize(dh, in);
  CHECK(bytes == 40 || bytes == 44);
  raster[11] = 0x87265439;
  ext.pfnCreateRasterizerState(dh, in, {raster}, {});
  if (status)
    return status == E_NOTIMPL ? site : U(status);
  CHECK(raster[11] == 0x87265439 && raster[0] == 3 && raster[1] == 3 && raster[6] == 1);
  U forced = in ? in->ForcedSampleCount : 0;
  CHECK((!forced || bytes == 44) && raster[10] == forced);
  ext.pfnSetRasterizerState(dh, {raster});
  CHECK(!status && device.s.forcedSamples == forced);
  D3D11_1_DDI_RASTERIZER_DESC def{};
  def.FillMode = D3D10_DDI_FILL_SOLID;
  def.CullMode = D3D10_DDI_CULL_BACK;
  def.DepthClipEnable = TRUE;
  ext.pfnCreateRasterizerState(dh, &def, {other}, {});
  ext.pfnDestroyRasterizerState(dh, {other});
  CHECK(!status && device.s.forcedSamples == forced);
  ext.pfnSetRasterizerState(dh, {});
  CHECK(!device.s.forcedSamples && !device.p.raster);
  ext.pfnSetRasterizerState(dh, {raster});
  // No-op draw must not fail just because a state is prebound.
  ext.pfnDraw(dh, 0, 0);
  CHECK(!status);
  if (fixture[0] == 3 || forced < 2) {
    Shader ps{}, vs{};
    Texture target{};
    target.allocation = 4;
    target.width = target.height = 64;
    TargetView view{&target};
    device.p.color = &view;
    device.p.stages[0].shader = &ps;
    device.p.stages[1].shader = &vs;
    ps.program.id = 1;
    vs.program.id = 2;
    device.p.topology = 4;
    device.p.viewport.Width = device.p.viewport.Height = 64;
    device.p.viewport.MaxDepth = 1;
    static U draws;
    device.p.system = nullptr;
    device.p.submit = [](void *, const Draw &packet) -> HRESULT {
      if (packet.count != 3 || packet.target != 4 || packet.cull != 3)
        return E_FAIL;
      ++draws;
      return S_OK;
    };
    ext.pfnDraw(dh, 3, 0);
    if (forced > 1) {
      CHECK(status == E_NOTIMPL && !draws && site != siteHash("operator()",121));
      return 0x2200;
    }
    CHECK(!status && draws == 1);
    device.p.stages[0].shader = device.p.stages[1].shader = nullptr;
    device.p.color = nullptr;
    device.p.submit = nullptr;
    device.p.system = &device.scratch;
  }
  ext.pfnDestroyRasterizerState(dh, {raster});
  CHECK(!status && !device.s.forcedSamples && !device.p.raster);
}
static Texture images[8]{};
static DXGI_DDI_PRESENT_MULTIPLANE_OVERLAY layers[8]{};
for (U j = 0; j < 2; j++) {
  auto &t = images[j];
  t.owner = HANDLE(2);
  t.runtime = HANDLE(ULONG_PTR(10 + j));
  t.width = 1440;
  t.height = 3200;
  t.pitch = 5760;
  t.allocation = 8 - j;
  t.format = DXGI_FORMAT_B8G8R8A8_UNORM;
  auto &l = layers[j];
  l.LayerIndex = j;
  l.Enabled = TRUE;
  l.hResource = reinterpret_cast<DXGI_DDI_HRESOURCE>(&t);
  auto &attr = l.PlaneAttributes;
  attr.Rotation = DXGI_DDI_MODE_ROTATION_IDENTITY;
  attr.SrcRect = j ? RECT{0, 0, 1440, 3200} : RECT{0, 0, 576, 40};
  attr.DstRect = attr.ClipRect = j ? attr.SrcRect : RECT{432, 1580, 1008, 1620};
  if (!j)
    attr.Blend = DXGI_DDI_MULTIPLANE_OVERLAY_BLEND_ALPHABLEND;
}
DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY args{};
args.hDevice = id;
args.pDXGIContext = HANDLE(9);
args.FlipInterval = DXGI_DDI_FLIP_INTERVAL_ONE;
args.PresentPlaneCount = 2;
args.pPresentPlanes = layers;
auto submit = display.pfnPresentMultiplaneOverlay;
if(fixture[0]==42){
  const U w=fixture[1]==1?1080:fixture[1]==2?720:1440,h=w*20/9;
  const U full=fixture[2]&1;
  for(U j=0;j<2;++j){
    auto &t=images[j];
    t.width=w; t.height=h; t.pitch=(4*w+63)&~63u;
    auto &a=layers[j].PlaneAttributes;
    a.SrcRect=a.DstRect=a.ClipRect={0,0,LONG(w),LONG(h)};
  }
  auto direct=[&](){
    BOOL enabled=FALSE;
    ext.pfnCheckDirectFlipSupport(dh,{images},{images+1},0,&enabled);
    return !!enabled;
  };
  if(!fixture[3])CHECK(direct());
  auto &desk=images[full];
  auto &back=layers[1-full].PlaneAttributes;
  auto &other=images[1-full];
  other.width=288;other.height=192;other.pitch=1152;
  back.SrcRect={0,0,288,192};back.DstRect=back.ClipRect={24,624,312,816};
  CHECK(!direct());
  if(fixture[2]&2){
    auto tmp=layers[0]; layers[0]=layers[1]; layers[1]=tmp;
    // Preserve Z order while presenting the array in reverse.
    images[0].allocation=7;images[1].allocation=8;
  }
  auto &target=layers[(fixture[2]&2)?1-full:full].PlaneAttributes;
  if(fixture[3])return submit(&args);
  target.ClipRect.bottom--;
  CHECK(FAILED(submit(&args)) && !calls);
  ++target.ClipRect.bottom;
  desk.pitch+=64;
  CHECK(FAILED(submit(&args)) && !calls);
  desk.pitch-=64;
  desk.mapped=true;
  CHECK(FAILED(submit(&args)) && !calls);
  desk.mapped=false;
  desk.owner=HANDLE(12);
  CHECK(FAILED(submit(&args)) && !calls);
  desk.owner=HANDLE(2);
  CHECK(!submit(&args) && calls==1);
  ext.pfnDestroyDevice(dh);
  CHECK(!table.pfnCloseAdapter(a));
  return 0;
}
if (fixture[0]==35) {
  for(U i=2;i<8;i++){
    images[i]=images[0];
    images[i].allocation=8-i;
    layers[i]=layers[0];
    layers[i].hResource=reinterpret_cast<DXGI_DDI_HRESOURCE>(&images[i]);
    layers[i].LayerIndex=i;
    layers[i].PlaneAttributes.DstRect.top+=80*i;
    layers[i].PlaneAttributes.DstRect.bottom+=80*i;
    layers[i].PlaneAttributes.ClipRect=layers[i].PlaneAttributes.DstRect;
  }
  layers[7].PlaneAttributes.Blend={};
  layers[2].PlaneAttributes.DstRect.right-=128;
  layers[2].PlaneAttributes.ClipRect=layers[2].PlaneAttributes.DstRect;
  layers[3].PlaneAttributes.Rotation=DXGI_DDI_MODE_ROTATION_ROTATE180;
  args.PresentPlaneCount=8;
  CHECK(!submit(&args) && calls==1);
  // DDI callbacks must propagate a valid NV12 layer, then reject a
  // fractional chroma crop, full-range YUV and unsupported rotations.
  auto &y=layers[4].PlaneAttributes;
  images[4].format=DXGI_FORMAT_NV12;images[4].pitch=1536;
  y.Blend={};y.YCbCrFlags=3;
  CHECK(!submit(&args) && calls==2);
  ++y.SrcRect.left;
  CHECK(FAILED(submit(&args)) && calls==2);
  --y.SrcRect.left;y.YCbCrFlags=2;
  CHECK(FAILED(submit(&args)) && calls==2);
  y.YCbCrFlags=1;y.Rotation=DXGI_DDI_MODE_ROTATION_ROTATE90;
  CHECK(FAILED(submit(&args)) && calls==2);
  y.YCbCrFlags=0;images[4].format=DXGI_FORMAT_R8G8B8A8_UNORM;
  images[4].width=960;images[4].height=544;images[4].pitch=3840;y.SrcRect={0,0,40,544};
  CHECK(!submit(&args) && calls==3);
  y.Rotation=DXGI_DDI_MODE_ROTATION_ROTATE270;
  CHECK(!submit(&args) && calls==4);
  layers[7].LayerIndex=8;
  CHECK(FAILED(submit(&args)) && calls==4);
  layers[7].LayerIndex=7;
  args.PresentPlaneCount=9;
  CHECK(FAILED(submit(&args)) && calls==4);
  args.PresentPlaneCount=8;
  layers[5].LayerIndex=3;
  CHECK(FAILED(submit(&args)) && calls==4);
  layers[5].LayerIndex=5;
  images[4].allocation=images[0].allocation;
  CHECK(FAILED(submit(&args)) && calls==4);
  images[4].allocation=4;
  layers[2].PlaneAttributes.ClipRect.right--;
  CHECK(FAILED(submit(&args)) && calls==4);
  layers[2].PlaneAttributes.ClipRect=layers[2].PlaneAttributes.DstRect;
  // Actual G267 NV12 input, padded pitch and centered video destinations.
  images[4].format=DXGI_FORMAT_NV12;
  images[4].width=1920;images[4].height=1080;images[4].pitch=2048;
  y.Rotation=DXGI_DDI_MODE_ROTATION_IDENTITY;
  y.YCbCrFlags=3;
  y.SrcRect={0,0,1920,1080};
  const LONG widths[]={960,1280,1408,480,478};
  const LONG heights[]={540,720,792,270,270};
  for(U i=0;i<5;i++){
    LONG w=widths[i],h=heights[i],x=(1440-w)/2,y0=(3200-h)/2;
    y.DstRect=y.ClipRect={x,y0,x+w,y0+h};
    const float limit=group.MultiplaneOverlayGroupCaps.MaxShrinkFactor;
    const bool allowed=w>=1920*limit && h>=1080*limit;
    CHECK(allowed==(i<4));
    const auto prior=calls;
    const HRESULT result=submit(&args);
    CHECK(allowed ? (!result && calls==prior+1) : (FAILED(result) && calls==prior));
  }
  ext.pfnDestroyDevice(dh);
  CHECK(!table.pfnCloseAdapter(a));
  return 0;
}
if (fixture[0] == 33 || fixture[0] == 34) {
  // G232's first captured rejection was a partial opaque layer 1.
  // Pair it with a synthetic native alpha layer 0.
  images[1].width = 1152;
  images[1].height = 2368;
  images[1].pitch = 4608;
  auto &front = layers[0].PlaneAttributes;
  auto &back = layers[1].PlaneAttributes;
  front.SrcRect = front.DstRect = front.ClipRect = {0, 0, 1440, 3200};
  back.SrcRect = {0, 0, 1152, 2368};
  back.DstRect = back.ClipRect = {144, 416, 1296, 2784};
  front.ClipRect.bottom--;
  CHECK(FAILED(submit(&args)) && !calls);
  front.ClipRect.bottom++;
  back.Blend = DXGI_DDI_MULTIPLANE_OVERLAY_BLEND_ALPHABLEND;
  CHECK(FAILED(submit(&args)) && !calls);
  back.Blend = {};
  if (fixture[0] == 34) {
    args.PresentPlaneCount = 1;
    args.pPresentPlanes = &layers[1];
    oneExpected = 8;
    // The kernel owns Z-order for a lone delta. Reject a malformed layer here.
    layers[1].LayerIndex = 8;
    CHECK(FAILED(submit(&args)) && !calls);
    layers[1].LayerIndex = 1;
    HRESULT delta = submit(&args);
    if (FAILED(delta))
      return delta;
    CHECK(calls == 1);
    args.pPresentPlanes = layers;
    oneExpected = 9;
    CHECK(!submit(&args) && calls == 2);
    args.pPresentPlanes = &layers[1];
    layers[1].Enabled = FALSE;
    oneExpected = 1;
    CHECK(!submit(&args) && calls == 3);
    ext.pfnDestroyDevice(dh);
    CHECK(!table.pfnCloseAdapter(a));
    return 0;
  }
  HRESULT hr = submit(&args);
  CHECK(calls == (SUCCEEDED(hr) ? 1u : 0u));
  ext.pfnDestroyDevice(dh);
  CHECK(!table.pfnCloseAdapter(a));
  return hr;
}
CHECK(!submit(&args) && calls == 1);
images[0].mapped = true;
CHECK(FAILED(submit(&args)));
images[0].mapped = false;
images[0].allocation = 7;
CHECK(FAILED(submit(&args)));
images[0].allocation = 8;
layers[0].PlaneAttributes.SrcRect.bottom += 200;
CHECK(FAILED(submit(&args)));
layers[0].PlaneAttributes.SrcRect.bottom -= 200;
layers[0].LayerIndex = 1;
CHECK(FAILED(submit(&args)));
layers[0].LayerIndex = 0;
layers[0].Enabled = FALSE;
CHECK(!submit(&args) && calls == 2 && !status);
ext.pfnDestroyDevice(dh);
CHECK(destroyed == 1 && !device.s.context);
CHECK(!table.pfnCloseAdapter(a));
CHECK(FreeLibrary(dll));
return 0;
