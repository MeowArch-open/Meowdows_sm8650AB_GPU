// Decode every conditional group emitted by the real A750 encoder. Model
// only CP packet traversal and memory writes, never pixel output.
if(batch.list.operations==3){
    static U control[pm4::arenaBytes/4];
    const U words=sizeof(packet)/4;
    for(U skip=0;skip<3;skip++){
        g267::Cut c{i,0x89u+skip,skip};
        auto bad=c; bad.tag=0;
        assert(!gpu::record(s,entry,packet,words,&bad));
        bad=c;bad.skip=3;
        assert(!gpu::record(s,entry,packet,words,&bad));
        bad=c;bad.slot=(i+1)%slots;
        assert(!gpu::record(s,entry,packet,words,&bad));
        assert(gpu::record(s,entry,packet,words,&c)==pm4::passWords);
        for(U through=skip+1;through<=4;through++){
            const bool stop=through<=3;
            auto barrier=+[](){};
            assert(c.prepare(control,barrier));
            auto p=c.memory(control);
            assert(!c.prefix(control,3,false));
            U current=skip,groups=0,draws=0,expectedEnd=0;
            bool inside=false,stopped=false;
            U pos=1024+pm4::passHead,end=1024+packet[290];
            while(pos<end){
                U header=packet[pos],kind=header>>28,op=(header>>16)&127;
                U n=kind==4?(header&127):(header&0x3fff);
                assert((kind==4 || kind==7) && n && pos+n<end);
                auto a=&packet[pos+1];pos+=n+1;
                if(kind!=7)continue;
                if(op==0x44){
                    assert(!inside && !expectedEnd && n==6 && current>skip);
                    assert(a[0]==c.gate() && !a[1] && a[2]==c.gate() && !a[3] && a[4]==2);
                    assert(a[5] && pos+a[5]<=end);
                    ++groups;
                    if(!p[0]){pos+=a[5];continue;}
                    expectedEnd=pos+a[5];
                }else if(op==0x43 && a[0]==0x40000){
                    assert(!inside && n==3 && ((current==skip)==(!expectedEnd)));
                    inside=true;
                }else if(op==0x38){
                    assert(inside && draws==current-skip);
                    ++draws;
                }else if(op==0x3d){
                    assert(inside && n==3 && current<3 && draws==current+1-skip);
                    assert(a[0]==c.stamp(current) && !a[1] && a[2]==c.tag);
                    assert(!expectedEnd || pos==expectedEnd);
                    control[(a[0]-pm4::base)/4]=a[2];
                    inside=false;expectedEnd=0;
                    if(++current==through){
                        assert(c.stop(control,barrier) && !c.stop(control,barrier));
                        stopped=true;
                    }
                }
            }
            assert(pos==end && !inside && !expectedEnd && groups==2-skip);
            assert(stopped==stop && current==(stop?through:3) && draws==current-skip);
            assert(c.prefix(control,3,stop)==current && !c.prefix(control,3,!stop));
            p[16+skip]=0;assert(!c.prefix(control,3,stop));
            p[16+skip]=c.tag+1;assert(!c.prefix(control,3,stop));
            p[16+skip]=c.tag;p[19]=c.tag;assert(!c.prefix(control,3,stop));
            p[19]=0;p[16+g267::Cut::limit]=0;assert(!c.prefix(control,3,stop));
        }
    }
    memset(packet,0xa5,sizeof(packet));
}
