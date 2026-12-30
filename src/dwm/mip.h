#pragma once
#include "../allocation.h"
namespace zorn::desktop::adreno {
// 2D linear RGBA8 or BGRA8 UNORM, a single layer, no UBWC. The caller owns the
// page-aligned GPU allocation and zeroes the descriptor table before use.
// A750 FDL: 8_8_8_8_UNORM with identity swizzle. Only BGRA selects WXYZ.
constexpr U unormTexture(U format) {
    // FMT6_8_UNORM with the identity view. The A750 supplies (R,0,0,1).
    if (format == 61)
        return (3u << 22) | 0x6880u;
    // FMT6_A8_UNORM, WZYX. Native alpha, not an R8 color view.
    if (format == 65)
        return (2u << 22) | 0x6880u;
    // A6XX_TEX_CONST_0_SRGB (bit 2) is independent of swap and LOD.
    // Hardware converts RGB before filtering and leaves alpha linear.
    return 0x0c006880u | (wd::colorOrder(format)==87 ? 1u << 30 : 0) |
           (wd::srgb(format)?4u:0u);
}
inline bool mipDescriptor(volatile U *out, const wd::Header &h, U gpu, U first, U count, U view=0) {
    if (!out || !wd::sampleTag(h.format,view) || !wd::validHeader(h) || h.flags != wd::mipImage || !count || first >= h.stride ||
        count > h.stride - first || (gpu & 4095) || Fence(gpu) + wd::storageBytes(h) > (1ull << 32))
        return false;
    const auto m = wd::level(h.w, h.h, first);
    out[0] = unormTexture(view?view:h.format) | ((count - 1) << 16);
    out[1] = m.width | (m.height << 15);
    out[2] = 0x20000002 | (m.pitch << 7);
    out[3] = U(wd::storageBytes(h) >> 12);
    out[4] = gpu + m.offset;
    out[5] = 0x20000;
    // FDL encodes the default min LOD relative to the view base, in 4.8.
    out[6] = ((0u - first) & 15u) << 8;
    return true;
}
} // namespace zorn::desktop::adreno
