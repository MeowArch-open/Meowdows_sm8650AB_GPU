// WDDM 1.3 DDI (still feature level 10_0) and DXGI 1.3. Copy only
// ABI-identical slots. Never reinterpret an 11.1 descriptor as 11.0.
static_assert(
    IS_DXGI_MULTIPLANE_OVERLAY_FUNCTIONS(D3DWDDM1_3_DDI_INTERFACE_VERSION, 0));
bool supported(U v) {
  return v == D3D11_0_DDI_INTERFACE_VERSION ||
         v == D3DWDDM1_3_DDI_INTERFACE_VERSION;
}
void observed(Client &c, PlaneEvent event) {
  U bit = 1u << U(event);
  if (c.planeEvents & bit)
    return;
  c.planeEvents |= bit;
  Control report{controlVersion, Action::Planes, U(event)};
  message(c, report);
}
template <U index, class T, class V> void inherit(T &dst, V src) {
  if constexpr (__is_same(T, V))
    dst = src;
  else
    slot<index>(dst);
}
template <bool pixel>
void modernShader(H h, const U *code, D3D10DDI_HSHADER out,
                  D3D10DDI_HRTSHADER rt,
                  const D3D11_1DDIARG_STAGE_IO_SIGNATURES *in) {
  auto &c = client(h);
  if (!in || in->NumInputSignatureEntries > maxIO ||
      in->NumOutputSignatureEntries > maxIO ||
      (in->NumInputSignatureEntries && !in->pInputSignature) ||
      (in->NumOutputSignatureEntries && !in->pOutputSignature))
    return fail(c.s);
  D3D10DDIARG_SIGNATURE_ENTRY inputs[maxIO], outputs[maxIO];
  auto convert = [](auto *d, auto *s, U n) {
    for (U j = 0; j < n; ++j) {
      d[j].SystemValue = s[j].SystemValue;
      d[j].Register = s[j].Register;
      d[j].Mask = s[j].Mask;
    }
  };
  convert(inputs, in->pInputSignature, in->NumInputSignatureEntries);
  convert(outputs, in->pOutputSignature, in->NumOutputSignatureEntries);
  D3D10DDIARG_STAGE_IO_SIGNATURES sig{inputs, in->NumInputSignatureEntries,
                                      outputs, in->NumOutputSignatureEntries};
  (pixel ? c.legacy.pfnCreatePixelShader
         : c.legacy.pfnCreateVertexShader)(h, code, out, rt, &sig);
}
template <auto member,U stage>
void modernCB(H h, U first, U n, const D3D10DDI_HRESOURCE *list, const U *start,
              const U *count) {
  auto &c = client(h);
  if (first > 14 || n > 14 - first)
    return fail(c.s);
  BufferRange windows[14]{};
  for(U i=0;list && i<n;++i){
    auto *t=static_cast<Texture *>(list[i].pDrvPrivate);
    if(t && (start || count) &&
       !constantRange(windows[i],t->bytes,start?start[i]:0,count?count[i]:4096))
        return fail(c.s,E_INVALIDARG);
  }
  (c.legacy.*member)(h,first,n,list);
  if(SUCCEEDED(c.s.status))
    for(U i=0;i<n;++i)c.p.stages[stage].windows[first+i]=windows[i];
}
// The runtime creates immutable states in advance. Keep all legal
// sample counts through create/set, and check the bound state at draw.
struct Raster11 {
  D3D10_DDI_RASTERIZER_DESC desc;
  U forced;
};
static_assert(__builtin_offsetof(Raster11, forced) == 40 &&
              __builtin_offsetof(D3D11_1_DDI_RASTERIZER_DESC, ForcedSampleCount) == 40 &&
              sizeof(Raster11) == sizeof(D3D11_1_DDI_RASTERIZER_DESC));
static_assert(U(PlaneEvent::Count) <= 32);

