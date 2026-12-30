// Test executable only. Raw data is supplied in memory to the host emulator.
static DWORD inputCase(D3D10DDI_HDEVICE h, U test) {
    static Texture stream{18, 0, 0, DXGI_FORMAT_UNKNOWN, false, 256};
    if (test == 20 || test == 21) {
        D3D11DDIARG_CREATESHADERRESOURCEVIEW v{};
        v.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        v.hDrvResource = {&stream};
        v.Format = DXGI_FORMAT_R32_FLOAT;
        v.Buffer.FirstElement = 3;
        v.Buffer.NumElements = test == 20 ? 61 : 62;
        TargetView dst{};
        f.pfnCreateShaderResourceView(h, &v, {&dst}, {});
        return status                                                           ? U(status)
               : dst.surface == &stream && dst.elements == 61 && dst.first == 3 ? 0
                                                                                : 1;
    }
    // stride, capacity, number of elements, {offset, format}, signature, tokens
    U stride = fixture[0], count = fixture[2], offset = 0;
    stream.bytes = fixture[1];
    CHECK(count <= 9 && stream.bytes);
    static D3D10DDIARG_INPUT_ELEMENT_DESC desc[9];
    for (U i = 0; i < count; ++i)
        desc[i] = {0,
                   fixture[3 + 2 * i],
                   DXGI_FORMAT(fixture[4 + 2 * i]),
                   D3D10_DDI_INPUT_PER_VERTEX_DATA,
                   0,
                   i};
    static Layout layout;
    D3D10DDIARG_CREATEELEMENTLAYOUT in{desc, count};
    f.pfnCreateElementLayout(h, &in, {&layout}, {});
    f.pfnIaSetInputLayout(h, {&layout});
    D3D10DDI_HRESOURCE buffer{test == 11 ? nullptr : &stream};
    f.pfnIaSetVertexBuffers(h, 0, 1, &buffer, &stride, &offset);
    auto r = fixture + 3 + 2 * count;
    static Source src;
    __builtin_memcpy(&src, r, sizeof src);
    static D3D10DDIARG_SIGNATURE_ENTRY is[64], os[64];
    auto fill = [](Signature &s, D3D10DDIARG_SIGNATURE_ENTRY *out) {
        for (U i = 0; i < s.count; ++i) {
            auto e = s.entries[i];
            out[i] = {D3D10_SB_NAME(e.system), e.reg, BYTE(e.mask)};
        }
    };
    CHECK(src.inputs.count <= 64 && src.outputs.count <= 64 && src.words < 1600);
    fill(src.inputs, is);
    fill(src.outputs, os);
    D3D10DDIARG_STAGE_IO_SIGNATURES sig{is, src.inputs.count, os, src.outputs.count};
    static Shader vs, ps{Stage::Pixel, {2}};
    f.pfnCreateVertexShader(h, r + sizeof src / sizeof(U), {&vs}, {}, &sig);
    f.pfnVsSetShader(h, {&vs});
    f.pfnPsSetShader(h, {&ps});
    static Texture target{17, 1440, 3200, DXGI_FORMAT_B8G8R8A8_UNORM};
    TargetView view{&target};
    D3D10DDI_HRENDERTARGETVIEW rt{&view};
    f.pfnSetRenderTargets(h, &rt, 1, 0, {}, nullptr, nullptr, 0, 0, 0, 0);
    auto topology = test >= 13 && test <= 19
                        ? D3D10_DDI_PRIMITIVE_TOPOLOGY(test - 13)
                        : D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    f.pfnIaSetTopology(h, topology);
    f.pfnSetBlendState(h, {}, nullptr, ~0u);
    D3D10_DDI_VIEWPORT vp{0, 0, 1440, 3200, 0, 1};
    f.pfnSetViewports(h, 1, 0, &vp);
    CHECK(!status);
    if (test == 84 || test == 85) {
        D3D10DDI_HRENDERTARGETVIEW empty{};
        f.pfnSetRenderTargets(h, test == 84 ? nullptr : &empty, test == 85, test == 84,
                              {}, nullptr, nullptr, 0, 0, 0, 0);
        f.pfnIaSetTopology(h, D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        f.pfnDraw(h, 138, 0);
        if (status)
            return U(status);
        CHECK(!device.s.commands.list.operations);
        f.pfnSetRenderTargets(h, &rt, 1, 0, {}, nullptr, nullptr, 1, 0, 0, 0);
        f.pfnIaSetTopology(h, topology);
    } else if (test == 86) {
        f.pfnSetRenderTargets(h, nullptr, 0, 0, {}, nullptr, nullptr, 1, 0, 0, 0);
    } else if (test == 87)
        view.surface = nullptr;
    f.pfnDraw(h, 4, 0);
    if (status)
        return U(status);
    CHECK(device.s.commands.list.operations == 1);
    return 0;
}
