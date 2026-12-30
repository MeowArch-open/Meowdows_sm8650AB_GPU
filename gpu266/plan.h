#pragma once
#include "target.h"
#include "crop.h"

// Pure, bounded planner for both CheckMPO and the passive display worker.
// No pointer from a DDI is retained. Ordered layers are back to front.
namespace zorn::g266 {
constexpr U maxLayers=8, maxPipes=12, panelW=1440, panelH=3200;
enum class Format:U {BGRA=87, RGBA=28, NV12=103};
enum class Rotation:U {R0,R90,R180,R270};
enum class Matrix:U {Rgb,Limited601,Limited709};
enum class Reject:U {None,Count,Desktop,Geometry,Format,Layout,Rotation,Scale,Exhausted,
                     Bandwidth,Mapping,Duplicate,Disabled,Sync};
enum Feature:U {Multi=1,Scale=2,Rotate=4,Video=8,Native=16,All=31,Smart=32,Destination=64};
struct Box {U x,y,w,h;};
struct Image {
    Format fmt;
    U w,h,pitch,bytes,uvOffset;
    bool ubwc;
    Matrix matrix;
};
constexpr bool canTile(U w,U h,U pitch){
    auto l=tiled(w,h);
    return w>=256 && h>=128 && w<=1920 && !(w%64) && !(h%32) && pitch==w*4 &&
           l && l.pitch==pitch && l.bytes<=16777216;
}
struct View {
    Image image;
    Box src,dst;
    Rotation rotation;
    bool alpha;
};
struct Frame {
    View view[maxLayers];
    U count,desktop,hz;
};
constexpr bool fits(Box r,U w,U h) {
    return r.w && r.h && r.w<=w && r.h<=h && r.x<=w-r.w && r.y<=h-r.h;
}
constexpr bool turn(Rotation r) {return r==Rotation::R90 || r==Rotation::R270;}
constexpr bool scaled(const View &v){
    return turn(v.rotation)? v.src.w!=v.dst.h || v.src.h!=v.dst.w:
                            v.src.w!=v.dst.w || v.src.h!=v.dst.h;
}
constexpr bool ratio(U src,U dst) {return src<=4*dst && dst<=20*src;}
constexpr Reject check(const View &v,U features) {
    auto a=v.image;
    auto s=v.src,d=v.dst;
    if(a.w>3200 || a.h>3200 || !fits(s,a.w,a.h) || !fits(d,panelW,panelH))return Reject::Geometry;
    if(!a.bytes || a.bytes>64*1024*1024 || !a.pitch || a.pitch>32768 || a.pitch%64)return Reject::Layout;
    if(a.fmt==Format::NV12){
        if(!(features&Video))return Reject::Disabled;
        if(a.ubwc || v.alpha || (a.matrix!=Matrix::Limited601 && a.matrix!=Matrix::Limited709))
            return Reject::Format;
        if(((a.w|a.h|s.x|s.y|s.w|s.h)&1) || a.pitch<a.w || a.uvOffset%4096 ||
           a.uvOffset < a.pitch*a.h || Fence(a.uvOffset)+a.pitch*(a.h/2)>a.bytes)return Reject::Layout;
    }else{
        if((a.fmt!=Format::BGRA && a.fmt!=Format::RGBA) || a.matrix!=Matrix::Rgb || a.uvOffset)
            return Reject::Format;
        if (a.ubwc){
            if(!(features&Native))return Reject::Disabled;
            Surface l=tiled(a.w,a.h);
            if(!l || a.pitch!=l.pitch || a.bytes<l.bytes)return Reject::Layout;
        }else if(a.pitch<a.w*4 || a.bytes<a.pitch*a.h)return Reject::Layout;
    }
    if(v.rotation!=Rotation::R0 && !(features&Rotate))return Reject::Disabled;
    if(U(v.rotation)>3)return Reject::Rotation;
    // Single-plane RGB inline rotation is advertised only for AB24/5/1.
    // No reinterpretation of linear BGRA, no guessing 10-bit UV offsets.
    if(turn(v.rotation) && (a.fmt!=Format::RGBA || !a.ubwc || s.h>1088))
        return Reject::Rotation;
    if(scaled(v) && !(features&Scale))return Reject::Disabled;
    if(!ratio(s.w,turn(v.rotation)?d.h:d.w) || !ratio(s.h,turn(v.rotation)?d.w:d.h))
        return Reject::Scale;
    return Reject::None;
}
struct Pipe {
    U id, // SDE numbering: VIG0..3=1..4, DMA0..5=5..10
      layer;
    Box src,dst;
};
struct Plan {
    Pipe pipe[maxPipes];
    U count,ctl[5],fetch,flush,stages[maxLayers][2],groups;
    Fence readBytes;
    U mm0;
    U seconds,dual; // per descriptor, per physical SSPP
    U logical; // zero retains the inherited native LM/DS route
    bool second(U index) const { return (seconds>>index)&1; }
    bool paired(U id) const { return (dual>>id)&1; }
};
constexpr U hwHz(U hz){return hz==120 || hz==90 || hz==60 || hz==40 || hz==30;}
constexpr Fence ceilDiv(Fence n,U d){return (n+d-1)/d;}
constexpr U vote(Fence bytes,U hz){
    if(!hwHz(hz) || !bytes || bytes>Fence(64*1024*1024)*maxLayers)return 0;
    Fence traffic=ceilDiv(bytes*hz*5,4);
    Fence average=ceilDiv(traffic,2350000),peak=ceilDiv(traffic*2,2350000);
    if(peak>0x3fff)return 0;
    return 0x60000000u|(U(average)<<14)|U(peak);
}
inline bool append(Plan &p,Pipe pipe,U side){
    constexpr U index[]={0,0,0,0,0,0,0,2,2,4,4};
    constexpr U shift[]={0,0,3,6,26,18,21,0,4,0,4};
    constexpr U high[]={0,1,4,16,64,65536,262144,0,0,0,0};
    constexpr U flush[]={0,0,1,2,18,11,12,24,25,13,14};
    U id=pipe.id;
    if(!id || id>10 || side>=2 || p.count>=maxPipes || pipe.layer>=maxLayers ||
        p.stages[pipe.layer][side])return false;
    U fetch=id<=4 ? 1u<<(15+id) : 1u<<(id-5);
    if(p.fetch&fetch)return false;
    U stage=5+pipe.layer;
    p.ctl[index[id]]|=(stage & (id<=6 ? 7u:15u))<<shift[id];
    if(stage>=8)p.ctl[1]|=high[id];
    p.fetch|=fetch;
    p.flush|=1u<<flush[id];
    p.pipe[p.count++]=pipe;
    p.stages[pipe.layer][side]=id;
    return true;
}
// Each DMA rectangle has its own CTL stage, but both use one fetch/flush
// bit. Restrict parallel fetch to bounded unscaled RGB. Charge each
// rectangle the full padded row and metadata even before a UBWC upgrade.
inline bool eligiblePair(const View &a,const View &b,U hz){
    if(a.image.fmt==Format::NV12 || b.image.fmt==Format::NV12 ||
       a.rotation!=Rotation::R0 || b.rotation!=Rotation::R0 ||
       scaled(a) || scaled(b) || a.src.w>720 || b.src.w>720)return false;
    auto line=[](const View &v){
        return Fence(roundTo(v.src.w+63,64))*4+128;
    };
    auto maximum=a.src.h>b.src.h?a.src.h:b.src.h;
    return (line(a)+line(b))*maximum*hz*5<=4500000000ull*4;
}
inline bool appendSecond(Plan &p,Pipe q){
    if(q.id<5 || q.id>10 || q.layer>=maxLayers || p.count>=maxPipes ||
       p.stages[q.layer][0] || !(p.fetch&(1u<<(q.id-5))) || p.paired(q.id))return false;
    const U reg=q.id<9?2:4,shift=8+4*((q.id-5)%4);
    p.ctl[reg]|=(5+q.layer)<<shift;
    p.seconds|=1u<<p.count;
    p.dual|=1u<<q.id;
    p.pipe[p.count++]=q;
    p.stages[q.layer][0]=q.id;
    return true;
}
inline Reject allocate(const Frame &f,U features,Plan &out,U preferVig=0){
    if(!f.count || f.count>maxLayers || f.desktop>=f.count || !hwHz(f.hz))return Reject::Count;
    if(f.count>2 && !(features&Multi))return Reject::Disabled;
    Plan p{};
    const auto &primary=f.view[f.desktop].image;
    if(primary.w!=panelW || primary.h!=panelH){
        if(!(features&Destination) ||
           !((primary.w==1080 && primary.h==2400) ||
             (primary.w==720 && primary.h==1600)))return Reject::Desktop;
        p.logical=primary.w;
    }
    const U seam=primary.w/2;
    p.groups=f.count;
    p.ctl[0]=1u<<24;
    p.flush=(3u<<6)|(1u<<17);
    // Reserve the two auxiliary VIGs first for transformations or YUV.
    // Ordinary RGB goes on DMA when it fits. If it overflows the six
    // fetchers, move a whole layer to one idle VIG (two for two layers).
    // A wide layer can save two DMA fetchers, but must fit a single VIG.
    U mandatory=0,need=0,wide=0,narrow=0;
    for(U i=0;i<f.count;++i){
        const auto &v=f.view[i];
        auto error=check(v,features);
        if(error!=Reject::None)return error;
        if(i==f.desktop)continue;
        if(!fits(v.dst,primary.w,primary.h))return Reject::Geometry;
        const U bit=1u<<i;
        if((preferVig&bit) || v.image.fmt==Format::NV12 || scaled(v) || turn(v.rotation)){
            preferVig|=bit;
            ++mandatory;
            continue;
        }
        const auto d=v.dst;
        bool split=d.w>seam && d.x+16<=seam && d.x+d.w>=seam+16;
        need+=1+U(split);
        Fence bytes=Fence(v.src.w)*v.src.h*4;
        if(v.image.ubwc)bytes+=tiled(v.image.w,v.image.h).meta;
        if(bytes*f.hz*5<=4500000000ull*4)(split?wide:narrow)|=bit;
    }
    if(mandatory>2)return Reject::Exhausted;
    // Handle pressure before spilling to a VIG. Never pair split layers,
    // and never change the logical layer order or the number of scan pins.
    U partner[maxLayers]{},assigned[maxLayers]{},pairedLayers=0;
    if((features&Smart) && need>6 && need+mandatory<=maxPipes-2){
        for(U i=0;i<f.count && need>6;++i){
            if(!(narrow&(1u<<i)))continue;
            for(U j=i+1;j<f.count;++j){
                if(!(narrow&(1u<<j)) || !eligiblePair(f.view[i],f.view[j],f.hz))continue;
                partner[j]=i+1;
                pairedLayers|=(1u<<j)|(1u<<i);
                narrow&=~pairedLayers;
                --need;
                break;
            }
        }
    }
    while(need>6 || need+mandatory>maxPipes-2){
        if(mandatory==2 || !(wide|narrow))return Reject::Exhausted;
        // Keep wide layers split if the remaining VIGs can take narrow ones.
        bool takePair=wide && (need+mandatory>maxPipes-2 || !narrow || need-6>2-mandatory);
        auto &candidates=takePair?wide:narrow;
        U bit=candidates & (0u-candidates);
        preferVig|=bit;
        candidates^=bit;
        need-=takePair?2:1;
        ++mandatory;
    }
    // Spend only *spare* DMA slots on compressed 1:1 sources straddling
    // the seam. Never displace a wide pair or a required scaler. Keep
    // each side at least 128 pixels and prefer larger surfaces.
    U extraPairs=0;
    if(!p.logical && !pairedLayers && f.view[f.desktop].image.ubwc)while(need<6){
        U pick=0,area=0;
        for(U j=0;j<f.count;j++){
            const auto &v=f.view[j];
            const U bit=1u<<j;
            if(j==f.desktop || ((preferVig|extraPairs)&bit) || !v.image.ubwc ||
               v.dst.w<512 || v.dst.w>720 || v.dst.x>592 || v.dst.x+v.dst.w<848)continue;
            const U cost=v.src.w*v.src.h;
            if(cost>area){pick=bit;area=cost;}
        }
        if(!pick)break;
        extraPairs|=pick;++need;
    }
    U dma=5,vig=3;
    for(U i=0;i<f.count;i++){
        auto &v=f.view[i];
        auto s=v.src,d=v.dst;
        bool desktop=i==f.desktop;
        if(!i && v.alpha)return Reject::Format;
        if(desktop && (v.image.fmt!=Format::BGRA || d.w!=primary.w || d.h!=primary.h || s.w!=primary.w || s.h!=primary.h || scaled(v) || v.rotation!=Rotation::R0))
            return Reject::Desktop;
        bool useVig=(preferVig & (1u<<i))!=0;
        // Do not split a resampling filter at a non-integer phase or lose
        // chroma samples across the seam. Use one VIG within its BW limit.
        bool pair=desktop || (extraPairs&(1u<<i)) || (!useVig && d.w>seam && d.x+16<=seam && d.x+d.w>=seam+16);
        U first=desktop?1:useVig?vig:dma;
        if(partner[i])first=assigned[partner[i]-1];
        assigned[i]=first;
        if(!desktop && !partner[i] && (useVig ? ++vig>5 : (dma+=1+U(pair))>11))return Reject::Exhausted;
        for(U side=0;side<=U(pair);++side){
            Pipe pipe{first+side,i,s,d};
            if(pair){
                U cut=seam-d.x, w=side ? d.w-cut : cut;
                pipe.dst.x+=side?cut:0;
                pipe.src.x+=v.rotation==Rotation::R180 ? (side?0:s.w-cut) : (side?cut:0);
                pipe.src.w=pipe.dst.w=w;
            }
            Fence bytes=Fence(pipe.src.w)*pipe.src.h;
            bytes=v.image.fmt==Format::NV12 ? bytes*3/2 : bytes*4;
            // Charge uncompressed traffic including flags. No guessed UBWC ratio.
            if(v.image.ubwc)bytes+=ceilDiv(tiled(v.image.w,v.image.h).meta,1+U(pair));
            if(bytes*f.hz*5>4500000000ull*4)return Reject::Bandwidth;
            p.readBytes+=bytes;
            if(!(partner[i]?appendSecond(p,pipe):append(p,pipe,side)))return Reject::Exhausted;
        }
    }
    p.mm0=vote(p.readBytes,f.hz);
    if(!p.mm0)return Reject::Bandwidth;
    out=p;
    return Reject::None;
}
}