void createRaster11(H h, const D3D11_1_DDI_RASTERIZER_DESC *in,
                    D3D10DDI_HRASTERIZERSTATE out, D3D10DDI_HRTRASTERIZERSTATE rt) {
  auto &c = client(h);
  auto state = static_cast<Raster11 *>(out.pDrvPrivate);
  if (!state)
    return fail(c.s);
  D3D10_DDI_RASTERIZER_DESC desc{};
  U count = 0;
  if (in) {
    count = in->ForcedSampleCount;
    PlaneEvent event;
    switch (count) {
    case 0: event = PlaneEvent::Raster0; break;
    case 1: event = PlaneEvent::Raster1; break;
    case 2: event = PlaneEvent::Raster2; break;
    case 4: event = PlaneEvent::Raster4; break;
    case 8: event = PlaneEvent::Raster8; break;
    case 16: event = PlaneEvent::Raster16; break;
    default:
      observed(c, PlaneEvent::RasterInvalid);
      return fail(c.s);
    }
    observed(c, event);
    memcpy(&desc, in, sizeof desc);
  } else {
    // Defensive treatment of an absent descriptor as D3D's default.
    // Record it separately from an explicit zero-sample override.
    observed(c, PlaneEvent::RasterDefault);
    desc.FillMode = D3D10_DDI_FILL_SOLID;
    desc.CullMode = D3D10_DDI_CULL_BACK;
    desc.DepthClipEnable = TRUE;
  }
  c.legacy.pfnCreateRasterizerState(h, &desc, {&state->desc}, rt);
  if (SUCCEEDED(c.s.status))
    state->forced = count;
}

