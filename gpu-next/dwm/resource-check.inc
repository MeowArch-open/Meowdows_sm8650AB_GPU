#include "../allocation.h"
// Match the relative callback slots observed in this K80 d3d11.dll.
#define SLOT(x)                                                                                    \
    (__builtin_offsetof(D3DDDI_DEVICECALLBACKS, x) -                                               \
     __builtin_offsetof(D3DDDI_DEVICECALLBACKS, pfnRenderCb))
static_assert(SLOT(pfnMakeResidentCb) == 0xb8 &&
              SLOT(pfnWaitForSynchronizationObjectFromGpuCb) == 0xd8 &&
              SLOT(pfnCreatePagingQueueCb) == 0xe8);
#undef SLOT
static U made, ready, sends, frees, queues, closed, waits, writes, active, scenario;
static unsigned char mapped[288 * 1024], pixels[64];
static U unlocks, implicit, empty, lockAttempts;
static wd::Header header;
// Only this test executable exports the synthetic runtime's command pointers.
extern "C" {
__declspec(dllexport) const void *recorded[] = {&command, allocations, patches, &header};
__declspec(dllexport) U recordedLength;
__declspec(dllexport) U fixture[2048];
}
#include "input-check.inc"
static DWORD resourceCases(D3D10_2DDI_ADAPTERFUNCS &table, D3D10DDI_HADAPTER a,
                           D3D10DDIARG_CREATEDEVICE &deviceArgs) {
    cb.pfnCreatePagingQueueCb = [](HANDLE, D3DDDICB_CREATEPAGINGQUEUE *p) -> HRESULT {
        if (queues++ || p->Priority || p->PhysicalAdapterIndex)
            return E_INVALIDARG;
        p->hPagingQueue = 0x41;
        p->hSyncObject = 0x42;
        return S_OK;
    };
    cb.pfnDestroyPagingQueueCb = [](HANDLE, const D3DDDI_DESTROYPAGINGQUEUE *p) -> HRESULT {
        if (closed++ || p->hPagingQueue != 0x41)
            return E_INVALIDARG;
        return S_OK;
    };
    cb.pfnMakeResidentCb = [](HANDLE, D3DDDI_MAKERESIDENT *p) -> HRESULT {
        if ((scenario == 74 || scenario == 75 || scenario == 77 || scenario >= 90) && p->NumAllocations == 2) {
            if (p->hPagingQueue != 0x41 || !p->AllocationList ||
                p->AllocationList[0] != 7 || p->AllocationList[1] != 8 || made++)
                return E_INVALIDARG;
            if (scenario == 77 || scenario == 92)
                return E_OUTOFMEMORY;
            p->PagingFenceValue = 0x123400000000ull + active;
            return E_PENDING;
        }
        if (p->hPagingQueue != 0x41 || p->NumAllocations != 1 || !p->AllocationList ||
            *p->AllocationList != active || ready == active)
            return E_INVALIDARG;
        made++;
        if (scenario == 7)
            return E_OUTOFMEMORY;
        if (scenario == 4) {
            ready = active;
            return S_OK;
        }
        p->PagingFenceValue = 0x123400000000ull + active;
        return E_PENDING;
    };
    cb.pfnWaitForSynchronizationObjectFromGpuCb =
        [](HANDLE, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *p) -> HRESULT {
        if (p->hContext != HANDLE(3) || p->ObjectCount != 1 || *p->ObjectHandleArray != 0x42 ||
            *p->MonitoredFenceValueArray != 0x123400000000ull + active)
            return E_INVALIDARG;
        if (scenario == 8 || scenario == 75 || scenario == 91)
            return E_FAIL;
        ready = active;
        waits++;
        return S_OK;
    };
    cb.pfnWaitForSynchronizationObjectFromCpuCb =
        [](HANDLE, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *p) -> HRESULT {
        if (p->hAsyncEvent || p->ObjectCount != 1 || *p->ObjectHandleArray != 0x42 ||
            *p->FenceValueArray != 0x123400000000ull + active)
            return E_INVALIDARG;
        ready = active;
        waits++;
        return S_OK;
    };
    cb.pfnAllocateCb = [](HANDLE, D3DDDICB_ALLOCATE *r) -> HRESULT {
        if (r->NumAllocations != 1 || r->PrivateDriverDataSize != sizeof header)
            return E_FAIL;
        header = *static_cast<const wd::Header *>(r->pPrivateDriverData);
        if (!wd::validHeader(header))
            return E_FAIL;
        r->pAllocationInfo2->hAllocation = active = scenario >= 73 && active ? active + 1 : 7;
        return S_OK;
    };
    cb.pfnDeallocateCb = [](HANDLE, const D3DDDICB_DEALLOCATE *r) -> HRESULT {
        if(scenario==2490 && !r->hResource && r->NumAllocations==1 &&
           r->HandleList && *r->HandleList==8){++frees;return S_OK;}
        if (!r->hResource || (scenario >= 45 && scenario < 68 && (unlocks != writes || frees)))
            return E_FAIL;
        frees++;
        return S_OK;
    };
    cb.pfnLockCb = [](HANDLE, D3DDDICB_LOCK *r) -> HRESULT {
        if (scenario >= 93 && scenario <= 99) {
            if (r->Flags.DonotWait != (scenario != 97) || !r->Flags.WriteOnly ||
                !r->Flags.LockEntire || r->Flags.ReadOnly || r->hAllocation != active ||
                r->Flags.Discard != (scenario == 96))
                return E_UNEXPECTED;
            if (!lockAttempts++) {
                if (scenario == 93 || scenario == 96 || scenario == 97)
                    return D3DERR_WASSTILLDRAWING;
                if (scenario == 94)
                    return DXGI_ERROR_WAS_STILL_DRAWING;
                if (scenario == 95)
                    return DXGI_DDI_ERR_WASSTILLDRAWING;
                if (scenario == 98)
                    return E_OUTOFMEMORY;
            }
            r->pData = mapped;
            ++writes;
            return S_OK;
        }
        if(scenario==2480 || scenario==2490){
            if(!r->Flags.WriteOnly || !r->Flags.LockEntire || r->hAllocation!=active ||
               wd::storageBytes(header)>sizeof mapped)return E_INVALIDARG;
            r->pData=mapped;++writes;return S_OK;
        }
        U access = scenario == 34 || scenario == 40 ? writes + 1 : 1;
        if ((scenario >= 78 && scenario <= 83) || scenario >= 90)
            access = 3;
        if (scenario == 88 && !ready)
            return E_INVALIDARG;
        if (scenario == 46 || scenario == 47)
            access = scenario - 44;
        if (r->Flags.ReadOnly != (access == 2) || r->Flags.WriteOnly != (access == 1) ||
            !r->Flags.LockEntire || r->Flags.Discard || r->hAllocation != active ||
            wd::storageBytes(header) > sizeof mapped)
            return E_INVALIDARG;
        r->pData = mapped;
        writes++;
        return S_OK;
    };
    cb.pfnUnlockCb = [](HANDLE, const D3DDDICB_UNLOCK *r) -> HRESULT {
        if (scenario == 50)
            return E_FAIL;
        unlocks++;
        return r->NumAllocations == 1 && *r->phAllocations == active ? S_OK : E_INVALIDARG;
    };
    cb.pfnRenderCb = [](HANDLE, D3DDDICB_RENDER *r) -> HRESULT {
        sends++;
        recordedLength = r->CommandLength;
        if(scenario==2490){
            if(active!=8 || r->NumAllocations!=2 || allocations[0].hAllocation!=7 ||
               allocations[1].hAllocation!=8 || !allocations[0].WriteOperation ||
               allocations[1].WriteOperation || wd::renderOnly(header) ||
               header.w!=5 || header.h!=2 || header.pitch!=64)return E_FAIL;
        }else if (scenario == 74 || scenario == 75 || scenario == 77 || scenario >= 90) {
            if (!ready || ready != active || !waits || r->NumAllocations != 2 ||
                allocations[0].hAllocation != 7 || allocations[1].hAllocation != 8 ||
                !validBytes(command))
                return E_FAIL;
        } else if (scenario >= 22 && scenario < 54) {
            if (r->NumAllocations != 2 || r->NumPatchLocations != 2 ||
                allocations[0].hAllocation != 7 || !allocations[0].WriteOperation ||
                allocations[1].hAllocation != 8 || allocations[1].WriteOperation ||
                !validBytes(command))
                return E_FAIL;
        } else if (scenario >= 62 && scenario <= 67) {
            const U dst = scenario == 63 || scenario == 66 ? 7 : 8;
            if (r->NumAllocations != 1 || r->NumPatchLocations != 1 ||
                allocations[0].hAllocation != dst || !allocations[0].WriteOperation)
                return E_FAIL;
        } else if (ready != active || r->NumAllocations != 1 || r->NumPatchLocations != 1 ||
                   allocations[0].hAllocation != active || !allocations[0].WriteOperation)
            return E_FAIL;
        r->pNewCommandBuffer = &command;
        r->NewCommandBufferSize = sizeof(command);
        r->pNewAllocationList = allocations;
        r->pNewPatchLocationList = patches;
        r->NewAllocationListSize = r->NewPatchLocationListSize = limit;
        return S_OK;
    };
    if (scenario >= 11)
        cb.pfnEscapeCb = [](HANDLE, const D3DDDICB_ESCAPE *r) -> HRESULT {
            auto &msg = *static_cast<Control *>(r->pPrivateDriverData);
            if (msg.action == Action::Inspect && r->PrivateDriverDataSize == sizeof(Observation)) {
                auto &v = static_cast<Observation *>(r->pPrivateDriverData)->value;
                implicit += v.kind == 11;
                empty += v.kind == 12;
            }
            if (msg.action == Action::Register) {
                // Test the signed DDI up to batching. Compilation and real
                // descriptor reflection are checked separately by validate_pairs.
                msg.module.id = 1;
            }
            return S_OK;
        };
#include "test_append.inc"
#include "test_upload.inc"
    CHECK(!table.pfnCreateDevice(a, &deviceArgs));
    auto h = deviceArgs.hDrvDevice;
    if(scenario>=2480 && scenario<=2494) {
        U w=scenario==2481?319:scenario==2486?640:scenario==2487?1152:scenario==2488?1440:scenario>=2483?960:320;
        U rows=scenario==2486?384:scenario==2487?2368:scenario==2488?3200:scenario>=2483?544:128;
        if(scenario==2491){w=720;rows=1600;}
        if(scenario==2492){w=1080;rows=2400;}
        if(scenario==2493 || scenario==2494){w=1013;rows=679;}
        D3D10DDI_MIPINFO mip{w,rows,1,w,rows,1};
        DXGI_DDI_PRIMARY_DESC primary{};
        primary.Flags=DXGI_DDI_PRIMARY_OPTIONAL;
        primary.ModeDesc.Width=w;primary.ModeDesc.Height=rows;
        primary.ModeDesc.Format=scenario<2483 || scenario==2489?DXGI_FORMAT_NV12:
                                scenario==2483?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_B8G8R8A8_UNORM;
        primary.ModeDesc.RefreshRate={120,1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList=&mip;
        r.ArraySize=r.MipLevels=r.SampleDesc.Count=1;
        r.ResourceDimension=D3D10DDIRESOURCE_TEXTURE2D;
        r.pPrimaryDesc=&primary;r.Format=primary.ModeDesc.Format;
        r.MiscFlags=0x20002;
        r.BindFlags=scenario==2489?0xa0:scenario==2482 || scenario==2483 || scenario==2484 || scenario>=2486 ? 0xa8:0x80;
        if(scenario>=2493){
            r.pPrimaryDesc=nullptr;
            r.MiscFlags=0;
            r.BindFlags=scenario==2493?0x28:0x08;
        }
        Texture t{};
        f.pfnCreateResource(h,&r,{&t},{HANDLE(9)});
        if(status)return U(status);
        if(scenario>=2493){
            CHECK(header.flags==wd::paddedImage && !t.presentable && !t.shared &&
                  header.pitch==4096 && wd::renderOnly(header)==(scenario==2493) &&
                  t.ubwc266==(scenario==2493));
            return 0;
        }
        CHECK(header.flags==wd::primaryImage && t.presentable && t.shared);
        CHECK(wd::renderOnly(header)==(scenario==2483 || scenario==2484 || scenario==2486 || scenario==2487 || scenario==2488 || scenario>=2490));
        CHECK(wd::scanBacking(header,wd::backingPages(header)));
        if(scenario==2491)CHECK(wd::attachmentPages(header)==1207 && header.pitch==2880);
        if(scenario==2492)CHECK(wd::attachmentPages(header)==2569 && header.pitch==4352);
        if(scenario==2486)CHECK(wd::attachmentPages(header)==242);
        if(scenario==2487)CHECK(wd::attachmentPages(header)+wd::linearPages(header)>4500);
        if(scenario==2488)CHECK(wd::attachmentPages(header)==4625 && !wd::scanBacking(header,4500));
        CHECK(t.ubwc266==wd::renderOnly(header));
        if(scenario==2480){
            CHECK(t.pitch==320 && wd::storageBytes(header)==61440);
            static unsigned char media[336*192];
            media[0]=33;media[336*127+319]=77;
            media[336*128]=81;media[336*191+319]=191;
            f.pfnResourceUpdateSubresourceUP(h,{&t},0,nullptr,media,336,0);
            CHECK(!status && unlocks==1 && writes==1);
            CHECK(mapped[0]==33 && mapped[40959]==77 && mapped[40960]==81 && mapped[61439]==191);
        }
        if(scenario==2490){
            unsigned char rows266[48]={};
            rows266[0]=71;rows266[43]=83;
            D3D10_DDI_BOX box{};box.back=1;
            box.top=11;box.bottom=13;box.left=11;box.right=16;
            f.pfnResourceUpdateSubresourceUP(h,{&t},0,&box,rows266,24,0);
            CHECK(!status && writes==1 && unlocks==1 && frees==1 && sends==1 &&
                  mapped[0]==71 && mapped[83]==83 && t.allocation==7 && t.ubwc266);
        }
        f.pfnDestroyResource(h,{&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees==(scenario==2490?2u:1u));
        return 0;
    }
    if (scenario >= 2320 && scenario <= 2326) {
        U width = scenario == 2321 ? 1115u : scenario == 2322 ? 1152u : 1064u;
        U height = scenario == 2321 ? 580u : 2356u;
        D3D10DDI_MIPINFO mip{width, height, 1, width, height, 1};
        DXGI_DDI_PRIMARY_DESC primary{};
        primary.Flags = DXGI_DDI_PRIMARY_OPTIONAL;
        primary.ModeDesc.Width = width;
        primary.ModeDesc.Height = height;
        primary.ModeDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        primary.ModeDesc.RefreshRate = {120, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &mip;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
        r.BindFlags = 0xa8;
        r.MiscFlags = 0x20002;
        r.pPrimaryDesc = &primary;
        r.Format = primary.ModeDesc.Format;
        if (scenario == 2323) primary.VidPnSourceId = 1;
        if (scenario == 2324) r.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (scenario == 2325) primary.ModeDesc.RefreshRate.Denominator = 0;
        if (scenario == 2326) r.BindFlags = 0x28;
        Texture t{}, other{};
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        if (status) return status;
        CHECK(t.width == width && t.height == height && t.shared && t.presentable);
        CHECK(header.flags == wd::primaryImage && header.refreshN == 120 &&
              t.pitch == wd::linearPitch(width, 87) && header.pitch == t.pitch);
        D3DDDI_OPENALLOCATIONINFO2 item{};
        item.hAllocation = active = 8;
        item.pPrivateDriverData = &header;
        item.PrivateDriverDataSize = sizeof header;
        D3D10DDIARG_OPENRESOURCE op{};
        op.NumAllocations = 1;
        op.pOpenAllocationInfo2 = &item;
        op.pPrivateDriverData = &header;
        op.PrivateDriverDataSize = sizeof header;
        f.pfnOpenResource(h, &op, {&other}, {HANDLE(10)});
        CHECK(!status && other.presentable && other.shared && other.pitch == t.pitch &&
              other.width == width && other.height == height);
        f.pfnDestroyResource(h, {&other});
        f.pfnDestroyResource(h, {&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 2);
        return 0;
    }
    if (scenario >= 93 && scenario <= 99) {
        const bool dynamic = scenario == 96;
        D3D10DDI_MIPINFO m{258, 258, 1, 258, 258, 1};
        if (dynamic)
            m = {256, 1, 1, 256, 1, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &m;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = dynamic ? D3D10DDIRESOURCE_BUFFER : D3D10DDIRESOURCE_TEXTURE2D;
        r.Format = dynamic ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_B8G8R8A8_UNORM;
        r.Usage = dynamic ? D3D10_DDI_USAGE_DYNAMIC : D3D10_DDI_USAGE_STAGING;
        r.BindFlags = dynamic ? D3D10_DDI_BIND_VERTEX_BUFFER : 0;
        r.MapFlags = D3D10_DDI_CPU_ACCESS_WRITE;
        Texture t{};
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        CHECK(!status && t.allocation && !t.mapped);
        auto map = dynamic ? f.pfnDynamicIABufferMapDiscard : f.pfnStagingResourceMap;
        auto unmap = dynamic ? f.pfnDynamicIABufferUnmap : f.pfnStagingResourceUnmap;
        auto mode = dynamic ? D3D10_DDI_MAP_WRITE_DISCARD : D3D10_DDI_MAP_WRITE;
        D3D10DDI_MAPPED_SUBRESOURCE out{mapped, 1, 1};
        map(h, {&t}, 0, mode, scenario == 97 ? 0 : D3D10_DDI_MAP_FLAG_DONOTWAIT, &out);
        CHECK(lockAttempts == 1);
        HRESULT first = status;
        if (scenario != 99) {
            CHECK(!out.pData && !out.RowPitch && !out.DepthPitch && !t.mapped &&
                  !writes && !unlocks && !sends && !device.s.writers && !device.s.stagingMaps);
            if (scenario == 97 || scenario == 98) {
                CHECK(FAILED(device.s.status) && device.s.status == status);
                return U(status);
            }
            // Preserve G202's incorrect callback for installed runtime replay.
            if (first != DXGI_DDI_ERR_WASSTILLDRAWING)
                return U(first);
            CHECK(!device.s.status && device.p.mapBusy == 1 && device.p.mapNoWait == 1 &&
                  device.p.mapBusyDynamic == dynamic && device.p.mapBusyDxgi == (scenario == 94) &&
                  device.p.mapBusyDdi == (scenario == 95));
            status = S_OK;
            map(h, {&t}, 0, mode, D3D10_DDI_MAP_FLAG_DONOTWAIT, &out);
        }
        CHECK(!status && !device.s.status && writes == 1 && t.mapped && out.pData == mapped &&
              out.RowPitch == (dynamic ? 256 : 1088));
        unmap(h, {&t}, 0);
        f.pfnDestroyResource(h, {&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 1 && unlocks == 1 && !sends && destroyed == 1);
        return U(first);
    }
    if (scenario >= 90 && scenario <= 92) {
        D3D10DDI_MIPINFO m{64, 1, 1, 64, 1, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &m;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        r.Usage = D3D10_DDI_USAGE_STAGING;
        r.MapFlags = 3;
        Texture dst{}, src{};
        f.pfnCreateResource(h, &r, {&dst}, {HANDLE(9)});
        f.pfnCreateResource(h, &r, {&src}, {HANDLE(10)});
        CHECK(!status && dst.allocation == 7 && src.allocation == 8 && !made);
        D3D10DDI_MAPPED_SUBRESOURCE out{};
        f.pfnStagingResourceMap(h, {&src}, 0, D3D10_DDI_MAP_READWRITE, 0, &out);
        CHECK(!status && out.pData == mapped && !made);
        f.pfnStagingResourceUnmap(h, {&src}, 0);
        CHECK(!status && !made);
        f.pfnResourceCopy(h, {&dst}, {&src});
        f.pfnFlush(h);
        CHECK(made == 1);
        if (scenario != 90) {
            CHECK(status == (scenario == 91 ? E_FAIL : E_OUTOFMEMORY) && !waits && !sends);
            return 0;
        }
        CHECK(!status && waits == 1 && sends == 1 && unlocks == 1);
        f.pfnDestroyResource(h, {&src});
        f.pfnDestroyResource(h, {&dst});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 2 && closed == queues);
        return 0;
    }
    if (scenario >= 84 && scenario <= 87)
        return inputCase(h, scenario);
    if ((scenario >= 78 && scenario <= 83) || scenario == 88 || scenario == 89) {
        D3D10DDI_MIPINFO m{64, 1, 1, 64, 1, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &m;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        r.Usage = D3D10_DDI_USAGE_STAGING;
        r.MapFlags = scenario == 79 ? 0 : scenario == 80 || scenario == 88 ? 1 : 3;
        r.BindFlags = scenario == 81 ? 8 : 0;
        if (scenario == 89) {
            m = {258, 258, 1, 258, 258, 1};
            r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
            r.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        }
        Texture t{};
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        if (status)
            return U(status);
        D3D10DDI_MAPPED_SUBRESOURCE out{};
        auto mode = scenario == 88 || scenario == 89 ? D3D10_DDI_MAP_WRITE : D3D10_DDI_MAP_READWRITE;
        f.pfnStagingResourceMap(h, {&t}, scenario == 82, mode, 0, &out);
        if (status)
            return U(status);
        CHECK(t.mapped && out.pData == mapped && writes == 1);
        CHECK(out.RowPitch == (scenario == 89 ? 1088 : 64) &&
              out.DepthPitch == (scenario == 89 ? 1088 * 258 : 64));
        f.pfnStagingResourceUnmap(h, {&t}, 0);
        CHECK(!status && unlocks == 1 && !t.mapped);
        if (scenario == 83) {
            D3D10DDI_HRESOURCE vb{&t};
            U stride = 8, off = 0;
            f.pfnIaSetVertexBuffers(h, 0, 1, &vb, &stride, &off);
            return U(status);
        }
        f.pfnDestroyResource(h, {&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 1 && !sends && closed == queues && made == waits);
        return 0x6200 + made;
    }
    if (scenario >= 68 && scenario <= 72) {
        // G200 rejected shared B8G8R8A8, bind 0xa8, misc 2. Sweep storage
        // boundaries with synthetic dimensions because G200 only recorded flags.
        U w = scenario == 72 ? 8193 : 4096;
        U rows = scenario == 68 ? 2046 : scenario == 69 ? 2048 :
                 scenario == 70 ? 4096 : scenario == 71 ? 4097 : 1;
        D3D10DDI_MIPINFO mip{w, rows, 1, w, rows, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &mip;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
        r.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        r.BindFlags = 0xa8;
        r.MiscFlags = 2;
        Texture t{};
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        if (status)
            return U(status);
        CHECK(t.presentable && t.shared && t.width == w && t.height == rows && made == 1 &&
              waits == 1 && wd::storageBytes(header) == 4ull*w*rows);
        f.pfnDestroyResource(h, {&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 1);
        return 0;
    }
    if (scenario >= 73 && scenario <= 77) {
        D3D10DDI_MIPINFO mip{64, 1, 1, 64, 1, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &mip;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        r.BindFlags = D3D10_DDI_BIND_VERTEX_BUFFER;
        Texture a{}, b{};
        f.pfnCreateResource(h, &r, {&a}, {HANDLE(9)});
        CHECK(!status && a.allocation == 7);
        if (scenario == 76) {
            f.pfnResourceUpdateSubresourceUP(h, {&a}, 0, nullptr, pixels, 64, 0);
            CHECK(!status && made == 1 && ready == 7 && waits == 1 && writes == 1 && unlocks == 1);
        } else if (scenario != 73) {
            f.pfnCreateResource(h, &r, {&b}, {HANDLE(10)});
            CHECK(!status && b.allocation == 8);
            f.pfnResourceCopy(h, {&a}, {&b});
            f.pfnFlush(h);
            if (scenario == 75 || scenario == 77) {
                CHECK(status == (scenario == 75 ? E_FAIL : E_OUTOFMEMORY) &&
                      made == 1 && !sends && !waits);
                return 0;
            }
            CHECK(!status && sends == 1 && made == waits && (made == 1 || made == 2));
            f.pfnDestroyResource(h, {&b});
        }
        f.pfnDestroyResource(h, {&a});
        f.pfnDestroyDevice(h);
        CHECK(!status && !device.s.context);
        return 0x6100 + made;
    }
    if (scenario >= 54 && scenario <= 61) {
        // The two G195 resource signatures. Geometry is synthetic, including
        // a padded row. The on-device rejection did not report dimensions.
        const bool red = fixture[0] == 61;
        const bool sample = wd::sampledColor(fixture[0]) && (scenario==55 || scenario==57);
        const bool alpha = fixture[0] == 65 || red;
        bool shared = scenario != 55 && scenario != 57;
        U w = scenario == 56 || scenario == 57 ? 193 : 1440;
        if (alpha)
            w = fixture[1];
        U height = alpha ? 32 : w == 193 ? 127 : 3200;
        D3D10DDI_MIPINFO mip{w, height, 1, w, height, 1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = &mip;
        r.ArraySize = r.MipLevels = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
        r.Format = scenario == 61 ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (alpha)
            r.Format = red ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_A8_UNORM;
        if(sample)r.Format=DXGI_FORMAT(fixture[0]);
        r.BindFlags = alpha ? fixture[2] : shared ? 0xa8 : 8;
        r.MiscFlags = shared ? 2 : 0;
        DXGI_DDI_PRIMARY_DESC primary{};
        if (scenario == 58)
            r.pPrimaryDesc = &primary;
        static unsigned char redRows[37*32];
        const bool uploadRed = red && fixture[3];
        D3D10_DDIARG_SUBRESOURCE_UP up{};
        if(uploadRed) {
            CHECK(w==32 && height==32 && fixture[3]<=37);
            up.pSysMem=redRows;
            up.SysMemPitch=fixture[3];
            redRows[0]=9;
            redRows[37*27+9]=85;
            redRows[37*31+31]=219;
            r.pInitialDataUP=&up;
        }
        Texture t{}, opened{};
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        if (scenario == 58 || scenario == 61)
            return status == E_INVALIDARG && !t.allocation && !made ? 0 : 1;
        if (status)
            return U(status);
        CHECK(t.format == r.Format && t.width == w && t.pitch == ((w * (alpha ? 1 : 4) + 63) & ~63u));
        CHECK(header.format == U(r.Format) && t.presentable == !!(r.BindFlags & 128) && made == 1 && waits == 1);
        if(uploadRed) {
            CHECK(writes==1 && unlocks==1 && header.pitch==64 && header.format==61);
            CHECK(mapped[0]==9 && mapped[64*27+9]==85 && mapped[64*31+31]==219);
            CHECK(!mapped[32] && !mapped[64*27+10]);
        }
        U bits = 0;
        const auto fmt=sample?DXGI_FORMAT(fixture[1]):r.Format;
        f.pfnCheckFormatSupport(h, fmt, &bits);
        CHECK(bits & D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE);
        if (red || wd::srgb(fmt)) {
            CHECK(bits == D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE);
        } else {
            CHECK(bits & D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET);
        }
        f.pfnCheckMultisampleQualityLevels(h, r.Format, 1, &bits);
        CHECK(bits == 1);
        TargetView view{};
        if (shared) {
            D3D10DDIARG_CREATERENDERTARGETVIEW rt{};
            rt.ResourceDimension = r.ResourceDimension;
            rt.hDrvResource = {&t};
            rt.Format = r.Format;
            rt.Tex2D.ArraySize = 1;
            f.pfnCreateRenderTargetView(h, &rt, {&view}, {});
            CHECK(!status && view.surface == &t);
            FLOAT color[4]{1, 0, 0, 1};
            f.pfnClearRenderTargetView(h, {&view}, color);
            f.pfnFlush(h);
            CHECK(!status && sends == 1 && command.ops[0].rgba == 0xff0000ffu);
            wd::Header payload = header;
            if (scenario == 59)
                payload.format = 87;
            D3DDDI_OPENALLOCATIONINFO2 info{};
            info.hAllocation = active = 8;
            info.pPrivateDriverData = &payload;
            info.PrivateDriverDataSize = sizeof payload;
            D3D10DDIARG_OPENRESOURCE open{};
            open.NumAllocations = 1;
            open.pOpenAllocationInfo2 = &info;
            open.pPrivateDriverData = &header;
            open.PrivateDriverDataSize = sizeof header;
            f.pfnOpenResource(h, &open, {&opened}, {HANDLE(11)});
            if (scenario == 59)
                return status == E_INVALIDARG && !opened.allocation ? 0 : 1;
            CHECK(!status && opened.format == r.Format && opened.allocation == 8);
        }
        view = {};
        D3D11DDIARG_CREATESHADERRESOURCEVIEW sr{};
        sr.ResourceDimension = r.ResourceDimension;
        sr.Format = scenario == 60 ? DXGI_FORMAT_B8G8R8A8_UNORM : fmt;
        sr.hDrvResource = {shared ? &opened : &t};
        sr.Tex2D.ArraySize = sr.Tex2D.MipLevels = 1;
        f.pfnCreateShaderResourceView(h, &sr, {&view}, {});
        if(sample && fixture[2])return status == E_INVALIDARG && !view.surface ? 0 : 1;
        if(sample)CHECK(view.format==(wd::colorParent(r.Format)?U(fmt):0u));
        if (scenario == 60)
            return status == E_INVALIDARG && !view.surface ? 0 : 1;
        CHECK(!status && view.surface == (shared ? &opened : &t) && writes==U(uploadRed));
        return 0;
    }
    if (scenario >= 62 && scenario <= 67) {
        // Same DDI calls for old and new DLLs. Keep a pending write while
        // mapping or destroying a private, overlapping or aliasable texture.
        Texture t{7, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM, false};
        t.owner = deviceArgs.hRTDevice.handle;
        t.runtime = HANDLE(9);
        t.pitch = 64;
        t.usage = D3D10_DDI_USAGE_STAGING;
        t.mapAccess = 3;
        t.shared = scenario == 64 || scenario == 67;
        active = ready = t.allocation;
        auto color = t;
        color.allocation = scenario == 63 || scenario == 66 ? 7 : 8;
        TargetView view{&color};
        FLOAT rgba[4]{1, 0, 0, 1};
        f.pfnClearRenderTargetView(h, {&view}, rgba);
        CHECK(!status && !sends);
        if (scenario < 65) {
            D3D10DDI_MAPPED_SUBRESOURCE out{};
            f.pfnStagingResourceMap(h, {&t}, 0, D3D10_DDI_MAP_WRITE, 0, &out);
            CHECK(!status && writes == 1 && !unlocks && out.pData && t.mapped);
            f.pfnStagingResourceUnmap(h, {&t}, 0);
            CHECK(!status && !t.mapped && unlocks == 1);
        } else {
            f.pfnDestroyResource(h, {&t});
            CHECK(!status && !t.allocation && frees == 1);
        }
        const U early = sends;
        f.pfnFlush(h);
        CHECK(!status && sends == 1);
        if (scenario < 65)
            f.pfnDestroyResource(h, {&t});
        f.pfnDestroyDevice(h);
        CHECK(!status && frees == 1 && destroyed == 1 && !queues && !closed);
        return early ? 0x7101 : 0;
    }
    if (scenario >= 45 && scenario <= 53) {
        // G194 reported 258x258 staging. Access and end-of-life state
        // are varied independently. No synthetic image data is copied.
        Texture t{};
        const bool dynamic = scenario == 53;
        D3D10DDI_MIPINFO m[2]{{258,258,1,258,258,1},{129,129,1,129,129,1}};
        if (scenario == 48) {
            m[0] = {128,128,1,128,128,1};
            m[1] = {64,64,1,64,64,1};
        }
        if (dynamic)
            m[0] = {1024,1,1,1024,1,1};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = m;
        r.MipLevels = scenario == 48 ? 2 : 1;
        r.ArraySize = r.SampleDesc.Count = 1;
        r.ResourceDimension = dynamic ? D3D10DDIRESOURCE_BUFFER : D3D10DDIRESOURCE_TEXTURE2D;
        r.Format = dynamic ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_B8G8R8A8_UNORM;
        r.Usage = dynamic ? D3D10_DDI_USAGE_DYNAMIC : D3D10_DDI_USAGE_STAGING;
        r.BindFlags = dynamic ? D3D10_DDI_BIND_VERTEX_BUFFER : 0;
        r.MapFlags = dynamic ? 1 : 3;
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        CHECK(!status && t.allocation && !t.mapped);
        U sub = r.MipLevels-1;
        D3D10DDI_MAPPED_SUBRESOURCE out{};
        auto access = scenario == 46 ? D3D10_DDI_MAP_READ :
                      scenario == 47 ? D3D10_DDI_MAP_READWRITE : D3D10_DDI_MAP_WRITE;
        if (dynamic)
            f.pfnDynamicIABufferMapNoOverwrite(h,{&t},0,D3D10_DDI_MAP_WRITE_NOOVERWRITE,0,&out);
        else
            f.pfnStagingResourceMap(h,{&t},sub,access,0,&out);
        CHECK(!status && writes == 1 && t.mapped && out.pData);
        if (scenario == 49 || scenario == 51)
            f.pfnStagingResourceUnmap(h,{&t},sub);
        if (scenario == 52)
            t.owner = HANDLE(91);
        f.pfnDestroyResource(h,{&t});
        if (scenario == 50 || scenario == 52)
            return status == (scenario == 50 ? E_FAIL : E_INVALIDARG) && !frees && !unlocks ? 0 : 1;
        if (scenario == 51)
            f.pfnDestroyResource(h,{&t});
        if (status)
            return U(status);
        CHECK(!t.allocation && !t.mapped && frees==1 && !sends && unlocks==1);
        CHECK(implicit == (scenario != 49 && scenario != 51) && empty == (scenario == 51));
        f.pfnDestroyDevice(h);
        CHECK(!status && destroyed==1 && closed==queues && queues==made && made<=1);
        return 0;
    }
    if (scenario >= 41) {
        Texture dst{7, 1024, 3, DXGI_FORMAT_B8G8R8A8_UNORM, false};
        Texture src{8, 1024, 3, DXGI_FORMAT_B8G8R8A8_UNORM, true};
        src.pitch = dst.pitch = 4096;
        src.levels = dst.levels = 11;
        dst.usage = D3D10_DDI_USAGE_STAGING;
        dst.mapAccess = 3;
        header = {wd::resourceMagic, 1024, 3, 4096, 87, 11, wd::mipImage, 0, 0};
        if (scenario == 42)
            dst.levels--;
        if (scenario == 43)
            dst.mapped = true;
        if (scenario == 44)
            f.pfnResourceCopyRegion(h, {&dst}, 0, 0, 0, 0, {&src}, 0, nullptr);
        else
            f.pfnResourceCopy(h, {&dst}, {&src});
        if (status)
            return U(status);
        CHECK(sends == 1 && command.ops[0].to.w == 20480);
        return 0;
    }
    if (scenario >= 33) {
        // Same usage, bind, access and level counts as the two G193 failures.
        // Geometry and byte patterns are synthetic. Check padding independently.
        bool stage = scenario == 34 || scenario == 40;
        bool chain = scenario != 34;
        Texture t{};
        static unsigned char source[11][3 * 4100];
        D3D10DDI_MIPINFO info[11]{};
        D3D10_DDIARG_SUBRESOURCE_UP up[11]{};
        D3D11DDIARG_CREATERESOURCE r{};
        r.pMipInfoList = info;
        r.MipLevels = chain ? 11 : 1;
        r.ArraySize = r.SampleDesc.Count = 1;
        r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
        r.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        r.Usage = stage ? 3 : 0;
        r.MapFlags = stage ? 3 : 0;
        r.BindFlags = stage ? 0 : 8;
        r.pInitialDataUP = stage ? nullptr : up;
        for (U i = 0; i < r.MipLevels; ++i) {
            U w = chain ? 1024 >> i : 13, height = i ? 1 : 3;
            info[i] = {w, height, 1, w, height, 1};
            up[i] = {source[i], 4 * w + 4, 0};
            for (U row = 0; row < height; ++row) {
                auto p = source[i] + row * (4 * w + 4);
                p[0] = i + row + 1;
                p[4 * w - 1] = 55 + i;
                p[4 * w] = 200;
            }
        }
        if (scenario == 35)
            up[10].SysMemPitch = 3;
        if (scenario == 36)
            info[10].TexelWidth = 2;
        f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
        if (scenario == 35 || scenario == 36)
            return status == E_INVALIDARG && !made && !writes && !t.allocation ? 0 : 1;
        if (status)
            return U(status);
        CHECK(t.levels == r.MipLevels && (made == 1 || (stage && made == 0)) && !t.mapped);
        if (chain)
            CHECK(header.flags == wd::mipImage && header.stride == 11 &&
                  wd::storageBytes(header) == 20480);
        if (stage) {
            U sub = chain ? 10 : 0, off = chain ? 17408 : 0;
            U row = chain ? 256 : 64;
            const D3D10_DDI_MAP modes[] = {D3D10_DDI_MAP_WRITE, D3D10_DDI_MAP_READ,
                                           D3D10_DDI_MAP_READWRITE};
            for (auto mode : modes) {
                D3D10DDI_MAPPED_SUBRESOURCE map{};
                f.pfnStagingResourceMap(h, {&t}, sub, mode, 0, &map);
                CHECK(!status && t.mapped && map.pData == mapped + off && map.RowPitch == row &&
                      map.DepthPitch == row * (chain ? 1 : 3));
                if (writes == 1)
                    *static_cast<unsigned char *>(map.pData) = 25;
                CHECK(mapped[off] == 25);
                f.pfnStagingResourceUnmap(h, {&t}, sub);
                CHECK(!status && !t.mapped);
            }
            CHECK(writes == 3);
        } else {
            U off = 0;
            CHECK(writes == 1);
            for (U i = 0; i < 11; ++i) {
                U pitch = i < 4 ? 4096 >> i : 256;
                U rowBytes = 4096 >> i;
                for (U row = 0; row < info[i].TexelHeight; ++row) {
                    CHECK(mapped[off] == i + row + 1 && mapped[off + rowBytes - 1] == 55 + i);
                    if (pitch != rowBytes)
                        CHECK(!mapped[off + rowBytes]);
                    off += pitch;
                }
            }
            TargetView view{};
            D3D11DDIARG_CREATESHADERRESOURCEVIEW v{};
            v.ResourceDimension = r.ResourceDimension;
            v.Format = r.Format;
            v.hDrvResource = {&t};
            v.Tex2D.ArraySize = 1;
            v.Tex2D.MostDetailedMip = scenario == 33 ? 0 : 3;
            v.Tex2D.MipLevels = scenario == 37 ? 4 : scenario == 38 ? 9 : ~U(0);
            f.pfnCreateShaderResourceView(h, &v, {&view}, {});
            if (scenario == 38)
                return status == E_INVALIDARG && !view.surface ? 0 : 1;
            CHECK(!status && view.surface == &t && view.first == v.Tex2D.MostDetailedMip &&
                  view.elements == (scenario == 37 ? 4 : 11 - view.first));
            f.pfnDestroyShaderResourceView(h, {&view});
        }
        f.pfnDestroyResource(h, {&t});
        CHECK(!status && frees == 1 && !sends);
        return 0;
    }
    if (scenario >= 22) {
        const U size = scenario >= 29 ? 524288 : 32768;
        Texture dst{7, 0, 0, DXGI_FORMAT_UNKNOWN, false, size};
        Texture src{8, 0, 0, DXGI_FORMAT_UNKNOWN, true, size};
        header = {wd::resourceMagic, size, 1, size, 0, 0, wd::bufferData, 0, 0};
        D3D10_DDI_BOX box{4, 0, 0, 16400, 1, 1};
        if (scenario == 24)
            box.left = 3;
        if (scenario == 25)
            box.right = size;
        if (scenario == 26)
            dst.readOnly = true;
        if (scenario == 27)
            dst.mapped = true;
        if (scenario == 28)
            src.allocation = dst.allocation;
        U x = 12;
        if (scenario >= 29) {
            x = 0;
            box.left = 0;
            box.right = scenario == 29 ? 3030 : 210;
            if (scenario == 31) {
                x = size - 211;
                box.left = 17;
                box.right = 228;
            }
            if (scenario == 32)
                x = size - 209;
        }
        if (scenario == 22)
            f.pfnResourceCopy(h, {&dst}, {&src});
        else
            f.pfnResourceCopyRegion(h, {&dst}, 0, x, 0, 0, {&src}, 0, &box);
        if (status)
            return U(status);
        CHECK(sends == 1 &&
              command.ops[0].to.w == (scenario == 22 ? size : U(box.right - box.left)));
        return 0;
    }
    if (scenario >= 11)
        return inputCase(h, scenario);
    Texture t{};
    D3D10DDI_MIPINFO mip{1440, 3200, 1, 1440, 3200, 1};
    DXGI_DDI_PRIMARY_DESC primary{};
    D3D10_DDIARG_SUBRESOURCE_UP data{pixels, 16, 0};
    D3D11DDIARG_CREATERESOURCE r{};
    r.pMipInfoList = &mip;
    r.MipLevels = r.ArraySize = r.SampleDesc.Count = 1;
    r.ResourceDimension = D3D10DDIRESOURCE_TEXTURE2D;
    r.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    r.BindFlags = 0x28;
    const bool initial = scenario == 3 || scenario == 5 || scenario == 9;
    if (scenario == 0) {
        mip = {256, 1, 1, 256, 1, 1};
        r.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        r.Format = DXGI_FORMAT_UNKNOWN;
        r.BindFlags = 8;
    } else if (scenario == 1 || scenario == 2) {
        r.MiscFlags = scenario == 1 ? 0x20000 : 0x20002;
        r.BindFlags = 0xa8;
        if (scenario == 1)
            r.pPrimaryDesc = &primary;
    } else if (initial) {
        mip = {3, 3, 1, 3, 3, 1};
        r.Usage = scenario == 3 ? 1 : 0;
        r.BindFlags = 8;
        r.pInitialDataUP = &data;
        if (scenario == 9)
            data.SysMemPitch = 11;
        for (U i = 0; i < 48; i++)
            pixels[i] = UCHAR(i + 1);
    } else if (scenario == 4)
        r.MiscFlags = 1;
    else if (scenario == 10)
        r.MiscFlags = 0x40000;
    f.pfnCreateResource(h, &r, {&t}, {HANDLE(9)});
    if (scenario == 7 || scenario == 8) {
        CHECK(status == (scenario == 7 ? E_OUTOFMEMORY : E_FAIL) && !t.allocation && frees == 1 &&
              !sends);
    } else if (scenario == 9 || scenario == 10) {
        CHECK(status == E_INVALIDARG && !t.allocation && !writes);
    } else {
        if (status)
            return U(status);
        CHECK(t.allocation == active);
        if (scenario == 6 || scenario == 1 || scenario == 2) {
            TargetView view{&t};
            FLOAT rgba[4]{1, 0, 0, 1};
            f.pfnClearRenderTargetView(h, {&view}, rgba);
            f.pfnFlush(h);
            if (status)
                return U(status);
            CHECK(sends == 1);
        }
        if (scenario == 0) {
            // This default private SRV buffer is never touched. A later test
            // exercises the GPU and CPU first uses separately.
            CHECK(!made && !ready && !waits && !queues);
        } else {
            CHECK(made == 1 && ready == active && waits == U(scenario != 4));
        }
        if (initial) {
            CHECK(writes == 1 && t.pitch == 64);
            for (U y = 0; y < 3; y++)
                for (U x = 0; x < 64; x++)
                    CHECK(mapped[y * 64 + x] == (x < 12 ? pixels[16 * y + x] : 0));
        }
        if (scenario == 2) {
            D3DDDI_OPENALLOCATIONINFO2 item{};
            item.hAllocation = active = 11;
            item.pPrivateDriverData = &header;
            item.PrivateDriverDataSize = sizeof header;
            D3D10DDIARG_OPENRESOURCE op{};
            op.NumAllocations = 1;
            op.pOpenAllocationInfo2 = &item;
            op.pPrivateDriverData = &header;
            op.PrivateDriverDataSize = sizeof header;
            Texture opened{};
            f.pfnOpenResource(h, &op, {&opened}, {HANDLE(10)});
            CHECK(!status && ready == 11 && made == 2 && waits == 2);
            f.pfnDestroyResource(h, {&opened});
        }
        f.pfnDestroyResource(h, {&t});
        CHECK(!status && frees == 1 + U(scenario == 2));
    }
    f.pfnDestroyDevice(h);
    CHECK(closed == queues && destroyed == 1 && !table.pfnCloseAdapter(a));
    return 0;
}
