#define TEST_LIMIT 8
// Called after registerPath and attach in proof::run. The five normal opens
// are mapped by the existing ABI test. Open three more to exercise all slots.
static U testPresentPlanes() {
    static_assert(images == 5);
    HANDLE extra[3]{}, alias{}, fifth{};
    // test_wddm.cpp closed local[layer] during the shared writer test.
    CHECK(!open(compositor, layer+1, true, fifth));
    for(U j=0;j<3;j++){
        CHECK(!create(images+j));
        CHECK(!open(compositor, images+j+1, false, extra[j]));
    }
    CHECK(!open(compositor, 2, true, alias));
    DXGK_PRESENTMULTIPLANEOVERLAYLIST items[8]{};
    DXGK_PRESENTMULTIPLANEOVERLAYINFO list{};
    DXGKARG_PRESENT p{};
    list.pPlaneList = items;
    p.pPresentMultiPlaneOverlayInfo = &list;
    p.Flags.Value = 0x1004;
    for (U i=0; i<8; ++i) {
        auto &v = items[i];
        v.LayerIndex = i;
        v.Enabled = 1;
        v.hDeviceSpecificAllocation = i==layer ? fifth : i<images ? local[i] : extra[i-images];
        if (i<images) {
            auto o = adapter.views[ULONG_PTR(v.hDeviceSpecificAllocation) & 4095].object;
            v.SegmentId = 1;
            v.PhysicalAddress.QuadPart = window + o->image.first * pageBytes;
        } else {
            v.SegmentId = DXGK_SEGMENT_ID_SYSTEMMEMORY;
            v.PhysicalAddress.QuadPart = -1;
        }
    }
    const bool saved = mini::extendedReady;
    auto call = [&](U count, HANDLE ctx) {
        list.PlaneListCount = count;
        return ddi.DxgkDdiPresent(ctx, &p);
    };
    mini::extendedReady = false;
    CHECK(!call(2, &shell));
    CHECK(call(3, &shell) == STATUS_INVALID_PARAMETER);
    mini::extendedReady = true;
    for (U flag=0x1004; flag<=0x100c; flag+=8) {
        p.Flags.Value = flag;
        for (U n=1;n<=8;n++) {
            const NTSTATUS expected = n > TEST_LIMIT ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
            auto status = call(n, &shell);
            if (status != expected) {
                const U result[] = {n, U(status), U(mpoAudit.list), U(mpoAudit.entry),
                                    U(mpoAudit.placement), U(mpoAudit.owner), U(mpoAudit.surface)};
                char message[] = "00000000 00000000 00000000 00000000 00000000 00000000 00000000\n";
                for (U j=0; j<7; ++j)
                    for (U k=0; k<8; ++k)
                        message[9*j+k]="0123456789abcdef"[(result[j]>>(28-k*4))&15];
                output(2, message, sizeof message-1);
                return 90+n;
            }
            CHECK(call(n, nullptr) == expected);
        }
    }
    CHECK(call(9, nullptr) == STATUS_INVALID_PARAMETER);
    items[0].LayerIndex = 4;
    items[1].LayerIndex = 3;
    CHECK(call(2, &shell) == (TEST_LIMIT==2 ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS));
    items[0].LayerIndex = 0;
    items[1].LayerIndex = 1;
    CHECK(call(0, &shell) == STATUS_INVALID_PARAMETER);
    items[0].LayerIndex = 7;
    CHECK(call(1, &shell) == (TEST_LIMIT==2 ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS));
    items[0].Enabled = 0;
    CHECK(call(1, &shell) == (TEST_LIMIT==2 ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS));
    items[0].Enabled = 1;
    items[0].LayerIndex = 8;
    CHECK(call(1, &shell) == STATUS_INVALID_PARAMETER);
    items[0].LayerIndex = 0;
#if TEST_LIMIT == 8
    // The last entry aliases a non-first handle or allocation. Check both.
    items[7].hDeviceSpecificAllocation = local[1];
    CHECK(call(8, &shell) == STATUS_INVALID_PARAMETER);
    CHECK(call(8, nullptr) == STATUS_INVALID_PARAMETER);
    items[7].hDeviceSpecificAllocation = alias;
    CHECK(call(8, &shell) == STATUS_INVALID_HANDLE);
    items[7].hDeviceSpecificAllocation = local[layer];
    CHECK(call(8, &shell) == STATUS_INVALID_HANDLE);
    items[7].hDeviceSpecificAllocation = writer;
    CHECK(call(8, &shell) == STATUS_INVALID_HANDLE);
    items[7].hDeviceSpecificAllocation = extra[2];
    items[7].LayerIndex = 2;
    CHECK(call(8, &shell) == STATUS_INVALID_PARAMETER);
    items[7].LayerIndex = 7;
    items[7].Enabled = 0;
    CHECK(!call(8, &shell));
    items[7].Enabled = 1;
    items[4].PhysicalAddress.QuadPart += pageBytes;
    CHECK(call(8, &shell) == STATUS_INVALID_PARAMETER);
    items[4].PhysicalAddress.QuadPart -= pageBytes;
    auto &h = adapter.views[ULONG_PTR(local[3]) & 4095].object->header;
    const U previous = h.format;
    h.format = 28;
    CHECK(!call(8, &shell));
    h.format = 103;
    CHECK(call(8, &shell) == STATUS_INVALID_PARAMETER);
    {
        // Reuse a live open to test the exact redirected allocation ABI.
        auto &image = adapter.views[ULONG_PTR(local[3]) & 4095].object->image;
        auto savedHeader = h;
        auto pages = image.pages;
        h = {resourceMagic,1280,720,videoPitch(1280,720),103,0,paddedImage,0,0};
        image.pages = backingPages(h);
        DXGK_PRESENTALLOCATIONINFO in{};
        in.hDeviceSpecificAllocation = local[3];
        DXGKARG_PRESENT r{};
        r.Flags.RedirectedFlip = 1;
        r.NumSrcAllocations = 1;
        r.pAllocationInfo = &in;
        CHECK(!ddi.DxgkDdiPresent(&shell, &r));
        --image.pages;
        CHECK(ddi.DxgkDdiPresent(&shell, &r) == STATUS_INVALID_PARAMETER);
        ++image.pages;
        h.pitch -= 64;
        CHECK(ddi.DxgkDdiPresent(&shell, &r) == STATUS_INVALID_PARAMETER);
        h.pitch += 64;
        DXGK_ALLOCATIONLIST src[3]{};
        src[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = local[3];
        r = {};
        r.Flags.Flip = 1;
        r.pAllocationList = src;
        CHECK(ddi.DxgkDdiPresent(&shell, &r) == STATUS_INVALID_PARAMETER);
        h = savedHeader;
        image.pages = pages;
    }
    h.format = previous;
    CHECK(!call(8, &shell));
#endif
    mini::extendedReady = saved;
    CHECK(!close(compositor, fifth));
    CHECK(!close(compositor, alias));
    for(U j=0;j<3;j++){
        CHECK(!close(compositor, extra[j]));
        CHECK(!destroy(images+j));
    }
    return 0;
}