void modern(D3DWDDM1_3DDI_DEVICEFUNCS &f, D3D11DDI_DEVICEFUNCS &old) {
  static_assert(sizeof(f) == 164 * sizeof(void *));
#define ZORN_MODERN
#include <slots.inc>
#undef ZORN_MODERN
  f.pfnCheckFormatSupport = [](H h, DXGI_FORMAT fmt, U *out) {
    auto &c = client(h);
    c.legacy.pfnCheckFormatSupport(h, fmt, out);
    if (c.overlay && (fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_R8G8B8A8_UNORM || fmt==DXGI_FORMAT_NV12))
      *out |= D3D11_1DDI_FORMAT_SUPPORT_MULTIPLANE_OVERLAY;
  };
  f.pfnRelocateDeviceFuncs = [](H, D3DWDDM1_3DDI_DEVICEFUNCS *) {};
  f.pfnFlush = [](H h, U flags) -> BOOL {
    auto &c = client(h);
    if ((flags & D3D11_1DDI_FLUSH_UNLESS_NO_COMMANDS) &&
        !c.s.commands.list.operations)
      return FALSE;
    c.legacy.pfnFlush(h);
    return SUCCEEDED(c.s.status);
  };
  f.pfnCalcPrivateShaderSize = [](H h, const U *code,
                                  const D3D11_1DDIARG_STAGE_IO_SIGNATURES *) {
    return client(h).legacy.pfnCalcPrivateShaderSize(h, code, nullptr);
  };
  f.pfnCreateVertexShader = modernShader<false>;
  f.pfnCreatePixelShader = modernShader<true>;
#define ZORN_CB(name,id) f.name = modernCB<&D3D11DDI_DEVICEFUNCS::name,id>
  ZORN_CB(pfnVsSetConstantBuffers,U(Stage::Vertex));
  ZORN_CB(pfnPsSetConstantBuffers,U(Stage::Pixel));
  ZORN_CB(pfnGsSetConstantBuffers,Pipeline::Geometry);
  ZORN_CB(pfnDsSetConstantBuffers,Pipeline::Domain);
  ZORN_CB(pfnHsSetConstantBuffers,Pipeline::Hull);
  ZORN_CB(pfnCsSetConstantBuffers,Pipeline::Compute);
#undef ZORN_CB
  f.pfnCalcPrivateBlendStateSize = [](H h, const D3D11_1_DDI_BLEND_DESC *) {
    return client(h).legacy.pfnCalcPrivateBlendStateSize(h, nullptr);
  };
  f.pfnCreateBlendState = [](H h, const D3D11_1_DDI_BLEND_DESC *in,
                             D3D10DDI_HBLENDSTATE out,
                             D3D10DDI_HRTBLENDSTATE rt) {
    if (!in)
      return fail(client(h).s);
    D3D10_1_DDI_BLEND_DESC b{};
    b.AlphaToCoverageEnable = in->AlphaToCoverageEnable;
    b.IndependentBlendEnable = in->IndependentBlendEnable;
    for (U i = 0; i < (in->IndependentBlendEnable ? 8u : 1u); ++i) {
      auto &v = in->RenderTarget[i];
      if (v.LogicOpEnable)
        return fail(client(h).s, E_NOTIMPL);
      b.RenderTarget[i] = {v.BlendEnable,   v.SrcBlend,
                           v.DestBlend,     v.BlendOp,
                           v.SrcBlendAlpha, v.DestBlendAlpha,
                           v.BlendOpAlpha,  v.RenderTargetWriteMask};
    }
    client(h).legacy.pfnCreateBlendState(h, &b, out, rt);
  };
  f.pfnCalcPrivateRasterizerStateSize =
      [](H, const D3D11_1_DDI_RASTERIZER_DESC *) { return sizeof(Raster11); };
  f.pfnCreateRasterizerState = createRaster11;
  f.pfnSetRasterizerState = [](H h, D3D10DDI_HRASTERIZERSTATE v) {
    auto &c = client(h);
    auto state = static_cast<const Raster11 *>(v.pDrvPrivate);
    c.legacy.pfnSetRasterizerState(h, v);
    c.s.forcedSamples = state ? state->forced : 0;
    if (c.s.forcedSamples)
      observed(c, c.s.forcedSamples == 1 ? PlaneEvent::Bind1 : PlaneEvent::BindMulti);
  };
  f.pfnDestroyRasterizerState = [](H h, D3D10DDI_HRASTERIZERSTATE v) {
    auto &c = client(h);
    c.legacy.pfnDestroyRasterizerState(h, v);
    if (!c.p.raster)
      c.s.forcedSamples = 0;
  };
  f.pfnDefaultConstantBufferUpdateSubresourceUP =
      f.pfnResourceUpdateSubresourceUP =
          [](H h, D3D10DDI_HRESOURCE r, U sub, const D3D10_DDI_BOX *box,
             const void *data, U pitch, U depth, U) {
            client(h).legacy.pfnResourceUpdateSubresourceUP(h, r, sub, box,
                                                            data, pitch, depth);
          };
  f.pfnResourceCopyRegion = [](H h, D3D10DDI_HRESOURCE dst, U sub, U x, U y,
                               U z, D3D10DDI_HRESOURCE src, U srcSub,
                               const D3D10_DDI_BOX *box, U) {
    client(h).legacy.pfnResourceCopyRegion(h, dst, sub, x, y, z, src, srcSub,
                                           box);
  };
  f.pfnDiscard = [](H, D3D11DDI_HANDLETYPE, void *, const D3D10_DDI_RECT *, U) {
  };
  f.pfnAssignDebugBinary = [](H, D3D10DDI_HSHADER, U, const void *) {};
  f.pfnDynamicConstantBufferMapNoOverwrite =
      old.pfnDynamicIABufferMapNoOverwrite;
  f.pfnCheckDirectFlipSupport = [](H h, D3D10DDI_HRESOURCE a,
                                   D3D10DDI_HRESOURCE b, U flags, BOOL *out) {
    if (!out)
      return;
    *out = FALSE;
    if (flags)
      return;
    D3D10DDI_HRESOURCE input[] = {a, b};
    U w=0,hgt=0;
    for (auto r : input) {
      auto t = static_cast<Texture *>(r.pDrvPrivate);
      if (!t || t->owner != client(h).s.runtime || !g266::outputSize(t->width,t->height) ||
          t->format != DXGI_FORMAT_B8G8R8A8_UNORM || t->pitch != g266::strideFor(t->width) ||
          t->mapped || t->bytes || t->levels!=1 || !t->allocation ||
          (w && (w!=t->width || hgt!=t->height)))
        return;
      w=t->width; hgt=t->height;
    }
    *out = TRUE;
  };
  f.pfnCheckMultisampleQualityLevels = [](H h, DXGI_FORMAT fmt, U n, U flags,
                                          U *out) {
    if (flags) {
      if (out)
        *out = 0;
      return;
    }
    client(h).legacy.pfnCheckMultisampleQualityLevels(h, fmt, n, out);
  };
  f.pfnClearView = clearView;
  slot<156>(f.pfnUpdateTileMappings);
  slot<157>(f.pfnCopyTileMappings);
  slot<158>(f.pfnCopyTiles);
  slot<159>(f.pfnUpdateTiles);
  slot<160>(f.pfnTiledResourceBarrier);
  slot<161>(f.pfnGetMipPacking);
  slot<162>(f.pfnResizeTilePool);
  f.pfnSetMarker = [](H) {};
  f.pfnSetMarkerMode = [](H, D3DWDDM1_3DDI_MARKER_TYPE, U) {};
}

