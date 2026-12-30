    // One layer every 0.2 ms. Timer deadlines fall between the 2nd/3rd
    // and after the 7th. Let the hardware hold the first scheduled frame
    // until all inputs arrive. The second latch drains any remaining updates.
    U order[]={9,10,11,12,13,14,15};
    U cases=0;
    for (U busy=0;busy<2;busy++) {
#if TEST_VERSION >= 252
        cadence.urgent=bool(busy);
#endif
        U casesBefore=cases;
        U expected=(busy && TEST_VERSION==252)?2u:7u;
        U firstUpdates=0, latches=0;
        do {
            stream.head=stream.tail=-2;
            Request check{8,plane,{true},{}};
            assert(check266(n,check));
            add(0,8,true);
            assert(promote(n)); latch();
            U arrived=0;
            for (U us=0;us<=1500;us+=100) {
                n.bus.tick=100+10*us;
                if (!(us%200) && arrived<7) add(order[arrived++]);
                assert(promote(n));
                if(!n.display.request) {
                    assert(us < (expected==2 ? 300u : 1200u));
                    assert(collecting266 && depth()==arrived);
                } else {
                    assert(us >= (expected==2 ? 300u : 1200u));
                    assert(state.pending.combined+1==expected && depth()==arrived-expected);
                }
            }
            assert(arrived==7 && n.display.request);
            firstUpdates+=state.pending.combined+1;
            latch(); ++latches;
            if (depth()) {
                assert(expected==2 && depth()==5);
                n.bus.tick=15100;
                assert(promote(n) && n.display.request && state.pending.combined==4);
                latch(); ++latches;
            }
            // DPU slots are bottom first. OS reports are top first.
            U seen=0;
            for(U i=0;i<8;++i){
                U z=state.live.z[i];
                assert(z<8 && !(seen&(1u<<z)));
                seen|=1u<<z;
                auto *o=objects+(z?8+z:0);
                assert(state.live.object[i]==o);
                auto &r=state.live.report[z];
                assert(r.Enabled && r.LayerIndex==z && r.PhysicalAddress.QuadPart==window+o->image.first*4096ull);
            }
            assert(seen==255);
            for(U j=1;j<8;++j) {
                assert(objects[j].scan==1 && objects[8+j].scan==2);
            }
            finish(); ++cases;
        }while(std::next_permutation(order,order+7));
        U ncases=cases-casesBefore;
        assert(ncases==5040 && firstUpdates==expected*ncases && latches==ncases*(expected==7?1:2));
        printf("G%u busy=%u first=%u latches=%u cases=%u\n",TEST_VERSION,busy,firstUpdates/ncases,latches/ncases,ncases);
    }
    assert(cases==10080);
}
