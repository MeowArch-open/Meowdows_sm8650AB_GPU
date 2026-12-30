// No external packet data or addresses. The ACPI report is accepted only
// when its ABI, page count and queue/image checks agree with this build.
#include "hashes.h"
static int valid131(const ULONG *a) {
    unsigned sum=0;
    for(unsigned i=0;i<64;i++)sum+=((const unsigned char*)a)[i];
    return !(sum&255) && a[0]==0x3235315a && a[1]==64 && (a[2]&0xffff00ff)==0x4f5a0001 &&
        a[3]==0x20204e52 && a[4]==0x5550475a && a[5]==0x20313532 && a[6]==1 &&
        a[7]==0x4e524f5a && a[8]==152 && a[9]==0x47503231 && !(a[10]&4095) &&
        a[10]>=0xb8000000 && a[10]<=0xd3a00000-581*4096 && a[11]==581 &&
        a[12]==32 && a[13]==32 && a[14]==G131_QUEUE_DIGEST && a[15]==G131_SCENE_DIGEST;
}
static ULONG digest(const volatile ULONG *b,ULONG n) {
    ULONG h=2166136261U;
    for(ULONG i=0;i<n;i++)h=(h^b[i])*16777619U;
    return h;
}
static ULONGLONG entry(ULONG base,ULONG p,ULONG k) {
    const ULONGLONG xn=3ULL<<53;
    if(!p&&!k)return (base+4096)|3;
    if(p==1&&k==128)return (base+8192)|3;
    if(p==1&&k==136)return (base+57*4096)|3;
    if(p==57&&k<387)return (base+(58+k)*4096)|xn|(((k>=38&&k<102)||(k>=104&&k<136))?0xf43:0xfc3);
    if(p!=2)return 0;
    if(k<21)return (base+(k+3)*4096)|0xfc3;
    if(k>=32&&k<40)return (base+(k-8)*4096)|xn|0xfc3;
    if(k==48)return (base+32*4096)|xn|0xf43;
    if(k>=64&&k<80)return (base+(k-31)*4096)|xn|0xf43;
    if(k>=96&&k<103)return (base+(k-47)*4096)|xn|0xfc3;
    return 0;
}
static ULONG tables(volatile ULONG *m,ULONG base) {
    const ULONG pages[]={0,1,2,57};
    for(ULONG i=0;i<4;i++){
        ULONG p=pages[i];
        for(ULONG k=0;k<512;k++)
            if(((volatile ULONGLONG*)(p==57?map[DATA]+25*1024:m+p*1024))[k]!=entry(base,p,k))return 100+p;
    }
    if(digest(m+3*1024,21*1024)!=G131_SQE_DIGEST)return 201;
    if(digest(map[RING],8192)!=G131_QUEUE_DIGEST)return 202;
    if(digest(map[DATA]+17*1024,7168)!=G131_IB_DIGEST)return 203;
    if(digest(map[DATA]+26*1024,38*1024)!=G131_PREFIX_DIGEST)return 204;
    if(digest(map[TAIL],10*1024)!=G131_TAIL_DIGEST)return 205;
    if(digest(map[DATA]+128*1024,1024)!=G131_DESC_DIGEST)return 208;
    if(digest(map[BANKS],165*1024)!=G131_BANKS_DIGEST)return 209;
    for(ULONG i=0;i<45*1024;i++)if(map[INPUTS][i])return 210;
    for(ULONG i=0;i<3072;i++)if(map[ANGLE][i])return 206;
    for(ULONG i=96*1024;i<222*1024;i++)if(i<160*1024||i>=161*1024)
        if(map[DATA][i-32*1024]!=(i<160*1024?0x5c5c5c5cU:0U))return 207;
    return 0;
}
static int markers(RESULT131 *r,ULONG seq) {
    return r->wcp==0x12600000+seq && r->wrb==(seq==2?0:0x12610000+seq) &&
           r->clean==(seq==2?0:0x12620000+seq);
}
static ULONG expected(ULONG seq){
    return seq==2?0xe828b6a5U:seq==3?0x5912d752U:0x8c9c5218U;
}
// Read only always-on registers until GX, both SMMU banks and HFI check out.
// Page names and I/O primitives are defined by the WDM driver or host harness.
static int healthy(RESULT131 *r) {
    r->gx=rd(GMU,0x340);
    r->busy=rd(AO,0xc30);
    r->fence=rd(AO,0xc4c);
    r->fsr=rd(CB,0x58);
    r->gf=rd(MMU,0x48);
    if(r->fsr&~0x600U)r->fault=rd(CB,0x60);
    return !(r->gx&3) && !(r->fence&1) && !(r->fsr&~0x600U) && !r->gf &&
        !rd(GMU,0) && !(rd(AO,0xc14)&0x29) && !(rd(GMU,0x648)&0x800000) &&
        !(rd(CB1,0x58)&~0x600U);
}
static int ownership(ULONG pa){
    if((rd(MMU,0)&~0xf0000U)!=0x200406 || rd(MMU,0x800)!=0x80000005 ||
       rd(MMU,0xc00)!=1 || rd(MMU,0x804)!=0x80000000 || rd(MMU,0xc04) ||
       rd(MMU,0x808)!=0x80000001 || rd(MMU,0xc08))return 0;
    for(ULONG i=CB;i<=CB1;i++)
        if((rd(i,0)&0x1f1)!=(0x1127&0x1f1) || rd(i,0x20)!=pa+(i==CB?136:0)*4096 ||
           rd(i,0x24)!=(i==CB?0:0x10000) || (rd(i,0x30)&0x80ffbf)!=(0x803520&0x80ffbf) ||
           (rd(i,0x38)&0xffffff)!=0x04ff44)return 0;
    return 1;
}
static void progress(RESULT131 *r,volatile ULONG *s) {
    barrier131();
    r->shadow=s[0];r->wcp=s[512];r->wrb=s[528];r->clean=s[544];
}
static int idle(RESULT131 *r,ULONG goal) {
    if(!healthy(r)||(r->busy&0x800000))return 0;
    r->status=rd(RBBM,0x840);
    r->irq=rd(RBBM,0x804);
    if((r->status&~1U)||(r->irq&~0x28001U)){
        r->intno=rd(CP,0x8c);
        if(r->intno&16)r->protect=rd(CP,0x90);
        return 0;
    }
    r->rp=rd(CP,0x18);r->wp=rd(CP,0x1c);
    r->draws=rd(RBBM,0x324*4);r->cycles=rd(RBBM,0x3d6*4);r->valid=rd(RBBM,0x3d8*4);
    return r->rp==goal && r->wp==goal && rd(CP,0x20)==1 &&
        rd(CP,0)==0x10020000 && !rd(CP,4) && rd(CP,8)==0x20c &&
        rd(CP,0x10)==0x10030000 && !rd(CP,0x14) && rd(CP,0x13c)==11;
}
#include "queue.h"
// Keep inputs separate until the final CP, RB, and cache stamps arrive.
// The KMD alone assembles the ring and selects immutable command buffers.
typedef struct { ULONG v[1008],texels[1024],filter,pass; } Draw152;
static ULONG renderBatch(RESULT131 *r,ULONG pa,volatile ULONG *m,ULONG first,const Draw152 *jobs,ULONG count) {
    if(first<3||!count||count>16||(first<5&&count!=1)||first>MAX_FRAMES+5-count)return 21;
    ULONG seq=first+count-1;
    if(first>=5){
        if(!jobs)return 22;
        for(ULONG i=0;i<count;i++)
            if(jobs[i].filter>2||jobs[i].pass>7||
               (i&&(!(jobs[i].pass&1)||((jobs[i].pass^jobs[0].pass)&4))))return 22;
    }
    r->phase=seq;
    ULONG from=offset131(first-1);
    ULONG goal=offset131(seq);
    volatile ULONG *s=map[DATA],*img=s+1024;
    r->goal=goal;
    if(!healthy(r))return 10;
    if(!ownership(pa))return 11;
    progress(r,s);
    if(!markers(r,first-1)||r->shadow!=from)return 12;
    if(seq==3&&(r->detail=tables(m,pa+136*4096)))return 13;
    if(first<=5&&(r->hash=digest(img,16384))!=expected(first-1))return 14;
    if(!idle(r,from))return 15;
    for(ULONG bank=0;bank<count;bank++){
        if(first>=5){
            volatile ULONG *tex=bank?map[INPUTS]+(bank-1)*3072:map[ANGLE];
            volatile ULONG *vb=tex+2048;
            const Draw152 *job=&jobs[bank];
            // VkSubresourceLayout.rowPitch = 256. Only 128 bytes per row are active.
            for(ULONG y=0;y<32;y++)for(ULONG x=0;x<32;x++)tex[y*64+x]=job->texels[y*32+x];
            for(ULONG i=0;i<1008;i++)vb[i]=job->v[i];
            vb[1008]=job->filter;
            barrier131();
            for(ULONG i=0;i<1008;i++)if(vb[i]!=job->v[i])return 23;
            if(vb[1008]!=job->filter)return 25;
            for(ULONG y=0;y<32;y++)for(ULONG x=0;x<32;x++)
                if(tex[y*64+x]!=job->texels[y*32+x])return 26;
        }
        if(!enqueue131(first+bank,bank,first<5?0:jobs[bank].pass))return 24;
    }
    // A sequence stamp is unique even when the pointer wraps to zero.
    submit131(goal);
    for(r->ticks=0;r->ticks<120;r->ticks++){
        delay131(r->ticks);
        progress(r,s);
        if(!healthy(r))return 16;
        if(!(r->busy&0x800000)&&r->shadow==goal&&markers(r,seq))break;
    }
    if(r->ticks==120)return 17;
    if(!idle(r,goal)||!ownership(pa))return 18;
    for(ULONG i=0;i<1024;i++)
        if(i!=0&&i!=16&&i!=512&&i!=528&&i!=544&&s[i])return 19;
    ULONG size=seq>=5?256:128;
    // Keep the hardware attachments resident. Only diagnostic submissions
    // need their CPU digest before a client requests a read.
    if(seq>=5)return 0;
    barrier131();
    // NC memory: use aligned pairs. The report header need not be aligned.
    for(ULONG i=0;i<size*size;i+=2){
        ULONGLONG pair=((volatile ULONGLONG*)img)[i/2];
        r->pixels[i]=(ULONG)pair;r->pixels[i+1]=(ULONG)(pair>>32);
    }
    r->hash=digest(r->pixels,size*size);
    r->center=r->pixels[(size*size+size)/2];r->corner=r->pixels[0];
    if(seq<5&&r->hash!=expected(seq))return 20;
    return 0;
}

static void snapshot152(RESULT131 *r){
    volatile ULONGLONG *src=(volatile ULONGLONG*)(map[DATA]+64*1024);
    barrier131();
    for(ULONG i=0;i<65536;i+=2){
        ULONGLONG v=src[i/2];
        r->pixels[i]=(ULONG)v;r->pixels[i+1]=(ULONG)(v>>32);
    }
    r->hash=digest(r->pixels,65536);
}
