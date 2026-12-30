enum {GMU,AO,MMU,CB,CB1,RBBM,CP,MEM,ANGLE,TAIL,RING,DATA,BANKS,INPUTS,COUNT};
static volatile ULONG *map[COUNT];
static ULONG addr,sequence=3,blocked;
static ULONG rd(ULONG i,ULONG off){return READ_REGISTER_ULONG(&map[i][off/4]);}
static void barrier131(void){KeMemoryBarrier();}
static void submit131(ULONG goal){WRITE_REGISTER_ULONG(&map[CP][7],goal);}
static void delay131(ULONG tick){
    if(tick<16){KeStallExecutionProcessor(5);return;}
    LARGE_INTEGER delay;delay.QuadPart=-10000;
    KeDelayExecutionThread(KernelMode,FALSE,&delay);
}
#include "../../../stable152/src/engine.h"

static SIZE_T bytes(ULONG i){return i==BANKS?165*4096:i==INPUTS?45*4096:i==MEM?24*4096:i==TAIL?10*4096:i==RING?8*4096:i==DATA?190*4096:i==ANGLE?3*4096:4096;}
static void release(void) {
    for(ULONG i=0;i<COUNT;i++)if(map[i]){
        MmUnmapIoSpace((PVOID)map[i],bytes(i));
        map[i]=NULL;
    }
}
static ULONG attach(void) {
    ULONG a[16]={0},n=0;
    if(!NT_SUCCESS(AuxKlibInitialize())||
       !NT_SUCCESS(AuxKlibGetSystemFirmwareTable(0x41435049,0x3235315a,a,sizeof a,&n))||
       n!=sizeof a||!valid131(a))return 1;
    addr=a[10];
    const ULONG bases[]={0x03d7e000,0x03d8e000,0x03da0000,0x03dc0000,0x03dc1000,
                         0x03d00000,0x03d02000,addr+136*4096,addr+358*4096,addr+361*4096,addr+160*4096,addr+168*4096,
                         addr+371*4096,addr+536*4096};
    for(ULONG i=0;i<COUNT;i++){
        PHYSICAL_ADDRESS pa;pa.QuadPart=bases[i];
        map[i]=(volatile ULONG*)MmMapIoSpaceEx(pa,bytes(i),((i==MEM||i==CB||i==CP||i==RING)?PAGE_READWRITE:PAGE_READONLY)|PAGE_NOCACHE);
        if(!map[i]){release();return 40+i;}
    }
    return 0;
}
