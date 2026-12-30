// Standalone host fixture. Pending operations and errors use resource-check.
#pragma once
#include "draw.h"
namespace zorn::desktop {
inline Pipeline::Paging immediatePaging() {
    return {[](HANDLE, D3DDDICB_CREATEPAGINGQUEUE *q) -> HRESULT {
                q->hPagingQueue = 91;
                q->hSyncObject = 92;
                return S_OK;
            },
            [](HANDLE, const D3DDDI_DESTROYPAGINGQUEUE *q) -> HRESULT {
                return q->hPagingQueue == 91 ? S_OK : E_FAIL;
            },
            [](HANDLE, D3DDDI_MAKERESIDENT *r) -> HRESULT {
                return r->hPagingQueue == 91 && r->NumAllocations == 1 && *r->AllocationList
                           ? S_OK
                           : E_FAIL;
            },
            [](HANDLE, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *) -> HRESULT {
                return E_FAIL;
            },
            [](HANDLE, const D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *) -> HRESULT {
                return E_FAIL;
            }};
}
} // namespace zorn::desktop
