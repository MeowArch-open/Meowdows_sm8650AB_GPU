// Mixed SM5 shader. Verify the descriptor pointed to by SP_PS_TEX_CONST
// rather than scanning for a magic pixel address anywhere in the stream.
if(effect){
    assert(q.objects==4 && s.draw.size==3 && s.draw.bindings[0].binding==163 &&
           s.draw.bindings[1].binding==176 && s.draw.bindings[2].binding==192);
    assert(s.draw.width==1080 && s.draw.height==2400);
    assert(packet[1024+40]==68 && packet[1024+42]==0x50013000);
    U images=0,samplers=0;
    for(U k=1024+0x4000;k+2<1024+0x8000;k++){
        U token=packet[k]&0xf7ffff7fu;
        if(token!=0x40a9e402 && token!=0x40a9e002)continue;
        assert(!packet[k+2] && packet[k+1]>=entry && !((packet[k+1]-entry)&3));
        const U offset=(packet[k+1]-entry)/4;
        assert(offset<sizeof(packet)/4-16);
        auto p=packet+offset;
        if(token==0x40a9e402){
            // 1013x679, flag data 64 x 176 aligned to 12 KiB.
            assert(p[0]==0x0c006883 && p[1]==(1013|(679<<15)));
            assert(p[2]==(0x20000002u|(4096u<<7)) && p[3]==(0x10000000u|688u));
            assert(p[4]==0x53003000 && p[5]==0x20000 && !p[6] && p[7]==0x53000000);
            assert(!p[8] && p[9]==192 && p[10]==0x8601);
            for(U n=11;n<16;++n)assert(!p[n]);
            images++;
        }else{
            assert(p[0]==0x92b && p[1]==0xfff00 && p[2]==16 && !p[3]);
            samplers++;
        }
    }
    assert(images==1 && samplers==1);
    // A video allocation with identical handle must not reach the RGBA
    // sampling path, even when its own NV12 layout is valid.
    wd::Header video{wd::resourceMagic,1280,720,1280,103,0,wd::paddedImage,0,0};
    assert(wd::validHeader(video));
    for(U j=0;j<q.objects;++j)if(batch.handles[j]==6){
        const auto saved=q.headers[j];
        q.headers[j]=&video;
        Draw tmp{};
        List l=batch.list;
        assert(!validateDraws(l,q.headers,tmp));
        q.headers[j]=saved;
    }
}
