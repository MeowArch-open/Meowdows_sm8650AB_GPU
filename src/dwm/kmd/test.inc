// Runs through the actual KMD function table without linking hardware access.
static U testMiniport() {
    using namespace zorn::desktop::mini;
    static Node n{};
    static DRIVER_INITIALIZATION_DATA f{};
    registerCaps(f);
    registerModes(f);
    CHECK(f.DxgkDdiCollectDbgInfo && f.DxgkDdiGetScanLine);
    static ULONG regs[1024]{};
    DXGKARG_GETSCANLINE line{};
    CHECK(f.DxgkDdiGetScanLine(&n, &line) == STATUS_DEVICE_NOT_READY);
    n.bus.base[screen::iface] = regs;
    regs[0x294 / 4] = height;
    const U samples[] = {0, 1, 3199, 3200, 3210};
    for (U local : samples) {
        regs[0x298 / 4] = 0x12340000u + height + local;
        CHECK(!f.DxgkDdiGetScanLine(&n, &line) && line.InVerticalBlank == (local >= height) &&
              line.ScanLine == (local >= height ? 0 : local));
    }
    line.VidPnTargetId = 1;
    CHECK(f.DxgkDdiGetScanLine(&n, &line) == STATUS_INVALID_PARAMETER);
    n.bus.base[screen::iface] = nullptr;
    U guard[5] = {0, 0, 0, 0xdeadbeef, 0};
    DXGKARG_COLLECTDBGINFO dbg{};
    dbg.Reason = 0x117;
    dbg.BufferSize = 3 * sizeof(U);
    dbg.pBuffer = guard;
    n.trace.version = 280;
    CHECK(!f.DxgkDdiCollectDbgInfo(&n, &dbg) && guard[0] == 0x3338315a &&
          guard[1] == dbg.Reason && guard[2] == 280 && guard[3] == 0xdeadbeef);
    dbg.BufferSize = 1;
    CHECK(f.DxgkDdiCollectDbgInfo(&n, &dbg) == STATUS_BUFFER_TOO_SMALL);
    DXGKARG_QUERYADAPTERINFO q{};
    q.Type = DXGKQAITYPE_DRIVERCAPS;
    DXGK_DRIVERCAPS caps{};
    q.pOutputData = &caps;
    q.OutputDataSize = sizeof caps;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q));
    CHECK(n.trace.queries == 1 && n.startup.query[0].type == q.Type &&
          n.startup.query[0].outputSize == sizeof caps && !n.startup.query[0].result);
    CHECK(caps.SupportSmoothRotation);
    DXGKARG_QUERYVIDPNHWCAPABILITY hw{};
    CHECK(!f.DxgkDdiQueryVidPnHWCapability(&n,&hw) && hw.VidPnHWCaps.DriverRotation &&
          hw.VidPnHWCaps.DriverScaling);
    DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH update{};
    auto &tr=update.VidPnPresentPathInfo.ContentTransformation;
    tr.Scaling=D3DKMDT_VPPS_IDENTITY;
    for(U k=1;k<=4;k++){
        tr.Rotation=D3DKMDT_VIDPN_PRESENT_PATH_ROTATION(1+k%4);
        CHECK(!f.DxgkDdiUpdateActiveVidPnPresentPath(&n,&update) &&
              U(n.scheduler.orientation)==k%4);
        tr.Rotation=D3DKMDT_VPPR_IDENTITY_OFFSET90;
        CHECK(f.DxgkDdiUpdateActiveVidPnPresentPath(&n,&update)==STATUS_GRAPHICS_INVALID_VIDPN_PRESENT_PATH &&
              U(n.scheduler.orientation)==k%4);
    }
    CHECK(caps.WDDMVersion == DXGKDDI_WDDMv2 && caps.FlipCaps.FlipOnVSyncMmIo &&
          caps.FlipCaps.FlipIndependent && caps.SupportDirectFlip &&
          !caps.MemoryManagementCaps.VirtualAddressingSupported);
    U index = 0;
    q.pInputData = &index;
    q.InputDataSize = sizeof index;
    q.Type = DXGKQAITYPE_PHYSICALADAPTERCAPS;
    alignas(8) U physical[7]{};
    physical[5] = physical[6] = 0xdeadbeef;
    q.pOutputData = physical;
    q.OutputDataSize = 19;
    CHECK(f.DxgkDdiQueryAdapterInfo(&n, &q) == STATUS_BUFFER_TOO_SMALL && !physical[0]);
    q.OutputDataSize = 20;
    CHECK(f.DxgkDdiQueryAdapterInfo(&n, &q) == STATUS_DEVICE_NOT_READY && !physical[0]);
    n.os.DeviceHandle = reinterpret_cast<HANDLE>(ULONG_PTR(0x12345678abcdef00ULL));
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && physical[0] == 1 &&
          physical[2] == 0xabcdef00 && physical[3] == 0x12345678 &&
          !physical[4] && physical[5] == 0xdeadbeef);
    index = 1;
    CHECK(f.DxgkDdiQueryAdapterInfo(&n, &q) == STATUS_INVALID_PARAMETER);
    index = 0;
    q.OutputDataSize = 24;
    n.os.DeviceHandle = &index;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && !physical[5] && physical[6] == 0xdeadbeef);
    HANDLE returned{};
    RtlCopyMemory(&returned, &physical[2], sizeof returned);
    CHECK(returned == &index && returned != &n);
    q.OutputDataSize = 4;
    q.Type = DXGKQAITYPE_HISTORYBUFFERPRECISION;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && physical[0] == 64);
    q.InputDataSize = 0;
    q.pInputData = nullptr;
    q.Type = DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && !physical[0]);
    physical[0] = 1;
    q.Type = DXGKQAITYPE_64BITONLYCAPS;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && !physical[0]);
    q.Type = DXGKQAITYPE_QUERYSEGMENT4;
    DXGK_QUERYSEGMENTOUT4 list{};
    q.pOutputData = &list;
    q.OutputDataSize = sizeof list;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && list.NbSegment == 1);
    DXGK_SEGMENTDESCRIPTOR4 desc{};
    list.pSegmentDescriptor = reinterpret_cast<BYTE *>(&desc);
    list.SegmentDescriptorStride = sizeof desc - 1;
    CHECK(f.DxgkDdiQueryAdapterInfo(&n, &q) == STATUS_BUFFER_TOO_SMALL);
    list.SegmentDescriptorStride++;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && desc.Flags.Aperture && desc.Flags.DirectFlip &&
          desc.Size == clientPages * pageBytes);
    CHECK(desc.Size + 2 * pm4::planeBytes == segmentPages * pageBytes &&
          desc.CommitLimit == caps.ApertureSegmentCommitLimit);
    q.Type = DXGKQAITYPE_UMDRIVERPRIVATE;
    broker::Identity proto{};
    q.pOutputData = &proto;
    q.OutputDataSize = sizeof proto;
    CHECK(!f.DxgkDdiQueryAdapterInfo(&n, &q) && broker::correct(proto));
    DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA p{};
    D3DKMDT_SHAREDPRIMARYSURFACEDATA primary{1440, 3200, D3DDDIFMT_A8R8G8B8, {120, 1}};
    p.StandardAllocationType = D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE;
    p.pCreateSharedPrimarySurfaceData = &primary;
    CHECK(!f.DxgkDdiGetStandardAllocationDriverData(&n, &p) &&
          p.AllocationPrivateDriverDataSize == sizeof(Header));
    Header v{}, g{};
    p.pResourcePrivateDriverData = &g;
    p.pAllocationPrivateDriverData = &v;
    CHECK(!f.DxgkDdiGetStandardAllocationDriverData(&n, &p) && validHeader(g) && sameHeader(v, g) &&
          g.flags == primaryImage && g.pitch == 5760 && wd::attachmentPages(g)==4625);
    primary.Width=1080;primary.Height=2400;
    CHECK(!f.DxgkDdiGetStandardAllocationDriverData(&n,&p) && g.pitch==4352 && validHeader(g));
    primary.Width=720;primary.Height=1600;
    CHECK(!f.DxgkDdiGetStandardAllocationDriverData(&n,&p) && g.pitch==2880 && validHeader(g));
    primary.Width--;
    CHECK(f.DxgkDdiGetStandardAllocationDriverData(&n, &p) == STATUS_NOT_SUPPORTED);
    DXGKARG_SETVIDPNSOURCEVISIBILITY vis{};
    vis.Visible = TRUE;
    CHECK(!f.DxgkDdiSetVidPnSourceVisibility(&n, &vis) && n.trace.visible);
    vis.VidPnSourceId = 1;
    CHECK(f.DxgkDdiSetVidPnSourceVisibility(&n, &vis) == STATUS_INVALID_PARAMETER);
    // Disjoint padded surfaces, unrelated widths and both types of pitch.
    static U arena179[pm4::arenaBytes / 4];
    pm4::Program program{};
    CHECK(pm4::initialize(program, arena179, 1440, 3200));
    constexpr U va = window;
    pm4::Inputs images179{};
    images179.count = 1;
    images179.addresses[0] = va + 0x40000;
    images179.sizes[0] = {193, 211, 832};
    images179.sizes[1] = {201, 216, 832};
    Op op{Kind::Copy, 0, layer, {0, 0, 193, 211}, 8, 5, 0};
    CHECK(pm4::encodeSurface(program, 0, va, images179, &op, 1) == 272);
    const auto primary179 = arena179 + (pm4::slotStart + pm4::primary) / 4;
    CHECK(primary179[249] == (201u | (216u << 15)) && primary179[252] == 832 * 8 &&
          primary179[261] == 13);
    op.sy++;
    CHECK(!pm4::encodeSurface(program, 0, va, images179, &op, 1));
    op.sy--;
    images179.addresses[0] = va + 4096;
    CHECK(!pm4::encodeSurface(program, 0, va, images179, &op, 1));
    images179.count = 0;
    op = {Kind::Fill, 0, 0, {0, 0, 193, 211}, 0, 0, 0xff204060};
    CHECK(pm4::encodeSurface(program, 0, va, images179, &op, 1) == 312);
    CHECK(primary179[205] == (192u | ((211u - 1u) << 16)) && primary179[208] == primary179[205] &&
          arena179[(pm4::slotStart + pm4::secondary) / 4 + 13] == 13);
    op.to.w = 200;
    CHECK(!pm4::encodeSurface(program, 0, va, images179, &op, 1));
    return 0;
}
