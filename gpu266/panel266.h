// SM8650 DSI0, vendor dsi_ctrl_hw_cmn_kickoff_fifo_command.
// FIFO only, VC0, one HS DCS 0x51 command. No DMA buffers or arbitrary packets.
static PULONG dsi;
#define D(off) READ_REGISTER_ULONG(dsi+(off)/4)
#define PUT(off,v) WRITE_REGISTER_ULONG(dsi+(off)/4,(v))
static BOOLEAN timedout;
static NTSTATUS brightness(ULONG level){
 if(level<200 || level>2000)return STATUS_INVALID_PARAMETER;
 if(timedout)return STATUS_DEVICE_NOT_READY;
 if(!dsi){
  PHYSICAL_ADDRESS base;
  base.QuadPart=0x0ae94000;
  dsi=(PULONG)MmMapIoSpaceEx(base,0x1000,PAGE_READWRITE|PAGE_NOCACHE);
  if(!dsi)return STATUS_INSUFFICIENT_RESOURCES;
 }
 ULONG ctrl=D(4), trigger=D(0x84),dma=D(0x3c),len=D(0x4c);
 if((ctrl&0xf7)!=0xf5 || (trigger&7)!=4 || D(0x15c)!=0 ||
    (dma&0xc0000000) || (D(0x110)&0x01000000))return STATUS_DEVICE_CONFIGURATION_ERROR;
 // Wait for an active MDP transfer to end, leaving the largest idle gap.
 ULONGLONG end=KeQueryInterruptTime()+500000;
 BOOLEAN active=FALSE;
 for(;;){
  ULONG status=D(8);
  if(status&4)active=TRUE;
  if(active && !(status&0x1f))break;
  if(KeQueryInterruptTime()>=end)return STATUS_DEVICE_BUSY;
  KeStallExecutionProcessor(5);
 }
 // Clear only DMA_DONE (W1C), preserving interrupt mask bits.
 const ULONG pending=0x51115501;
 PUT(0x110,(D(0x110)&~pending)|1);
 if((D(0x110)&1)||(D(8)&0x1f))return STATUS_DEVICE_BUSY;
 PUT(0x15c,0x30006);
 PUT(0x17c,0xc0390003);
 PUT(0x17c,0xff000051u|((level&255)<<16)|(level&0xff00));
 PUT(0x3c,(dma&~0x04000000u)|0x10000000);
 PUT(0x4c,8);
 KeMemoryBarrier();
 PUT(0x90,1);
 end=KeQueryInterruptTime()+200000;
 while(!(D(0x110)&1) && KeQueryInterruptTime()<end)KeStallExecutionProcessor(5);
 ULONG irq=D(0x110);
 BOOLEAN ok=(irq&1) && !(irq&0x01000000);
 if(irq&1)PUT(0x110,(irq&~pending)|1);
 PUT(0x15c,0);
 PUT(0x1ec,1);
 KeStallExecutionProcessor(1);
 PUT(0x1ec,0);
 PUT(0x4c,len);
 PUT(0x3c,dma);
 if(!ok){timedout=TRUE;return STATUS_IO_TIMEOUT;}
 return STATUS_SUCCESS;
}
