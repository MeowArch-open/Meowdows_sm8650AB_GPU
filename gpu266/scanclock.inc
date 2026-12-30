// Page translations are local to the display device. A failed observation
// cannot disable scanout. Never call a clock setter or map a shared range.
struct MdpReader {
    PULONG pll,rcg;
    g266::ScanClock log;
    void open(Node &n){
        log={};
        if(assigned(n,g266::rcgPage,pageBytes,false))log.assigned|=1;
        if(assigned(n,g266::pllPage,pageBytes,false))log.assigned|=2;
        if(log.assigned!=3)return;
        rcg=IO::map(g266::rcgPage);
        if(rcg){
            log.mapped=1;
            pll=IO::map(g266::pllPage);
            if(pll)log.mapped|=2;
        }
    }
    void sample(U done){
        log.capture([&](bool parent,U off){
            return U(READ_REGISTER_ULONG((parent?pll:rcg)+off/4));
        },done);
    }
    void close(){IO::close(pll);IO::close(rcg);}
};
static MdpReader mdpReader;
