#include <initializer_list>
#include "../../src/dwm/kmd/dpu.h"
#include <cassert>
#include <cstdio>
using namespace zorn::desktop::mini::dpu;

struct Mock {
    Word writes, dma0[1024], lm[2][1024], route[64], smmu[1024];
    Word gr(Word off) { return smmu[off/4]; }
    Word dma(Word off) { return dma0[off/4]; }
    void dma(Word off,Word v) { ++writes; dma0[off/4]=v; }
    Word mix(Word k,Word off) { return lm[k][off/4]; }
    void mix(Word k,Word off,Word v) { lm[k][off/4]=v; }
    void ctl(Word off,Word v) { route[off/4]=v; }
};
static Tables t;
static Pte read(Word va) {
    Pte ref=t.base|3;
    for(Word shift:{30u,21u,12u}) {
        if (!ref) return 0;
        assert((ref&4095)==3 && ref>=t.base && (ref-t.base)/4096<t.used);
        ref=t.table[(ref-t.base)/4096][(va>>shift)&511];
    }
    return ref;
}
int main() {
    assert(!t.start(0x90000008) && t.start(0x910000000ull));
    assert(t.identity(gop) && !t.identity(gop));
    assert(t.identity(0x801ff000) && t.identity(0xc01ff000));
    assert(!t.identity(0xc0000100));
    for(Word base:{gop,0x801ff000u,0xc01ff000u}) {
        assert(!read(base-4096) && !read(base+frame));
        for(Word j=0;j<pages;j++) assert(read(base+j*4096)==((base+j*4096)|Tables::ro));
    }
    Word pfns[maxPages];
    for (Word j=0;j<maxPages;j++) pfns[j]=0x8c0000+3*j;
    for(Word slot:{0u,1u}) for(Word layer:{0u,1u,2u,3u,4u,5u,6u,7u}) {
        Word base=alias(slot,layer);
        assert(!t.bind(base+1,pfns,1) && !t.bind(base,pfns,maxPages+1));
        assert(t.bind(base,pfns,maxPages) && !t.bind(base,pfns,1));
        assert(!read(base-4096) && !read(base+maxPages*4096));
        for(Word j=0;j<maxPages;j++) assert(read(base+j*4096)==((Pte(pfns[j])<<12)|Tables::ro));
    }
    assert(!t.bind(alias(1,8),nullptr,0));
    Word used=t.used;
    for(Word n=0;n<64;n++) {
        Word va=alias(n%2,n/2%displayLayers);
        assert(t.bind(va,nullptr,0) && !read(va) && !read(va+maxPages*4096-4096));
        assert(t.bind(va,pfns,n+1) && !read(va+(n+1)*4096));
    }
    for(Word n:{1u,512u,513u,4625u,2u,1000u,4608u,4609u,233u}){
        auto va=alias(0,0);
        assert(t.bind(va,nullptr,0));
        auto l2=t.table+(((t.table[0][va>>30]&~Pte(4095))-t.base)>>12);
        auto base=(va>>21)&511;
        auto last=t.table[t.first[0]+leaves-1];
        last[80]=0x1234;
        assert(t.bind(va,pfns,n));
        for(Word k=0;k<leaves;k++)
            assert(bool((*l2)[base+k])==(512*k<n));
        for(Word k=0;k<maxPages;k++)
            assert(read(va+4096*k)==(k<n ? (Pte(pfns[k])<<12)|Tables::ro : 0));
        assert(last[80]==(n<=4608?0x1234u:0u));
    }
    assert(t.used==used && t.bind(alias(0,0),nullptr,0));
    for(Word bad:{0x7ffffu,0x1000000u,0x910000u}) assert(!t.bind(alias(0,0),&bad,1));
    Mock io{};
    Word k=0,b=0,m=0;
    assert(!locate(io,k,b,m));
    io.smmu[8]=0x4c017e6b;io.smmu[9]=0x60000047;
    io.smmu[0]=0x290406;
    io.smmu[512]=0x80021c00;
    assert(locate(io,k,b,m) && k==0 && !b);
    io.smmu[513]=0x80000060;
    assert(!locate(io,k,b,m));
    io.smmu[769]=2;
    assert(locate(io,k,b,m));
    for (Word conflict:{0x80021c00u,0x80001c02u,0x807f1c00u}) {
        io.smmu[513]=conflict;
        assert(!locate(io,k,b,m));
    }
    io.smmu[513]=0;
    io.smmu[768]=0x10000;
    assert(!locate(io,k,b,m));
    FetchPolicy policy{};
    for (Word off:FetchPolicy::offsets)
        io.dma(off,0x1000+off);
    io.dma(0x68,0xff);
    policy.arm(io);
    assert(policy.armed && !policy.mismatch(io) && io.dma(0x68)==0xff);
    io.dma(0x134,0);
    assert(policy.mismatch(io)==16);
    policy.arm(io); // a second activation must never clobber the saved values
    policy.restore(io);
    assert(!policy.armed && !policy.mismatch(io));
    for (Word off:FetchPolicy::offsets)
        assert(io.dma(off)==0x1000+off);
    Layer from{0x22000000,4608,0,0x01a00090,0x09400480,true,true};
    Layer to=from;
    to.base=0x26000000;
    io.writes=0;
    update(io,from,to);
    assert(io.writes==1 && io.dma(20)==to.base);
    to.dst+=16;
    update(io,from,to);
    assert(compatible(from,to) && io.writes==3 && io.dma(16)==to.dst);
    to.src+=8;
    update(io,from,to);
    assert(io.writes==6 && io.dma(8)==to.src);
    for (Word k=0;k<4;k++) {
        Layer changed=to;
        if(k==0) changed.alpha=false;
        if(k==1) changed.below=false;
        if(k==2) changed.size--;
        if(k==3) changed.pitch+=64;
        assert(!compatible(from,changed));
    }
    static_assert(sources==0x803);
    puts("PASS DMA0 QoS readback fault, restore, move, reconfiguration and address-only paths");
    // Every legal width and horizontal position, with nonzero source
    // origin, a padded pitch, and a source Y different from screen Y.
    for (Word w=1;w<=1440;w++) {
        for (Word x=0;x<=1440-w;x++) {
            Layer l{0x22000000,6144,0x00090008,0x00110000|x,0x09000000|w,true,true};
            auto row=parts(l);
            if (!row.pair) {
                assert(row.left.size==l.size && !row.right.base);
                assert(w<=720 || x>704 || x+w<736);
                continue;
            }
            auto a=row.left, b=row.right;
            Word cut=a.size&65535, tail=b.size&65535;
            assert(cut>=16 && cut<=720 && tail>=16 && tail<=720 && cut+tail==w);
            assert(a.src==l.src && b.src==l.src+cut && b.src+tail==l.src+w);
            assert(a.dst==l.dst && b.dst==0x001102d0 && a.dst+cut==b.dst);
            assert(a.base==l.base && b.base==l.base && a.pitch==b.pitch);
            assert(a.size>>16==2304 && b.size>>16==2304);
            assert(a.alpha && b.alpha && a.below && b.below);
            assert(routing(a,true)==0x1b40036);
            a.below=false;
            assert(routing(a,true)==0x1d8002d);
        }
    }
    for (Word x=0;x<288;x++) {
        Layer l{0x22000000,4608,0,0x01a00000|x,0x09400480,true,true};
        auto a=parts(l);
        ++l.dst;
        auto b=parts(l);
        for (Word i=0;i!=2;++i) {
            Mock other{};
            auto old=i ? a.right : a.left;
            auto next=i ? b.right : b.left;
            Mixer::programSource(io,old);
            update(io,old,next);
            Mixer::programSource(other,next);
            for (Word off:Mixer::offsets) assert(io.dma(off)==other.dma(off));
        }
    }
    puts("PASS 1,037,520 legal crops and all 288 one-pixel steps for 1152x2368");
    Mixer mixer{};
    io.dma(0x70,1);
    assert(!mixer.save(io));
    io.dma(0x70,0);
    io.dma(20,0x5566);
    io.mix(1,0x84,0x8040);
    for (Word i=0x100; i<=0x128; i+=4) io.dma(i,0x5a000000|i);
    io.mix(0,0x68,0xabc);
    io.mix(1,0x6c,0xdef);
    assert(mixer.save(io));
    for(bool alpha:{false,true}) {
        for(int flip=0; flip<4; ++flip) {
            mixer.program(io,{0x26000000,4608,0,0x1a00090,0x9400480,alpha,true});
            assert(io.dma(36)==4608 && io.dma(16)==0x1a00090 && mixer.extent(io,0x9400480));
            for (Word i:{0u,1u}) {
                assert(io.route[i]==0x1140036 && io.mix(i,0x80)==(alpha?0x600u:0x100u));
                assert(io.mix(i,0x68)==0x100 && io.mix(i,0x6c)==0xff0000);
            }
            if(flip%2) mixer.clear(io);
            mixer.program(io,{0x26000000,5760,0,0x62c01b0,0x280240,alpha,false});
            assert(io.mix(0,0x68)==0xabc && io.mix(1,0x6c)==0xdef);
        }
        assert(io.dma(20)==0x26000000 && io.dma(36)==5760 && io.dma(16)==0x62c01b0);
        for(Word i:{0u,1u}) {
            assert(io.route[i]==0x118002d && io.mix(i,0x80)==(alpha?0x600u:0x100u));
            assert(io.mix(i,0x84)==0xff0000);
        }
        assert(io.route[0xfc/4]==0x30001);
        assert(mixer.extent(io,0x280240));
        for (Word group=0x100; group<=0x120; group+=0x10) {
            assert(!io.dma(group) && !io.dma(group+4) && io.dma(group+8)==0x280240);
            io.dma(group+8,0);
            assert(!mixer.extent(io,0x280240));
            io.dma(group+8,0x280240);
        }
        mixer.clear(io);
        assert(io.route[0xfc/4]==0x30000);
        for (Word i=0x100; i<=0x128; i+=4) assert(io.dma(i)==(0x5a000000|i));
        assert(io.dma(20)==0x5566 && io.mix(1,0x84)==0x8040);
        assert(io.route[0]==inherited && io.route[1]==inherited);
    }
    puts("PASS SDE dual mixers, opaque/premultiplied, secure and shared route rejection, restore");
    puts("PASS sixteen 4625-page aliases, 3 identity frames, high PFNs, guards and 64 unlink/rebind cycles");
}
