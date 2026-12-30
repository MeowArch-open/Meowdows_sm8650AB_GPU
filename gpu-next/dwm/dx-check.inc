// Execute both DXGI tables through the signed DLL. Keep numeric HRESULTs intact.
if (fixture[0] == 12) {
    if (!fixture[1]) {
        static DXGI_GAMMA_CONTROL_CAPABILITIES caps;
        caps.NumGammaControlPoints = 7;
        caps.ScaleAndOffsetSupported = TRUE;
        DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS args{id, &caps};
        HRESULT hr = display.pfnGetGammaCaps(&args);
        CHECK(!caps.NumGammaControlPoints && !caps.ScaleAndOffsetSupported);
        return U(hr);
    }
    Texture src{7, 64, 32, DXGI_FORMAT_B8G8R8A8_UNORM, true, 0, HANDLE(20), 256, HANDLE(2)};
    Texture dst{8, 128, 96, DXGI_FORMAT_B8G8R8A8_UNORM, false, 0, HANDLE(21), 512, HANDLE(2)};
    DXGI_DDI_ARG_BLT1 b{};
    b.hDevice = id;
    b.hSrcResource = reinterpret_cast<DXGI_DDI_HRESOURCE>(&src);
    b.hDstResource = reinterpret_cast<DXGI_DDI_HRESOURCE>(&dst);
    b.SrcLeft = 3; b.SrcRight = 60; b.SrcTop = 5; b.SrcBottom = 28;
    b.DstLeft = 10; b.DstRight = 67; b.DstTop = 20; b.DstBottom = 43;
    switch (fixture[1]) {
    case 2: b.SrcRight = 65; break;
    case 3: b.DstBottom++; break;
    case 4: b.Flags.Stretch = 1; break;
    case 5: dst.readOnly = true; break;
    case 6: dst.format = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case 7: src.mapped = true; break;
    case 8: b.DstTop = 0xfffffff0; b.DstBottom = 7; break;
    case 9: b.Rotate = DXGI_DDI_MODE_ROTATION_ROTATE90; break;
    case 10: b.Flags.Present = 1; break;
    }
    device.s.render = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
        auto &op = command.ops[0];
        if (fixture[3]++ || command.operations != 1 || op.kind != Kind::Copy ||
            op.sx != 3 || op.sy != 5 || op.to.x != 10 || op.to.y != 20 ||
            op.to.w != 57 || op.to.h != 23 || r->NumAllocations != 2 ||
            allocations[0].hAllocation != 8 || allocations[1].hAllocation != 7 ||
            !allocations[0].WriteOperation || allocations[1].WriteOperation)
            return E_FAIL;
        r->pNewCommandBuffer = &command;
        r->NewCommandBufferSize = sizeof(command);
        r->pNewAllocationList = allocations;
        r->pNewPatchLocationList = patches;
        r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
        return S_OK;
    };
    HRESULT hr = display.pfnBlt1(&b);
    CHECK(!status && fixture[3] == U(SUCCEEDED(hr)));
    return U(hr);
}
