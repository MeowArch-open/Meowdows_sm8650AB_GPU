#pragma once
#include "../aperture.h"
#include "../packets.h"
#include "batch.h"

namespace zorn::desktop {
// Restrict both ranges to distinct leased allocations in the aperture.
// A complete linear chain may be copied only between identical layouts.
inline U encodeBufferCopy(volatile U *out, U room, const List &l, const wd::Header *const *headers,
                          U dst, U src) {
    if (!out || !validBytes(l) || !validTransfers(l, headers) || dst % pageBytes ||
        src % pageBytes || dst < window || src < window)
        return 0;
    const Fence end = Fence(window) + Fence(segmentPages) * pageBytes;
    const Fence de = Fence(dst) + wd::storageBytes(*headers[0]);
    const Fence se = Fence(src) + wd::storageBytes(*headers[1]);
    if (de > end || se > end || (src < de && dst < se))
        return 0;
    const auto &o = l.ops[0];
    return pm4::bufferBlit(out, room, dst + o.to.x, src + o.sx, o.to.w);
}
} // namespace zorn::desktop
