#include "triangle.inc"
// No private driver commands. Draw, submit, and read back a few known pixels
// from the compressed back buffer once, after two seconds of normal presents.
static int nativeDraw(IDXGIFactory2* factory,ID3D11Device* dev,ID3D11DeviceContext* dc,const WNDCLASSW& cls){
    const UINT w=960,h=544;
    struct Window {HWND h;~Window(){if(h)DestroyWindow(h);}} win{
        CreateWindowExW(0,cls.lpszClassName,L"Zorn GPU 266",WS_POPUP,240,1264,w,h,
                        nullptr,nullptr,cls.hInstance,nullptr)};
    if(!win.h)return 41;
    auto sc=swapDesc(w,h);
    Ref<IDXGISwapChain1> swap;
    Ref<ID3D11Texture2D> back,staging;
    Ref<ID3D11RenderTargetView> rtv;
    Ref<ID3D11VertexShader> vs;
    Ref<ID3D11PixelShader> ps;
    Ref<ID3D11Buffer> vb;
    Ref<ID3D11InputLayout> layout;
    if(!ok("draw.swap",factory->CreateSwapChainForHwnd(dev,win.h,&sc,nullptr,nullptr,&swap.p)) ||
       !ok("draw.tex",swap->GetBuffer(0,__uuidof(ID3D11Texture2D),(void**)&back.p)) ||
       !ok("draw.rtv",dev->CreateRenderTargetView(back.p,nullptr,&rtv.p)))return 42;
    D3D11_INPUT_ELEMENT_DESC attr{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
    const float points[]={-.8f,-.8f,0.f,.8f,.8f,-.8f};
    D3D11_BUFFER_DESC desc{sizeof points,D3D11_USAGE_IMMUTABLE,D3D11_BIND_VERTEX_BUFFER,0,0,0};
    D3D11_SUBRESOURCE_DATA src{points,0,0};
    if(!ok("draw.vs",dev->CreateVertexShader(vs266,sizeof vs266,nullptr,&vs.p)) ||
       !ok("draw.ps",dev->CreatePixelShader(ps266,sizeof ps266,nullptr,&ps.p)) ||
       !ok("draw.layout",dev->CreateInputLayout(&attr,1,vs266,sizeof vs266,&layout.p)) ||
       !ok("draw.vb",dev->CreateBuffer(&desc,&src,&vb.p)))return 43;
    UINT stride=8,offset=0;
    dc->IASetInputLayout(layout.p);
    dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    dc->IASetVertexBuffers(0,1,&vb.p,&stride,&offset);
    dc->VSSetShader(vs.p,nullptr,0);
    dc->PSSetShader(ps.p,nullptr,0);
    D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};
    dc->RSSetViewports(1,&vp);
    ShowWindow(win.h,SW_SHOWNORMAL);
    UINT frames=0;
    auto start=GetTickCount64();
    for(;;){
        if(!dispatch())return 14;
        bool last=frames && GetTickCount64()-start>=2400;
        const float bg[]={1.f,0.f,last?0.f:float(frames%64)/64.f,1.f};
        dc->OMSetRenderTargets(1,&rtv.p,nullptr);
        dc->ClearRenderTargetView(rtv.p,bg);
        dc->Draw(3,0);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(last)break;
        HRESULT hr=swap->Present(1,0);
        if(hr!=S_OK){log("draw.present",hr);log("draw.removed",dev->GetDeviceRemovedReason());return 44;}
        ++frames;
    }
    checkpoint("draw.frames",frames);
    // Four 1x1 GPU copies. Map only this tiny staging resource.
    D3D11_TEXTURE2D_DESC sd{16,1,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
    if(!ok("draw.staging",dev->CreateTexture2D(&sd,nullptr,&staging.p)))return 45;
    UINT x[]={16,w/2,w-17,w/2},y[]={16,h/2,16,h-16};
    for(UINT i=0;i<4;++i){
        D3D11_BOX box{x[i],y[i],0,x[i]+1,y[i]+1,1};
        dc->CopySubresourceRegion(staging.p,0,i,0,0,back.p,0,&box);
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if(!ok("draw.map",dc->Map(staging.p,0,D3D11_MAP_READ,0,&m)))return 46;
    UINT mismatch=0;
    const UINT *pixel=static_cast<const UINT*>(m.pData);
    for(UINT i=0;i<4;i++){
        log("draw.pixel",pixel[i]);
        if(pixel[i]!=(i==1?0xff00ff00u:0xffff0000u))mismatch|=1u<<i;
    }
    dc->Unmap(staging.p,0);
    checkpoint("draw.mismatch",mismatch);
    if(mismatch)return 48;
    // Test the actual G252 R8 signature and a byte-preserving GPU copy.
    // Only a single center pixel is mapped after the independent shader draw.
    unsigned char data[37*32]={};
    data[37*27+9]=85;
    D3D11_SUBRESOURCE_DATA rows{data,37,0};
    D3D11_TEXTURE2D_DESC mask{32,32,1,1,DXGI_FORMAT_R8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,0};
    Ref<ID3D11Texture2D> r8,copy;
    Ref<ID3D11ShaderResourceView> view;
    Ref<ID3D11SamplerState> sampler;
    Ref<ID3D11PixelShader> sample;
    D3D11_SAMPLER_DESC point{};
    point.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
    point.AddressU=point.AddressV=point.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    point.ComparisonFunc=D3D11_COMPARISON_NEVER;
    point.MaxAnisotropy=1;
    if(!ok("draw.r8.create",dev->CreateTexture2D(&mask,nullptr,&copy.p)) ||
       !ok("draw.r8.upload",dev->CreateTexture2D(&mask,&rows,&r8.p)) ||
       !ok("draw.r8.view",dev->CreateShaderResourceView(copy.p,nullptr,&view.p)) ||
       !ok("draw.r8.sampler",dev->CreateSamplerState(&point,&sampler.p)) ||
       !ok("draw.r8.shader",dev->CreatePixelShader(red266,sizeof red266,nullptr,&sample.p)))return 49;
    dc->CopyResource(copy.p,r8.p);
    dc->PSSetShader(sample.p,nullptr,0);
    dc->PSSetSamplers(0,1,&sampler.p);
    dc->PSSetShaderResources(127,1,&view.p);
    dc->OMSetRenderTargets(1,&rtv.p,nullptr);
    dc->Draw(3,0);
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    D3D11_BOX center{w/2,h/2,0,w/2+1,h/2+1,1};
    dc->CopySubresourceRegion(staging.p,0,0,0,0,back.p,0,&center);
    if(!ok("draw.r8.map",dc->Map(staging.p,0,D3D11_MAP_READ,0,&m)))return 50;
    UINT observed=*static_cast<const UINT*>(m.pData);
    dc->Unmap(staging.p,0);
    checkpoint("draw.r8.pixel",observed);
    if(observed!=0xff550000u)return 51;
    // Exercise the real Windows input assembler and A750 divisor on the
    // native target. Keep the explicit diagnostic readback to three texels.
    Ref<ID3D11Buffer> placements;
    Ref<ID3D11InputLayout> inputs;
    Ref<ID3D11VertexShader> place;
    const UINT packed[4]={0xc0000000u,0xc00003ffu,0xc0000200u,0xc0000200u};
    D3D11_BUFFER_DESC buf{sizeof packed,D3D11_USAGE_IMMUTABLE,D3D11_BIND_VERTEX_BUFFER,0,0,0};
    D3D11_SUBRESOURCE_DATA packedSrc{packed,0,0};
    D3D11_INPUT_ELEMENT_DESC streams[]={
        attr,{"TEXCOORD",0,DXGI_FORMAT_R10G10B10A2_UNORM,1,0,D3D11_INPUT_PER_INSTANCE_DATA,2}};
    if(!ok("draw.inst.vs",dev->CreateVertexShader(inst266,sizeof inst266,nullptr,&place.p)) ||
       !ok("draw.inst.layout",dev->CreateInputLayout(streams,2,inst266,sizeof inst266,&inputs.p)) ||
       !ok("draw.inst.vb",dev->CreateBuffer(&buf,&packedSrc,&placements.p)))return 52;
    UINT packedStride=4;
    dc->IASetInputLayout(inputs.p);
    dc->IASetVertexBuffers(1,1,&placements.p,&packedStride,&offset);
    dc->VSSetShader(place.p,nullptr,0);
    dc->PSSetShader(ps.p,nullptr,0);
    dc->OMSetRenderTargets(1,&rtv.p,nullptr);
    const float base[]={1.f,0.f,0.f,1.f};
    dc->ClearRenderTargetView(rtv.p,base);
    dc->DrawInstanced(3,3,0,0);
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    for(UINT i=0;i<3;++i){
        UINT x0=(i+1)*w/4;
        D3D11_BOX box{x0,h/2,0,x0+1,h/2+1,1};
        dc->CopySubresourceRegion(staging.p,0,i,0,0,back.p,0,&box);
    }
    if(!ok("draw.inst.map",dc->Map(staging.p,0,D3D11_MAP_READ,0,&m)))return 53;
    const UINT *samples=static_cast<const UINT*>(m.pData);
    UINT unexpected=0;
    for(UINT i=0;i<3;++i){
        log("draw.inst.pixel",samples[i]);
        if(samples[i]!=(i==1?0xffff0000u:0xff00ff00u))unexpected|=1u<<i;
    }
    dc->Unmap(staging.p,0);
    checkpoint("draw.inst.mismatch",unexpected);
    if(unexpected)return 54;
    // GPU-only landscape target. Use the default sampler, t127 and the
    // existing R8 texel, then check both sides of the old panel limit.
    D3D11_TEXTURE2D_DESC wide{1920,1088,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},
        D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
    Ref<ID3D11Texture2D> off;
    Ref<ID3D11RenderTargetView> offView;
    if(!ok("draw.wide.create",dev->CreateTexture2D(&wide,nullptr,&off.p)) ||
       !ok("draw.wide.view",dev->CreateRenderTargetView(off.p,nullptr,&offView.p)))return 55;
    D3D11_VIEWPORT wideVp{0,0,1920,1088,0,1};
    dc->RSSetViewports(1,&wideVp);
    dc->IASetInputLayout(layout.p);
    dc->VSSetShader(vs.p,nullptr,0);
    dc->PSSetShader(sample.p,nullptr,0);
    ID3D11SamplerState *none=nullptr;
    dc->PSSetSamplers(0,1,&none);
    dc->PSSetShaderResources(127,1,&view.p);
    dc->OMSetRenderTargets(1,&offView.p,nullptr);
    dc->ClearRenderTargetView(offView.p,base);
    dc->Draw(3,0);
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    // Row 40 lies entirely above the triangle. Include G265's two
    // original probes and retain the error code for the same contract.
    const UINT wideX[]={960,1890,1439,1440,1919,0};
    const char *const labels[]={"draw.wide.middle","draw.wide.corner",
        "draw.wide.x1439","draw.wide.x1440","draw.wide.right","draw.wide.left"};
    UINT pixels[6]{};
    for(UINT i=0;i<6;++i){
        const UINT xx=wideX[i],yy=i?40u:544u;
        D3D11_BOX box{xx,yy,0,xx+1,yy+1,1};
        dc->CopySubresourceRegion(staging.p,0,i,0,0,off.p,0,&box);
    }
    if(!ok("draw.wide.map",dc->Map(staging.p,0,D3D11_MAP_READ,0,&m)))return 56;
    for(UINT i=0;i<6;++i)pixels[i]=static_cast<const UINT*>(m.pData)[i];
    dc->Unmap(staging.p,0);
    UINT badMask=0;
    for(UINT i=0;i<6;++i){
        log(labels[i],pixels[i]);
        if(pixels[i]!=(i?0xffff0000u:0xff550000u))badMask|=1u<<i;
    }
    checkpoint("draw.wide.mismatch",badMask);
    if(badMask)return 57;
    // A 1080-row target ends within the final tile. Probe two real
    // material draws and the bottom-right pixel after a full clear.
    Ref<ID3D11Texture2D> hd;
    Ref<ID3D11RenderTargetView> hdView;
    Ref<ID3D11PixelShader> material;
    Ref<ID3D11Buffer> constants;
    Ref<ID3D11DeviceContext1> sub;
    wide.Height=1080;wideVp.Height=1080;
    if(!ok("draw.hd.create",dev->CreateTexture2D(&wide,nullptr,&hd.p)) ||
       !ok("draw.hd.view",dev->CreateRenderTargetView(hd.p,nullptr,&hdView.p)) ||
       !ok("draw.hd.ps",dev->CreatePixelShader(tint266,sizeof tint266,nullptr,&material.p)))return 58;
    D3D11_FEATURE_DATA_D3D11_OPTIONS opts{};
    bool offsetting=SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,&opts,sizeof opts)) &&
        opts.ConstantBufferOffsetting && SUCCEEDED(dc->QueryInterface(__uuidof(ID3D11DeviceContext1),(void**)&sub.p));
    checkpoint("draw.hd.offsetting",offsetting);
    static const float colors[2][64]={{0,1,0,1},{0,0,1,1}};
    D3D11_BUFFER_DESC cb{sizeof colors,D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    D3D11_SUBRESOURCE_DATA init{colors,0,0};
    if(!ok("draw.hd.cb",dev->CreateBuffer(&cb,&init,&constants.p)))return 59;
    dc->RSSetViewports(1,&wideVp);
    dc->PSSetShader(material.p,nullptr,0);
    const D3D11_BOX mid{960,540,0,961,541,1},edge{1919,1079,0,1920,1080,1};
    for(UINT i=0;i<2;++i){
        if(offsetting){
            UINT start=i*16,span=16;
            sub->PSSetConstantBuffers1(3,1,&constants.p,&start,&span);
        }else{
            if(i){
                static const float blue[128]={0,0,1,1};
                dc->UpdateSubresource(constants.p,0,nullptr,blue,0,0);
            }
            dc->PSSetConstantBuffers(3,1,&constants.p);
        }
        dc->OMSetRenderTargets(1,&hdView.p,nullptr);
        dc->ClearRenderTargetView(hdView.p,base);
        dc->Draw(3,0);
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        dc->CopySubresourceRegion(staging.p,0,6+i,0,0,hd.p,0,&mid);
    }
    dc->CopySubresourceRegion(staging.p,0,8,0,0,hd.p,0,&edge);
    if(!ok("draw.hd.map",dc->Map(staging.p,0,D3D11_MAP_READ,0,&m)))return 60;
    const UINT *hdPixels=static_cast<const UINT*>(m.pData);
    UINT green=hdPixels[6],blue=hdPixels[7],lastPixel=hdPixels[8];
    dc->Unmap(staging.p,0);
    log("draw.hd.green",green);log("draw.hd.blue",blue);checkpoint("draw.hd.edge",lastPixel);
    if(green!=0xff00ff00u || blue!=0xff0000ffu || lastPixel!=0xffff0000u)return 61;
    if(!ok("draw.last",swap->Present(1,0)))return 47;
    return 0;
}
