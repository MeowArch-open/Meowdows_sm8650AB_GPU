// A registration inventory only. Never instantiate a codec or submit samples.
// Use the SDK declarations and GUIDs without importing the optional MF DLL.
#include <objbase.h>
#include <initguid.h>
#include <mfapi.h>
namespace media266 {
struct Functions {
    decltype(&MFTEnumEx) all;
    decltype(&MFTEnum2) filtered;
    decltype(&CoTaskMemFree) freeList;
};
static void query(Functions fn, IMFAttributes *filter, GUID subtype, bool encoder,
                  const char *statusKey,const char *countKey){
    const GUID &category=encoder?MFT_CATEGORY_VIDEO_ENCODER:MFT_CATEGORY_VIDEO_DECODER;
    MFT_REGISTER_TYPE_INFO type{MFMediaType_Video,subtype};
    auto in=encoder?nullptr:&type, out=encoder?&type:nullptr;
    IMFActivate **list=nullptr;
    UINT32 n=0;
    const auto flags=MFT_ENUM_FLAG_HARDWARE;
    HRESULT hr=filter?fn.filtered(category,flags,in,out,filter,&list,&n)
                     :fn.all(category,flags,in,out,&list,&n);
    if(SUCCEEDED(hr) && n && !list)hr=E_UNEXPECTED;
    log(statusKey,UINT(hr));
    if(SUCCEEDED(hr))log(countKey,n);
    if(list){
        for(UINT32 i=0;i<n;++i)if(list[i])list[i]->Release();
        fn.freeList(list);
    }
}
static void codecs(Functions fn,IMFAttributes *filter){
#define LIST(label,subtype) do { \
        query(fn,filter,subtype,false,filter?"mf.device." label ".dec.hr":"mf.all." label ".dec.hr", \
              filter?"mf.device." label ".dec.n":"mf.all." label ".dec.n"); \
        query(fn,filter,subtype,true,filter?"mf.device." label ".enc.hr":"mf.all." label ".enc.hr", \
              filter?"mf.device." label ".enc.n":"mf.all." label ".enc.n"); \
    } while(0)
    LIST("h264",MFVideoFormat_H264);
    LIST("hevc",MFVideoFormat_HEVC);
    LIST("vp9",MFVideoFormat_VP90);
    LIST("av1",MFVideoFormat_AV1);
#undef LIST
}
static void inventory(LUID id){
    checkpoint("mf.begin",1);
    // Run once in the short-lived pitch process, outside all timing loops.
    HMODULE ole=LoadLibraryExW(L"ole32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!ole){log("mf.ole.load.error",GetLastError());return;}
    HMODULE plat=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!plat){log("mf.plat.load.error",GetLastError());return;}
#define MF_FN(mod,name) reinterpret_cast<decltype(&name)>(GetProcAddress(mod,#name))
    auto init=MF_FN(ole,CoInitializeEx);
    auto uninit=MF_FN(ole,CoUninitialize);
    auto startup=MF_FN(plat,MFStartup);
    auto shutdown=MF_FN(plat,MFShutdown);
    auto attr=MF_FN(plat,MFCreateAttributes);
    Functions fn{MF_FN(plat,MFTEnumEx),MF_FN(plat,MFTEnum2),MF_FN(ole,CoTaskMemFree)};
#undef MF_FN
    log("mf.enumEx.available",!!fn.all);
    log("mf.enum2.available",!!fn.filtered && !!attr);
    if(!init || !uninit || !startup || !shutdown || !fn.freeList ||
       (!fn.all && !(fn.filtered && attr))){log("mf.api.error",ERROR_PROC_NOT_FOUND);return;}
    HRESULT co=init(nullptr,COINIT_MULTITHREADED);
    log("mf.co",UINT(co));
    if(FAILED(co) && co!=RPC_E_CHANGED_MODE)return;
    if(ok("mf.startup",startup(MF_VERSION,MFSTARTUP_NOSOCKET))){
        if(fn.all)codecs(fn,nullptr);
        if(fn.filtered && attr){
            Ref<IMFAttributes> filter;
            if(ok("mf.attributes",attr(&filter.p,1)) && filter.p &&
               ok("mf.adapter",filter->SetBlob(MFT_ENUM_ADAPTER_LUID,
                         reinterpret_cast<const BYTE*>(&id),sizeof(id))))
                codecs(fn,filter.p);
        }
        ok("mf.shutdown",shutdown());
    }
    if(SUCCEEDED(co))uninit();
}
}
namespace media266 {
static void videoCaps(IDXGIOutput3 *output, ID3D11Device *device){
    UINT flags=0;
    if(ok("video.overlay.hr",output->CheckOverlaySupport(DXGI_FORMAT_NV12,device,&flags))){
        log("video.overlay.direct",!!(flags&DXGI_OVERLAY_SUPPORT_FLAG_DIRECT));
        log("video.overlay.scaling",!!(flags&DXGI_OVERLAY_SUPPORT_FLAG_SCALING));
    }
    Ref<IDXGIOutput4> o;
    if(!ok("video.output4",output->QueryInterface(__uuidof(IDXGIOutput4),(void**)&o.p)))return;
    flags=0;
    if(ok("video.overlay.709.hr",o->CheckOverlayColorSpaceSupport(DXGI_FORMAT_NV12,
                  DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709,device,&flags)))
        log("video.overlay.709.flags",flags);
    flags=0;
    if(ok("video.overlay.601.hr",o->CheckOverlayColorSpaceSupport(DXGI_FORMAT_NV12,
                  DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601,device,&flags)))
        log("video.overlay.601.flags",flags);
}
// A single end-of-phase observation. Cross-check with the OS's scaledVideo
// latch count. Unsupported/disjoint media stats never count as composed.
static void presentation(IDXGISwapChainMedia *media,UINT width,UINT presented){
    const bool down=width==960, up=width==1408;
#define STAGE(field) (down?"video.down." field:up?"video.up." field:"video.unity." field)
    log(STAGE("frames"),presented);
    if(!media)return;
    DXGI_FRAME_STATISTICS_MEDIA stats{};
    if(ok(STAGE("stats"),media->GetFrameStatisticsMedia(&stats))){
        log(STAGE("mode"),UINT(stats.CompositionMode));
        log(STAGE("presentCount"),stats.PresentCount);
        log(STAGE("refreshCount"),stats.PresentRefreshCount);
    }
#undef STAGE
}
}
