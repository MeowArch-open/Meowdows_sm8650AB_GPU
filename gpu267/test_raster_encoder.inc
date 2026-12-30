// Only the encoder's state area, never arbitrary program binary/texture data.
const U ops = (rasterCase & 16) ? 3 : 1;
assert(batch.list.operations == ops);
const U primitive = (rasterCase & 32) ? ((rasterCase & 8) ? 2 : 1) :
                    ((rasterCase & 8) ? 5 : 4);
const U flags = rasterCase & (primitive>=4 ? 7u : 5u);
assert(s.draw.rasterFlags==flags && s.draw.topology==primitive);
auto one=[](U header,U reg){return (header&0xf7ffff7f)==(0x40000001|(reg<<8));};
constexpr U regs[]={0x8090,0x8000,0x9108,0x9809,0x9307};
U count=0;
for(U k=1024+0x4000;k+1<1024+0x8000;k++){
    for(U reg:regs){
        if(!one(packet[k],reg))continue;
        assert(count<ops*5 && regs[count%5]==reg);
        const bool reset=count/5==1;
        const U f=reset?0:flags;
        const U cull=reset?2u:(rasterCase?1u:0u);
        const U expect[]={
            ((f&2)?0x10u:0x2010u)|((f&1)?0u:4u)|cull,
            (f&4)?0xe6u:0xe0u,(f&2)?2u:3u,(f&2)?2u:3u,(f&2)?2u:3u};
        assert(packet[k+1]==expect[count%5]);
        ++count;
        break;
    }
}
assert(count==ops*5);
auto original=s.draw;
auto accepts=[&](){return references(original,[](U,U,bool){return true;});};
assert(accepts());
for(U j=3;j<32;j++){
    original.rasterFlags=flags|(1u<<j);
    assert(!accepts());
}
original.rasterFlags=2;
for(U j=1;j<=3;j++){
    original.topology=j;
    assert(!accepts());
}
