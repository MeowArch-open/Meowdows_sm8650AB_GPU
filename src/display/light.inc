// Only this adapter's translated DSI0 resource is used. The old rate.sys
// helper is not loaded. Keep DCS FIFO access serialized against removal.
namespace light {
#include "panel_state.h"
#undef D
#undef PUT
static FAST_MUTEX gate;
static bool online;
static UCHAR last=50;
static void ref(PVOID){}
static NTSTATUS levels(PVOID,ULONG size,PUCHAR count,PUCHAR values){
    if(!count)return STATUS_INVALID_PARAMETER;
    *count=103;
    if(size<103 || !values)return STATUS_BUFFER_TOO_SMALL;
    values[0]=50;values[1]=40;
    for(UINT i=0;i<=100;i++)values[2+i]=UCHAR(i);
    return STATUS_SUCCESS;
}
static NTSTATUS get(PVOID,PUCHAR value){
    if(!value)return STATUS_INVALID_PARAMETER;
    *value=last;
    return STATUS_SUCCESS;
}
static NTSTATUS set(PVOID ctx,UCHAR value){
    if(!ctx || value>100 || KeGetCurrentIrql()>APC_LEVEL)return STATUS_INVALID_PARAMETER;
    auto &n=node(ctx);
    ExAcquireFastMutex(&gate);
    auto rc=online && !n.failed && !n.stopping ? brightness(300+17u*value):STATUS_DEVICE_NOT_READY;
    panelStats.lightStatus=rc;
    if(NT_SUCCESS(rc)){last=value;panelStats.level=value;++panelStats.lightSets;}
    ExReleaseFastMutex(&gate);
    return rc;
}
static NTSTATUS query(CONST PVOID ctx,PQUERY_INTERFACE q){
    constexpr GUID guid={0xfde5bba4,0xb3f9,0x46fb,{0xbd,0xaa,0x07,0x28,0xce,0x31,0x00,0xb4}};
    if(!ctx || !q || !q->InterfaceType || !q->Interface || !online ||
       RtlCompareMemory(q->InterfaceType,&guid,sizeof(guid))!=sizeof(guid) ||
       q->Version!=1 || q->Size<sizeof(DXGK_BRIGHTNESS_INTERFACE))return STATUS_NOT_SUPPORTED;
    auto out=(PDXGK_BRIGHTNESS_INTERFACE)q->Interface;
    out->Size=sizeof(*out);out->Version=1;out->Context=ctx;
    out->InterfaceReference=out->InterfaceDereference=ref;
    out->GetPossibleBrightness=levels;out->GetBrightness=get;out->SetBrightness=set;
    return STATUS_SUCCESS;
}
static void start(Node &n){
    timedout=FALSE;
    panelStats.level=last;
    online=ownsDsi(n);
    panelStats.lightStatus=online?0:STATUS_NOT_SUPPORTED;
}
static void close(Node &n){
    ExAcquireFastMutex(&gate);
    online=false;
    if(dsi){MmUnmapIoSpace(dsi,pageBytes);dsi=nullptr;}
    if(panelAssigned && !n.failed && n.bus.base[0] && n.trace.sourceHz!=inheritedHz)
        g266::setRate(n.bus,inheritedHz);
    ExReleaseFastMutex(&gate);
}
}
