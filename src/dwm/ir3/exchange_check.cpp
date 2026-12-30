#include <windows.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <stddef.h>
#include "exchange.h"
using namespace zorn::desktop::broker;
static_assert(KMTQAITYPE_UMDRIVERPRIVATE == 0 && D3DKMT_ESCAPE_DRIVERPRIVATE == 0);
static_assert(sizeof(Work) == 58920 && sizeof(Answer) == 33240 && sizeof(Poll) == 24);
static_assert(sizeof(D3DKMT_ADAPTERINFO) == 20 &&
              __builtin_offsetof(D3DKMT_ADAPTERINFO, AdapterLuid) == 4);
static_assert(sizeof(D3DKMT_ENUMADAPTERS2) == 16 &&
              __builtin_offsetof(D3DKMT_ENUMADAPTERS2, pAdapters) == 8);
static_assert(sizeof(D3DKMT_QUERYADAPTERINFO) == 24 &&
              __builtin_offsetof(D3DKMT_QUERYADAPTERINFO, pPrivateDriverData) == 8 &&
              __builtin_offsetof(D3DKMT_QUERYADAPTERINFO, PrivateDriverDataSize) == 16);
static_assert(sizeof(D3DKMT_ESCAPE) == 32 &&
              __builtin_offsetof(D3DKMT_ESCAPE, pPrivateDriverData) == 16 &&
              __builtin_offsetof(D3DKMT_ESCAPE, PrivateDriverDataSize) == 24 &&
              __builtin_offsetof(D3DKMT_ESCAPE, hContext) == 28);
static_assert(sizeof(D3DKMT_CLOSEADAPTER) == 4);
