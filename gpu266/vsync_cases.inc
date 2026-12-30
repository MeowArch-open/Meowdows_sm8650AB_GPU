static void collectCase(U enable,U disable){
    auto &s=stream.latest.layers;
    printf("%u %u",enable,disable);
    for(U i=0;i<s.planes;i++){
        auto &r=s.report[i];
        const auto &v=r.PlaneAttributes;
        printf(" %u %u %llu %d %d %u",r.LayerIndex,r.Enabled,
               r.PhysicalAddress.QuadPart,v.SrcRect.right,v.SrcRect.bottom,v.Rotation);
    }
    puts("");
}
int main(){
    Node n{};n.scheduler.commands=1;bank.ready=true;
    for(U count=2;count<=LIMIT;count++){
        Plane2 a[LIMIT]{};
        for(U i=0;i<count;i++){
            auto &o=objects[i];auto &p=a[i];
            o.handle=&o;o.scan=1;
            U w=i?320:1440,h=i?160:3200;
            o.header={w,h,w*4,87,0};o.image={w*h/1024,i*5000,1,1};
            p={i,1,1,0,o.handle,{window+o.image.first*4096},{}};
            auto &v=p.PlaneAttributes;
            v.Rotation=i?3:1;
            v.SrcRect=v.DstRect=v.ClipRect={0,0,int(w),int(h)};
        }
        U mask=(1u<<count)-1;
        Request req{count,a,{true},{}};
        assert(!setVERSION(n,req));
        collectCase(mask,0);
        Request one{1,&a[count-1],{false},{}};
        assert(!setVERSION(n,one));
        collectCase(mask,0);
        for(U j=1;j<count;++j){
            auto &p=a[j];p.Enabled=0;
            one.pPlanes=&p;
            assert(!setVERSION(n,one));
            mask&=~(1u<<j);
            collectCase(mask,1u<<j);
        }
        releaseScan(*stream.latest.primary);stream={};
    }
}
