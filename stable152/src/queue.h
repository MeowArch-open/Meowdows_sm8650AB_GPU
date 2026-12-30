// Hardware ring is 32 KiB, A6xx CP_RB_CNTL = 0x20c. Read and write
// pointers are DWORD offsets. One outstanding submission, no split packet.
// The only parameters are kernel-owned sequence number and a bounded
// vertex stream in another page. No command memory is exposed to clients.
#define MAX_FRAMES 0x00ffffffU
#define SLOT_WORDS 32U
static ULONG offset131(ULONG seq){return ((seq-1)*SLOT_WORDS)&8191U;}
static int enqueue131(ULONG seq,ULONG bank,ULONG pass){
    if(seq<3||seq>4+MAX_FRAMES)return 0;
    if(bank>=16||pass>7)return 0;
    ULONG primary=bank?0x110b2000+(bank-1)*0xb000:0x110a7000;
    ULONG ib=seq==3?0x10060800:seq==4?0x10061000:primary+0x800*pass;
    ULONG count=seq==3?0x76:seq==4?0x1304:(pass&4)?0x11d:0x119;
    const ULONG cmd[]={
        0x70970001,0x08000001,0x70bf8003,ib,0,count,
        0x70100007,0,0,0,0,0,0,0,
        0x70268000,0x70460004,0x08000016,0x10030840,0,0x12610000+seq,
        0x70460004,0x08000031,0x10030880,0,0x12620000+seq,
        0x70138000,0x703d8003,0x10030800,0,0x12600000+seq,0x70928000,0x70268000
    };
    typedef char correct_size[sizeof cmd==SLOT_WORDS*sizeof(ULONG)?1:-1];
    (void)sizeof(correct_size);
    volatile ULONG *slot=map[RING]+offset131(seq-1);
    for(ULONG k=0;k<SLOT_WORDS;k++)slot[k]=cmd[k];
    barrier131();
    for(ULONG k=0;k<SLOT_WORDS;k++)if(slot[k]!=cmd[k])return 0;
    barrier131();
    return 1;
}