bool plane12(Client &c, Texture *t,
             const DXGI_DDI_MULTIPLANE_OVERLAY_ATTRIBUTES &a, bool fullscreen, bool bottom) {
  bool video=t && t->format==DXGI_FORMAT_NV12;
  bool quarter=a.Rotation==DXGI_DDI_MODE_ROTATION_ROTATE90 || a.Rotation==DXGI_DDI_MODE_ROTATION_ROTATE270;
  if (!t || t->owner != c.s.runtime || t->mapped || t->bytes ||
      t->levels != 1 || !t->width || !t->height || t->width > 1920 ||
      t->height > 3200 || t->pitch < t->width * (video?1u:4u) || (t->pitch & 63) ||
      Fence(t->pitch) * t->height > 1440 * 3200 * 4 ||
      (t->format != DXGI_FORMAT_B8G8R8A8_UNORM && t->format != DXGI_FORMAT_R8G8B8A8_UNORM && !video) || a.Flags ||
      a.VideoFrameFormat || a.StereoFormat || a.StereoFlipMode ||
      (video ? (a.Blend || (a.YCbCrFlags!=1 && a.YCbCrFlags!=3)) : a.YCbCrFlags!=0) ||
      (!quarter && a.Rotation != DXGI_DDI_MODE_ROTATION_IDENTITY && a.Rotation != DXGI_DDI_MODE_ROTATION_ROTATE180) ||
      U(a.Blend) > 1)
    return false;
  auto &s = a.SrcRect;
  auto &d = a.DstRect;
  auto &r = a.ClipRect;
  if (s.left < 0 || s.top < 0 || s.right <= s.left || s.bottom <= s.top ||
      U(s.right) > t->width || U(s.bottom) > t->height || d.left < 0 ||
      d.top < 0 || d.right <= d.left || d.bottom <= d.top || d.right > 1440 ||
      d.bottom > 3200 ||  r.left < d.left ||
      r.top < d.top || r.right > d.right || r.bottom > d.bottom ||
      r.right <= r.left || r.bottom <= r.top)
    return false;
  auto sw = s.right - s.left, sh = s.bottom - s.top;
  auto dw = d.right - d.left, dh = d.bottom - d.top;
  if(video && ((s.left|s.top|sw|sh|t->width|t->height)&1))return false;
  g266::Crop cropped{U(s.left),U(s.top),U(sw),U(sh)};
  if(!g266::cropPlane(cropped,U(dw),U(dh),
      {U(r.left-d.left),U(r.top-d.top),U(r.right-r.left),U(r.bottom-r.top)},
      U(a.Rotation)-1,video))return false;
  if(quarter) {
    if(fullscreen || t->format!=DXGI_FORMAT_R8G8B8A8_UNORM || cropped.h>1088 ||
       t->width<256 || t->height<128 || t->width%16 || t->pitch!=4*t->width ||
       (!t->ubwc266 && (t->width%64 || t->height%32)))return false;
    auto tmp=sw;sw=sh;sh=tmp;
  }
  if ((sw!=dw || sh!=dh) && (fullscreen || sw>4*dw || sh>4*dh || dw>20*sw || dh>20*sh)) return false;
  if (bottom && a.Blend)
    return false;
  return !fullscreen || (a.Rotation==DXGI_DDI_MODE_ROTATION_IDENTITY && t->format==DXGI_FORMAT_B8G8R8A8_UNORM && g266::outputSize(t->width,t->height) &&
                         t->pitch==g266::strideFor(t->width) && !r.left && !r.top &&
                         U(r.right)==t->width && U(r.bottom)==t->height);
}
HRESULT submitPlanes(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *r) {
  if (!r || !r->hDevice || !r->pPresentPlanes || !r->PresentPlaneCount)
    return E_INVALIDARG;
  auto &c = *reinterpret_cast<Client *>(r->hDevice);
  observed(c, PlaneEvent::Submit);
  auto reject = [&](PlaneEvent why) {
    observed(c, why);
    observed(c, PlaneEvent::Unsupported);
    return DXGI_ERROR_UNSUPPORTED;
  };
  observed(c, PlaneEvent::Check);
  if (!c.overlay || r->VidPnSourceId || r->PresentPlaneCount > 8 ||
      r->FlipInterval != DXGI_DDI_FLIP_INTERVAL_ONE)
    return reject(PlaneEvent::FlipFlags);
  DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb{};
  cb.pDXGIContext = r->pDXGIContext;
  cb.hContext = c.s.context;
  cb.AllocationInfoCount = r->PresentPlaneCount;
  U enabled = 0, seen = 0;
  for (U i = 0; i < r->PresentPlaneCount; i++) {
    auto &p = r->pPresentPlanes[i];
    if (p.LayerIndex >= 8 || (seen & (1u << p.LayerIndex)))
      return reject(PlaneEvent::LayerIndex);
    seen |= 1u << p.LayerIndex;
    if (p.Enabled)
      enabled |= 1u << p.LayerIndex;
  }
  // DXGI may submit a single changed layer of a negotiated pair.
  // Only the miniport owns the latched counterpart and can validate
  // the complete composition. No empty two-layer frame is advertised.
  const bool delta = r->PresentPlaneCount == 1;
  if (!enabled && !delta)
    return reject(PlaneEvent::Empty);
  U full = desktopPlane(r->pPresentPlanes, r->PresentPlaneCount, enabled);
  static_assert(D3DDDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS>=8);
  // A multi-layer update can also be a delta. Only the KMD has all pins.
  bool pair=r->PresentPlaneCount==2 && seen==3;
  // A cropped foreground can end at a smaller mode's bottom right.
  // Prefer the larger complete desktop. Do not classify a partial delta
  // or a clipped full-size allocation as a smaller desktop.
  if(pair && enabled==3 && full==0){
    auto &back=r->pPresentPlanes[r->pPresentPlanes[0].LayerIndex==1?0:1];
    auto &front=r->pPresentPlanes[r->pPresentPlanes[0].LayerIndex==0?0:1];
    auto covers=[&](const DXGI_DDI_PRESENT_MULTIPLANE_OVERLAY &p)->U {
      auto t=resource(&c,p.hResource);
      auto &a=p.PlaneAttributes;
      auto &clip=a.ClipRect;
      return t && g266::outputSize(t->width,t->height) && !clip.left && !clip.top &&
        U(clip.right)==t->width && U(clip.bottom)==t->height ? t->width:0;
    };
    U backWidth=covers(back);
    if(backWidth && backWidth>=covers(front))full=1;
  }
  for (U i = 0; i < r->PresentPlaneCount; i++) {
    auto &p = r->pPresentPlanes[i];
    if (!p.Enabled)
      continue;
    auto t = resource(&c, p.hResource);
    if (p.SubResourceIndex ||
        !plane12(c, t, p.PlaneAttributes, pair && p.LayerIndex == full,
                 pair && p.LayerIndex == 1) || !t->allocation)
      return reject(PlaneEvent::PlaneShape);
    for (U j=0;j<i;j++)
      if (r->pPresentPlanes[j].Enabled && cb.AllocationInfo[j].PresentAllocation==t->allocation)
        return reject(PlaneEvent::Duplicate);
    if(pair && p.LayerIndex==full && g266::small(t->width,t->height))
      observed(c, t->width==720 ? PlaneEvent::Desktop720 : PlaneEvent::Desktop1080);
    cb.AllocationInfo[i].PresentAllocation = t->allocation;
  }
  observed(c, PlaneEvent::Supported);
  if (!drain(c.s))
    return c.s.status;
  observed(c, PlaneEvent::Forward);
  HRESULT status = c.overlay(c.s.runtime, &cb);
  if (SUCCEEDED(status))
    observed(c, PlaneEvent::Accepted);
  else observed(c, PlaneEvent::CallbackFailure);
  return status;
}
// Validate all resources before the first state change. Each Texture here
// owns one allocation on this device. Keep the original order for pDiscarded.
template<class Arg> HRESULT changeOffer(Arg *r) {
  if (!r || !r->hDevice || !r->Resources || !r->pResources)
    return E_INVALIDARG;
  auto c = reinterpret_cast<Client *>(r->hDevice);
  if (!c->offer || !c->reclaim)
    return DXGI_ERROR_UNSUPPORTED;
  for (U i = 0; i < r->Resources; ++i) {
    auto t = resource(c, r->pResources[i]);
    if (!t || t->mapped)
      return E_INVALIDARG;
  }
  auto &s = c->s;
  constexpr bool offering = __is_same(Arg, DXGI_DDI_ARG_OFFERRESOURCES);
  if constexpr (offering) {
    if (!drain(s))
      return s.status;
  } else {
    HRESULT hr = ensurePaging(s, false);
    if (FAILED(hr))
      return hr;
  }
  constexpr U capacity = 64;
  D3DKMT_HANDLE list[capacity];
  for (U first = 0; first < r->Resources;) {
    const U left = r->Resources - first;
    const U count = left < capacity ? left : capacity;
    for (U i = 0; i < count; ++i)
      list[i] = resource(c, r->pResources[first + i])->allocation;
    HRESULT hr;
    if constexpr (offering) {
      D3DDDICB_OFFERALLOCATIONS args{nullptr, list, count, r->Priority};
      hr = c->offer(s.runtime, &args);
    } else {
      // The old callback passes a null paging object to VidMm. Use the
      // device queue, not an hDevice or a raw GPU virtual address.
      D3DDDICB_RECLAIMALLOCATIONS2 args{};
      args.PagingQueue = c->p.paging.queue;
      args.NumAllocations = count;
      args.HandleList = list;
      args.pDiscarded = r->pDiscarded ? r->pDiscarded + first : nullptr;
      hr = c->reclaim(s.runtime, &args);
      if (hr == E_PENDING || (hr == S_OK && args.PagingFenceValue))
        hr = waitPaging(s, args.PagingFenceValue, false);
    }
    if (hr != S_OK)
      return hr;
    first += count;
  }
  return S_OK;
}
void present13(DXGI1_3_DDI_BASE_FUNCTIONS &f) {
  DXGI1_1_DDI_BASE_FUNCTIONS old{};
  presentation(old);
  static_assert(__builtin_offsetof(DXGI1_3_DDI_BASE_FUNCTIONS, pfnBlt1) ==
                sizeof(old));
  memcpy(&f, &old, sizeof(old));
  f.pfnBlt1 = [](DXGI_DDI_ARG_BLT1 *r) -> HRESULT {
      return dxResult<DxSlot::Blt1>(r, [&]() -> HRESULT {
        auto src = r ? resource(reinterpret_cast<Client *>(r->hDevice), r->hSrcResource) : nullptr;
        return src ? blit(*r, *src, r->SrcLeft, r->SrcTop, r->SrcRight, r->SrcBottom) : E_INVALIDARG;
      }());
  };
  f.pfnOfferResources = [](DXGI_DDI_ARG_OFFERRESOURCES *r) -> HRESULT {
    return dxResult<DxSlot::Offer>(r, changeOffer(r));
  };
  f.pfnReclaimResources = [](DXGI_DDI_ARG_RECLAIMRESOURCES *r) -> HRESULT {
    return dxResult<DxSlot::Reclaim>(r, changeOffer(r));
  };
  f.pfnGetMultiplaneOverlayCaps =
      [](DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *r) -> HRESULT {
    if (!r || !r->hDevice || r->VidPnSourceId)
      return E_INVALIDARG;
    auto &c = *reinterpret_cast<Client *>(r->hDevice);
    observed(c, PlaneEvent::Caps);
    r->MultiplaneOverlayCaps = {c.overlay ? 8u : 1u, 1};
    return S_OK;
  };
  f.pfnGetMultiplaneOverlayGroupCaps =
      [](DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *r) -> HRESULT {
    if (!r || !r->hDevice || r->VidPnSourceId || r->GroupIndex)
      return E_INVALIDARG;
    auto &c = *reinterpret_cast<Client *>(r->hDevice);
    // DXGI expresses both factors as destination / source. The DPU
    // accepts src <= 4*dst and dst <= 20*src, including both endpoints.
    r->MultiplaneOverlayGroupCaps = {
        c.overlay ? 8u : 1u, 20.f, 1.f / 4.f,
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB | DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_BILINEAR_FILTER |
        DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_ROTATION | DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_YUV, 0};
    return S_OK;
  };
  // Under DXGI 1.3 the OS uses the kernel check callback. The two
  // reserved slots do not have DXGI 1.2's function signatures.
  f.pfnReserved1 = nullptr;
  f.pfnReserved2 = nullptr;
  f.pfnPresentMultiplaneOverlay = submitPlanes;
  registerPresentation(f);
  f.pfnCheckPresentDurationSupport =
      [](DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *r) -> HRESULT {
    if (!r || r->VidPnSourceId)
      return E_INVALIDARG;
    r->ClosestSmallerDuration = r->ClosestLargerDuration = 0;
    return S_OK;
  };
}
