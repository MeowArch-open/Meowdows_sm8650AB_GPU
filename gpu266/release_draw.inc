// Host-only extension to mpo-check's simulated Windows runtime for fixture 8.
// The shader bytecode is taken from the planes.exe embedded in the WIM.
  Layout layout{};
  layout.count = 1;
  layout.list[0] = {0,0,16,0,0};
  ext.pfnIaSetInputLayout(dh, {&layout});
  Texture vb{};
  vb.allocation = 1;
  vb.bytes = 24;
  D3D10DDI_HRESOURCE vertex{&vb};
  U stride = 8, offset = 0;
  ext.pfnIaSetVertexBuffers(dh, 0, 1, &vertex, &stride, &offset);
  device.p.topology = 4;
  t.width = 960;
  t.height = 544;
  t.owner = HANDLE(2);
  t.ubwc266 = true;
  t.pitch = 3840;
  device.p.viewport.Width = float(t.width);
  device.p.viewport.Height = float(t.height);
  device.p.viewport.MaxDepth = 1;
  bool red = fixture[1] == 61;
  bool material = fixture[1] == 3;
  Texture cb{};
  if (material) {
    cb.bytes = 512;
    cb.allocation = 7;
    D3D10DDI_HRESOURCE constants{&cb};
    U start = fixture[2] * 16, span = 16;
    bool whole = fixture[2] == 2;
    ext.pfnPsSetConstantBuffers(dh, 3, 1, &constants,
                               whole ? nullptr : &start, whole ? nullptr : &span);
    CHECK(!status);
  }
  Texture src{5,32,32,DXGI_FORMAT_R8_UNORM,false};
  src.owner = HANDLE(2);
  src.pitch = 64;
  Texture dst = src;
  dst.allocation = 6;
  TargetView srv{};
  D3D10_DDI_SAMPLER_DESC sampler{};
  static U submissions;
  device.s.render = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
    auto &op = command.ops[0];
    if (submissions++ || r->CommandLength != sizeof(command) || r->NumAllocations != 2 ||
        r->NumPatchLocations != 2 || command.magic != api || command.operations != 1 ||
        op.kind != Kind::Copy || op.to.w != 32 || op.to.h != 32 ||
        op.sx || op.sy || op.to.x || op.to.y || op.src != layer || op.dst ||
        allocations[0].hAllocation != 6 || allocations[1].hAllocation != 5)
      return E_FAIL;
    r->pNewCommandBuffer = &command;
    r->NewCommandBufferSize = sizeof(command);
    r->pNewAllocationList = allocations;
    r->pNewPatchLocationList = patches;
    r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
    return S_OK;
  };
  if (red) {
    D3D11DDIARG_CREATESHADERRESOURCEVIEW sr{};
    sr.hDrvResource = {&dst};
    sr.Format = dst.format;
    sr.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    sr.Tex2D.ArraySize = sr.Tex2D.MipLevels = 1;
    ext.pfnCreateShaderResourceView(dh, &sr, {&srv}, {});
    CHECK(!status && srv.surface==&dst);
    D3D10_DDI_SAMPLER_DESC desc{};
    desc.AddressU = desc.AddressV = desc.AddressW = D3D10_DDI_TEXTURE_ADDRESS_CLAMP;
    desc.Filter = D3D10_DDI_FILTER_MIN_MAG_MIP_POINT;
    desc.MaxAnisotropy = 1;
    desc.ComparisonFunc = D3D10_DDI_COMPARISON_NEVER;
    ext.pfnCreateSampler(dh, &desc, {&sampler}, {});
    CHECK(!status);
    ext.pfnResourceCopy(dh, {&dst}, {&src});
    CHECK(!status);
    D3D10DDI_HSAMPLER samp{&sampler};
    D3D10DDI_HSHADERRESOURCEVIEW image{&srv};
    ext.pfnPsSetSamplers(dh, 0, 1, &samp);
    ext.pfnPsSetShaderResources(dh, 127, 1, &image);
    CHECK(!status);
  }
  device.p.color = &view;
  ext.pfnDraw(dh,3,0);
  CHECK(!status && submissions == (red ? 1u : 0u));
  auto &b = device.s.commands;
  CHECK(b.list.magic == graphics && b.list.operations == 1 && b.list.resources == (red || material ? 3u : 2u));
  CHECK(b.handles[0]==4 && (material ? (b.handles[1]==7 || b.handles[2]==7) : red ? (b.handles[1]==6 || b.handles[2]==6) : b.handles[1]==1));
  static_assert(sizeof(Builder)<=4096);
  __builtin_memcpy(fixture+4096, &b, sizeof(b));
  return 0;
}
