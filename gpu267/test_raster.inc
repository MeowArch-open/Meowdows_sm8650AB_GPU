// Fixture byte 3 is independent of resource fixture bytes 1 and 2.
// Use the actual 11.1 runtime callbacks, including rebinding the default.
const U rastCase = fixture[3];
const bool restore = (rastCase & 0x10) != 0;
if(rastCase){
    const U primitive = (rastCase & 0x20) ? ((rastCase & 8) ? 2 : 1) :
                        ((rastCase & 8) ? 5 : 4);
    ext.pfnIaSetTopology(dh,D3D10_DDI_PRIMITIVE_TOPOLOGY(primitive));
    rd.FillMode = rastCase & 2 ? D3D10_DDI_FILL_WIREFRAME : D3D10_DDI_FILL_SOLID;
    rd.FrontCounterClockwise = (rastCase & 1) != 0;
    rd.CullMode = D3D10_DDI_CULL_FRONT;
    rd.DepthClipEnable = !(rastCase & 4);
    rd.MultisampleEnable = (rastCase & 0x40) != 0;
    rd.AntialiasedLineEnable = (rastCase & 0x80) != 0;
    rd.ForcedSampleCount = 0;
    ext.pfnSetRasterizerState(dh,{});
    ext.pfnDestroyRasterizerState(dh,{rs});
    ext.pfnCreateRasterizerState(dh,&rd,{rs},{});
    ext.pfnSetRasterizerState(dh,{rs});
    CHECK(!status);
}
ext.pfnDraw(dh,3,0);
if(rastCase & 0xc0){
    CHECK(status==E_NOTIMPL && !device.s.commands.list.operations);
    return U(status);
}
if(restore){
    CHECK(!status && device.s.commands.list.operations==1);
    ext.pfnSetRasterizerState(dh,{});
    ext.pfnDraw(dh,3,0);
    CHECK(!status && device.s.commands.list.operations==2);
    ext.pfnSetRasterizerState(dh,{rs});
    ext.pfnDraw(dh,3,0);
}
