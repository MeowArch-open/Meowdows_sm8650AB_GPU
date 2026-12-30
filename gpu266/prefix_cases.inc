// Build real incremental Set() submissions against synthetic objects.
// A displayed baseline holds one scan pin. Each FIFO entry owns another.
int main(){
    Node n{};
    n.scheduler.commands=1; n.trace.sourceHz=120; n.pacing.highResolution=true;
    bank.ready=true;
    Plane2 plane[16]{};
    for(U j=0;j<16;++j){
        auto z=j%8;
        auto &o=objects[j];auto &p=plane[j];
        o.handle=&o;o.scan=1;
        U w=z?320:1440,h=z?160:3200;
        o.header={w,h,w*4,87,0}; o.image={w*h/1024,j*5000,1,1};
        p={z,1,1,0,o.handle,{window+o.image.first*4096},{}};
        auto &v=p.PlaneAttributes;
        v.Rotation=z?3:1;
        v.SrcRect=v.DstRect=v.ClipRect={0,0,int(w),int(h)};
    }
    assert(extended266(plane[1].PlaneAttributes));
    auto add=[&](U index,U cnt=1,bool mode=false,bool shared=false){
        Request a{cnt,plane+index,{mode,true,shared},{}};
        assert(enter() && set266(n,a)==STATUS_SUCCESS);
    };
    auto latch=[&](){
        assert(n.display.request && state.pending.frame.count);
        if(state.live.frame.count){
            state.live.releaseOverlays();
            releaseScan(*state.live.object[state.live.frame.desktop]);
        }
        state.live=state.pending;state.pending={};n.display={};
        confirmed266=n.bus.tick=100;
    };
    auto finish=[&](){
        assert(!depth());state.live.releaseOverlays();
        releaseScan(*state.live.object[state.live.frame.desktop]);
        for(auto &o:objects)assert(o.scan==1);
        state.live={};stream.latest={};
    };
    for(U count=3;count<=8;count++){
        U order[]={9,10,11,12,13,14,15};
        bool first=true;
        do {
            stream.head=stream.tail=-2;
            Request check{count,plane,{true},{}};
            assert(check266(n,check));
            add(0,count,true);
            assert(promote(n));latch();
            for(U i=0;i<count-1;++i){
                add(order[i]);
                assert(previewNext266()==(i!=0));
                assert(!n.display.request && depth()==i+1);
                assert(promote(n));
                if(i+2<count)assert(!n.display.request && collecting266 && depth()==i+1);
            }
            assert(!collecting266 && !depth() && state.pending.combined==count-2);
            for(U z=0;z<count;z++){
                auto &r=state.pending.report[z];auto &v=r.PlaneAttributes;
                assert(r.LayerIndex==z && r.Enabled);
                assert(objects[z].scan==(z?2:3));
                if(z)assert(objects[z+8].scan==2);
                if(first)printf("%u %u %llu %d %d %u ",z,r.Enabled,r.PhysicalAddress.QuadPart,
                                 v.SrcRect.right,v.SrcRect.bottom,v.Rotation);
            }
            if(first)puts("");
            first=false;
            latch();finish();
        }while(std::next_permutation(order,order+count-1));
    }
    for(U which=0;which<11;++which){
        add(0,4,true);assert(promote(n));latch();add(9);
        if(which==0)add(1);                 // same layer must get a separate tick
        if(which==1)add(10,1,false,true);    // shared-primary transition
        if(which==2)add(0,4,true);          // mode change
        if(which==3){plane[2].Enabled=0;add(2);plane[2].Enabled=1;}
        if(which==4)n.preempt=1;
        if(which==5)n.bus.tick=15100;
        if(which==6)n.trace.sourceHz=60;
        if(which==7)n.pacing.highResolution=false;
        if(which==8){
            cadence.urgent=true;
            for(U delta: {0u,2999u,3000u,8900u,14999u}){
                n.bus.tick=confirmed266+delta;
                assert(promote(n) && collecting266 && !n.display.request && depth()==1);
            }
            n.bus.tick=confirmed266+15000;
        }
        if(which==9){
            add(10);
            auto &item=stream.entries[U(stream.head+1)%displayDepth];
            ++item.layers.report[1].PlaneAttributes.DstRect.left;
        }
        if(which==10){
            add(10);assert(previewNext266());
            add(11); // count changed, must recompute even with a cached group
            ++objects[10].image.first;
            auto saved=stream.head;
            assert(!promote(n) && stream.head==saved && depth()==3 && !n.display.request);
            --objects[10].image.first;
            assert(promote(n) && state.pending.combined==2);
        }else{
            assert(promote(n) && n.display.request && state.pending.combined==0);
        }
        latch();
        n.preempt=0;n.pacing.highResolution=true;n.trace.sourceHz=120;n.bus.tick=20000;
        if(depth()){assert(promote(n));latch();}
        finish();
    }
}
