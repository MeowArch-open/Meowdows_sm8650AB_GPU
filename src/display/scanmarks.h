#pragma once
// Offline instrument for the SM8650 command-mode path. No writes, interrupts,
// wait loops or synthesized completion. Keep the TE and MDP sources separate.
namespace zorn::scanmarks {
using Word=unsigned int;
using Tick=unsigned long long;
constexpr Tick mask=(Tick(1)<<56)-1;
struct Sample {
    Tick panel,mdp;
    Word control,initial,line,rdFrame,writeLine,interfaceLine,valid;
};
enum : Word {Panel=1, Mdp=2, Lines=4};

template<class Read> Tick stamp(Read &read,Word low){
    // Each value is latched by hardware, but the latch may change as we read.
    Word hi=read(low+4),lo=read(low);
    if(hi>0xffffff || hi!=read(low+4) || lo!=read(low))return 0;
    Tick t=(Tick(hi)<<32)|lo;
    return t==mask?0:t;
}
template<class Read> Sample capture(Read &read){
    Sample s{};
    s.control=read(0x210);
    if(s.control==0x21){
        s.panel=stamp(read,0x214);
        s.mdp=stamp(read,0x21c);
        if(s.panel)s.valid|=Panel;
        if(s.mdp)s.valid|=Mdp;
    }
    // Check for a change of frame, high line bits, or reset during the observation.
    // The low line count may advance. Keep raw values, not modulo-panel guesses.
    s.initial=read(0x294);
    Word upper=read(0x2dc)&65535,word=read(0x298);
    s.rdFrame=word>>16;
    s.line=(upper<<16)|(word&65535);
    s.writeLine=read(0x2b0);
    s.interfaceLine=read(0xb0)&65535;
    Word end=read(0x298);
    if(s.initial!=~Word(0) && word!=~Word(0) && end!=~Word(0) && end>>16==s.rdFrame &&
       (end&65535)>=(word&65535) && upper==(read(0x2dc)&65535) && s.initial==read(0x294))
        s.valid|=Lines;
    if(s.control!=read(0x210)){
        s.valid&=Lines;
        s.panel=s.mdp=0;
    }
    return s;
}
// Two observations of a hardware latch cannot distinguish a missed read from
// a missing pulse. Return the observed delta only, with an explicit unknown.
constexpr bool delta(const Sample &before,const Sample &after,Word src,Tick &ticks){
    ticks=0;
    if((src!=Panel && src!=Mdp) || !(before.valid&after.valid&src))return false;
    Tick a=src==Panel?before.panel:before.mdp;
    Tick b=src==Panel?after.panel:after.mdp;
    const Tick d=(b-a)&mask;
    if(!a || !b || d>19200000/20)return false;
    ticks=d;
    return true;
}
}
