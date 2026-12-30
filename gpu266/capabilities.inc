// Query the pitch process's hardware adapter. No decoder creation, device
// fallback, Vulkan logical device, queues, surfaces or submissions.
namespace caps266 {
static void profileField(UINT slot, const char *suffix, UINT value) {
    char key[48]="caps.video.p00.";
    key[12]=char('0'+slot/10);
    key[13]=char('0'+slot%10);
    UINT n=15;
    while(*suffix && n<sizeof(key)-1) key[n++]=*suffix++;
    key[n]=0;
    log(key,value);
}

static void video(ID3D11Device *dev) {
    Ref<ID3D11VideoDevice> v;
    if(!ok("caps.video.hr",dev->QueryInterface(__uuidof(ID3D11VideoDevice),(void**)&v.p)) || !v.p)
        return;
    const UINT count=v->GetVideoDecoderProfileCount();
    log("caps.video.profiles",count);
    UINT formats[2]{}, errors=0, checked=0;
    for(UINT i=0;i<count && i<32;++i) {
        GUID id{};
        HRESULT hr=v->GetVideoDecoderProfile(i,&id);
        profileField(i,"hr",UINT(hr));
        if(FAILED(hr)){++errors;continue;}
        ++checked;
        // Preserve all GUID bytes as four little-endian words.
        UINT words[4]{};
        static_assert(sizeof(words)==sizeof(id));
        __builtin_memcpy(words,&id,sizeof(id));
        for(UINT k=0;k<4;++k){
            char name[]="guid0";
            name[4]=char('0'+k);
            profileField(i,name,words[k]);
        }
        for(UINT k=0;k<2;++k) {
            const DXGI_FORMAT format=k?DXGI_FORMAT_P010:DXGI_FORMAT_NV12;
            BOOL supported=FALSE;
            hr=v->CheckVideoDecoderFormat(&id,format,&supported);
            profileField(i,k?"p010.hr":"nv12.hr",UINT(hr));
            if(FAILED(hr)){++errors;continue;}
            profileField(i,k?"p010.format":"nv12.format",!!supported);
            if(!supported)continue;
            D3D11_VIDEO_DECODER_DESC desc{id,1920,1080,format};
            UINT configs=0;
            hr=v->GetVideoDecoderConfigCount(&desc,&configs);
            profileField(i,k?"p010.config.hr":"nv12.config.hr",UINT(hr));
            if(FAILED(hr)){++errors;continue;}
            profileField(i,k?"p010.configs":"nv12.configs",configs);
            formats[k]+=configs!=0;
        }
    }
    log("caps.video.checked",checked);
    log("caps.video.errors",errors);
    log("caps.video.nv12",formats[0]);
    log("caps.video.p010",formats[1]);
    log("caps.video.complete",checked==count && !errors);
}

// Vulkan 1.1 core, Windows ARM64. ABI compared against the host Khronos
// headers by capscheck/test.py. Opaque output bytes include limits and sparse
// properties. Instance-level queries only, no extensions or layers requested.
namespace vk {
constexpr UINT v11=(1u<<22)|(1u<<12), propsType=1000059001u, idType=1000071004u;
struct App {
    UINT type;
    const void *next;
    const char *name;
    UINT version;
    const char *engine;
    UINT engineVersion,api;
};
struct Create {
    UINT type;
    const void *next;
    UINT flags;
    const App *app;
    UINT layers;
    const char *const *layerNames;
    UINT extensions;
    const char *const *extensionNames;
};
struct Id {
    UINT type;
    void *next;
    BYTE uuid[16],driver[16],luid[8];
    UINT mask,valid;
};
struct alignas(8) Props {
    UINT api,driver,vendor,device,kind;
    BYTE remainder[804];
};
struct Props2 {UINT type;void *next;Props data;};
static_assert(sizeof(App)==48 && sizeof(Create)==64 && sizeof(Id)==64);
static_assert(sizeof(Props)==824 && sizeof(Props2)==840 && sizeof(LUID)==8);

using Version=INT(WINAPI *)(UINT*);
using Start=INT(WINAPI *)(const Create*,const void*,void**);
using Stop=void(WINAPI *)(void*,const void*);
using Enumerate=INT(WINAPI *)(void*,UINT*,void**);
using Read=void(WINAPI *)(void*,Props*);
using Read2=void(WINAPI *)(void*,Props2*);

static void query(HMODULE dll,LUID target) {
    auto version=reinterpret_cast<Version>(GetProcAddress(dll,"vkEnumerateInstanceVersion"));
    if(!version){log("caps.vk.version.export",0);return;}
    UINT loader=0;
    INT rc=version(&loader);
    log("caps.vk.version.hr",UINT(rc));
    if(rc)return;
    log("caps.vk.loader",loader);
    if(loader<v11)return;
    auto start=reinterpret_cast<Start>(GetProcAddress(dll,"vkCreateInstance"));
    auto stop=reinterpret_cast<Stop>(GetProcAddress(dll,"vkDestroyInstance"));
    auto list=reinterpret_cast<Enumerate>(GetProcAddress(dll,"vkEnumeratePhysicalDevices"));
    auto read=reinterpret_cast<Read>(GetProcAddress(dll,"vkGetPhysicalDeviceProperties"));
    auto read2=reinterpret_cast<Read2>(GetProcAddress(dll,"vkGetPhysicalDeviceProperties2"));
    if(!start || !stop || !list || !read || !read2){log("caps.vk.exports",0);return;}
    App app{0,nullptr,"Zorn",1,nullptr,0,v11};
    Create create{1,nullptr,0,&app,0,nullptr,0,nullptr};
    void *instance=nullptr;
    rc=start(&create,nullptr,&instance);
    log("caps.vk.create",UINT(rc));
    if(rc || !instance)return;
    UINT count=0;
    rc=list(instance,&count,nullptr);
    log("caps.vk.list",UINT(rc));
    if(!rc) {
        log("caps.vk.count",count);
        void *devices[16]{};
        UINT n=16;
        rc=list(instance,&n,devices);
        log("caps.vk.enumerate",UINT(rc));
        if(!rc && n<=16) {
            UINT matches=0, withoutId=0;
            for(UINT i=0;i<n;++i){
                if(!devices[i]){++withoutId;continue;}
                Props2 props{};
                read(devices[i],&props.data);
                // Only integrated and discrete GPUs qualify. CPU and virtual
                // adapters do not count even if a fabricated LUID coincides.
                if(props.data.kind!=1 && props.data.kind!=2)continue;
                if(props.data.api<v11){++withoutId;continue;}
                Id id{};
                id.type=idType;
                props.type=propsType;
                props.next=&id;
                read2(devices[i],&props);
                if(!id.valid){++withoutId;continue;}
                LUID actual{};
                __builtin_memcpy(&actual,id.luid,sizeof(actual));
                if(actual.LowPart!=target.LowPart || actual.HighPart!=target.HighPart)continue;
                if(!matches) {
                    log("caps.vk.api",props.data.api);
                    log("caps.vk.vendor",props.data.vendor);
                    log("caps.vk.device",props.data.device);
                }
                ++matches;
            }
            log("caps.vk.unidentified",withoutId);
            log("caps.vk.match",matches);
            log("caps.vk.complete",!withoutId && count==n);
        }
    }
    stop(instance,nullptr);
}
}

static void inventory(ID3D11Device *dev,LUID id) {
    checkpoint("caps.begin",1);
    D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS opt{};
    if(ok("caps.cs4.hr",dev->CheckFeatureSupport(D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS,&opt,sizeof(opt))))
        log("caps.cs4.supported",!!opt.ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x);
    video(dev);
    HMODULE dll=LoadLibraryExW(L"vulkan-1.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    log("caps.vk.load",dll?0:GetLastError());
    if(dll) {
        vk::query(dll,id);
        FreeLibrary(dll);
    }
    checkpoint("caps.end",1);
}
}
