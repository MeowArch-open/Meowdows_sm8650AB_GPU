// Separate public D3D11 path. A missing draw stays black. Replaying a
// previously blended draw doubles green. Read five staging pixels per round.
static int cutProbe(ID3D11Device* dev,ID3D11DeviceContext* dc){
    Ref<ID3D11Texture2D> dst,read;
    Ref<ID3D11RenderTargetView> view;
    Ref<ID3D11BlendState> blend;
    Ref<ID3D11VertexShader> vs;
    Ref<ID3D11PixelShader> ps;
    Ref<ID3D11Buffer> vb;
    Ref<ID3D11InputLayout> layout;
    D3D11_TEXTURE2D_DESC target{1013,679,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},
        D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
    D3D11_TEXTURE2D_DESC tiny{16,1,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},
        D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
    if(!ok("cut.target",dev->CreateTexture2D(&target,nullptr,&dst.p)) ||
       !ok("cut.staging",dev->CreateTexture2D(&tiny,nullptr,&read.p)) ||
       !ok("cut.view",dev->CreateRenderTargetView(dst.p,nullptr,&view.p)))return 62;
    D3D11_INPUT_ELEMENT_DESC attr{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    const float points[]={-.8f,-.8f,0.f,.8f,.8f,-.8f};
    D3D11_BUFFER_DESC desc{sizeof points,D3D11_USAGE_IMMUTABLE,D3D11_BIND_VERTEX_BUFFER,0,0,0};
    D3D11_SUBRESOURCE_DATA src{points,0,0};
    if(!ok("cut.vs",dev->CreateVertexShader(vs266,sizeof vs266,nullptr,&vs.p)) ||
       !ok("cut.ps",dev->CreatePixelShader(ps266,sizeof ps266,nullptr,&ps.p)) ||
       !ok("cut.layout",dev->CreateInputLayout(&attr,1,vs266,sizeof vs266,&layout.p)) ||
       !ok("cut.vb",dev->CreateBuffer(&desc,&src,&vb.p)))return 63;
    D3D11_BLEND_DESC state{};
    state.RenderTarget[0]={TRUE,D3D11_BLEND_BLEND_FACTOR,D3D11_BLEND_ONE,D3D11_BLEND_OP_ADD,
        D3D11_BLEND_ONE,D3D11_BLEND_ZERO,D3D11_BLEND_OP_ADD,D3D11_COLOR_WRITE_ENABLE_ALL};
    if(!ok("cut.blend",dev->CreateBlendState(&state,&blend.p)))return 64;
    UINT stride=8,offset=0;
    dc->IASetInputLayout(layout.p);
    dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    dc->IASetVertexBuffers(0,1,&vb.p,&stride,&offset);
    dc->VSSetShader(vs.p,nullptr,0);
    dc->PSSetShader(ps.p,nullptr,0);
    const float black[]={0,0,0,1},factor[]={0.25f,0.25f,0.25f,1};
    dc->OMSetBlendState(blend.p,factor,~0u);
    const UINT x[]={168,504,840,1012,0},y[]={336,336,336,678,0};
    // Keep the three draws adjacent. An OS preempt remains optional.
    for(UINT round=0;round<3;round++){
        dc->OMSetRenderTargets(1,&view.p,nullptr);
        dc->ClearRenderTargetView(view.p,black);
        for(UINT i=0;i<3;i++){
            D3D11_VIEWPORT vp{float(((i+round)%3)*336u),0,336,672,0,1};
            dc->RSSetViewports(1,&vp);
            dc->Draw(3,0);
        }
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        for(UINT i=0;i<5;i++){
            D3D11_BOX box{x[i],y[i],0,x[i]+1,y[i]+1,1};
            dc->CopySubresourceRegion(read.p,0,round*5+i,0,0,dst.p,0,&box);
        }
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if(!ok("cut.map",dc->Map(read.p,0,D3D11_MAP_READ,0,&m)))return 65;
    UINT values[15]{},bad=0;
    for(UINT i=0;i<15;i++)values[i]=static_cast<const UINT*>(m.pData)[i];
    dc->Unmap(read.p,0);
    for(UINT i=0;i<15;i++){
        log("cut.pixel",values[i]);
        const UINT g=(values[i]>>8)&255;
        if((values[i]&0xffff00ffu)!=0xff000000u ||
           (i%5<3 ? (g<63 || g>65) : g!=0))bad|=1u<<i;
    }
    checkpoint("cut.mismatch",bad);
    return bad?66:0;
}
