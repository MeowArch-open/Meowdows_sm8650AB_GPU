struct ExtendedIO {
    PULONG page[8],csc[2];
    bool open(){
        page[2]=state.io.pipes[0];page[3]=companion.regs;
        for(U id=3;id<=10;id++){
            U pa=g266::pipeBase(id);
            if(!page[id-3])page[id-3]=IO::map(pa,true);
            if(!page[id-3])return false;
            if(id<5 && !(csc[id-3]=IO::map(pa+pageBytes,true)))return false;
        }
        return true;
    }
    void close(){
        for(auto &p:csc)IO::close(p);
        for(U i=0;i<8;++i)if(i!=2 && i!=3)IO::close(page[i]);
        page[2]=page[3]=nullptr;
    }
    PULONG reg(U id,U off){return (off<pageBytes?page[id-3]:csc[id-3])+(off%pageBytes)/4;}
    U read(U id,U off){return READ_REGISTER_ULONG(reg(id,off));}
    void write(U id,U off,U value){WRITE_REGISTER_ULONG(reg(id,off),value);}
    void ctl(U off,U value){state.io.ctl(off,value);}
    U mix(U m,U off){return state.io.mix(m,off);}
    void mix(U m,U off,U value){state.io.mix(m,off,value);}
};
static ExtendedIO ext;
static g266::Bank bank;
static constexpr U features275=g266::All|g266::Smart;
struct Route266 {
    const g266::Plan &plan;
    U read(U id,U off) {
        U v=state.io.bus->read(id,off);
        if(id!=screen::ctl)return v;
        if(off==dpu::fetch)return v==plan.fetch?dpu::inheritedFetch:~0u;
        for(U k=0;k<5;k++)if((off&~4u)==g266::ctlOffset[k])
            return v==plan.ctl[k]?(k?0:dpu::inherited):~0u;
        return v;
    }
};
