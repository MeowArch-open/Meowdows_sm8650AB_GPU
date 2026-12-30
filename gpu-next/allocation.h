#pragma once
#include "frames.h"
namespace zorn::wd {
// Match the linear backing limit. This is independent of the opaque MDL
// header layout. Display primaries still require the native scan geometry.
constexpr Fence maxStorage = 64ull * 1024 * 1024;
constexpr U resourceMagic = 0x53313532u;
constexpr U primaryImage = 8, bufferData = 16, paddedImage = 32, mipImage = 64;
struct Header {
    U magic, w, h, pitch, format, stride, flags, refreshN, refreshD;
};
static_assert(sizeof(Header) == 36);
// Single-layer linear A750 RGBA8 or BGRA8 chain. Use the existing header's stride
// field for the number of levels only with the mipImage tag. Never accept
// pitches or offsets from user mode for individual subresources.
struct Mip {
    U width, height, pitch, offset;
};
// Single-channel D2D coverage masks stay byte-addressed in both DDIs.
// Reuse paddedImage even at an exact multiple of 64. Never scan these out.
// Typed sRGB and its typeless parents share the original UNORM byte
// layout. Conversion belongs to the view used by a texture instruction.
constexpr bool srgb(U f) { return f==29 || f==91; }
constexpr bool colorParent(U f) { return f==27 || f==90; }
constexpr bool sampledColor(U f) { return srgb(f) || colorParent(f); }
constexpr U colorOrder(U f) {
    return f==29 || f==27 ? 28 : f==91 || f==90 ? 87 : f;
}
constexpr bool compatibleSample(U storage,U view) {
    return colorParent(storage) ? !colorParent(view) && colorOrder(storage)==colorOrder(view)
                                : storage==view;
}
// The wire stores a nonzero view only when storage has no typed interpretation.
constexpr bool sampleTag(U storage,U view) {
    return colorParent(storage) ? view && compatibleSample(storage,view) : !view;
}
constexpr bool byteSurface(U format) { return format == 61 || format == 65; }
constexpr U texelBytes(U format) { return byteSurface(format) ? 1 : 4; }
constexpr U linearPitch(U width, U format) { return (width * texelBytes(format) + 63u) & ~63u; }
constexpr U mipPitch(U width) { return (4 * width + 255u) & ~255u; }
constexpr U minify(U n, U lod) { return (n >> lod) ? n >> lod : 1; }
constexpr U levelCount(const Header &a) { return a.flags == mipImage ? a.stride : 1; }
constexpr Mip level(U w, U h, U lod) {
    const U pitch0 = mipPitch(w);
    U offset = 0, pitch = pitch0;
    for (U i = 0; i < lod; ++i) {
        offset += pitch * minify(h, i);
        pitch = (minify(pitch0, i + 1) + 255u) & ~255u;
    }
    return {minify(w, lod), minify(h, lod), pitch, offset};
}
// Contiguous NV12 only. The DPU and DXGI share the same UV offset, with no
// extra private gap between luma and chroma. No RGB shader or blit can bind it.
constexpr U videoPitch(U w,U h) {
    U align=64;
    while(align<4096 && (align*h&4095))align*=2;
    return (w+align-1)&~(align-1);
}
constexpr Fence storageBytes(const Header &a) {
    if(a.format==103)return Fence(a.pitch)*(a.h+a.h/2);
    if (a.flags != mipImage)
        return Fence(a.pitch) * a.h;
    if (a.stride < 2 || a.stride > 14 || !a.w || a.w > 8192 || !a.h || a.h > 8192)
        return 0;
    auto m = level(a.w, a.h, a.stride - 1);
    return (m.offset + Fence(m.pitch) * ((m.height + 3u) & ~3u) + 4095) & ~Fence(4095);
}
// Stride 1 denotes a GPU-only, single-mip UBWC allocation. Logical DXGI
// pitch describes texels. WDDM maps only the flag and tiled color planes.
constexpr bool renderOnly(const Header &a) {
    // A padded logical row is still viewed at the original texel width.
    // The tile pitch and the end of the flag plane use separate alignment.
    if ((a.flags && a.flags!=primaryImage && a.flags!=paddedImage) || a.stride!=1 ||
        (a.flags!=primaryImage && bool(a.w%16)!=(a.flags==paddedImage)) ||
        (a.format!=87 && a.format!=28) || a.w<256 || a.w>3200 ||
        a.h<128 || a.h>3200 || a.pitch!=linearPitch(a.w,a.format))return false;
    if (a.w==1440 && a.h==3200)return a.format==87;
    if (a.w==3200 && a.h==1440)return a.format==87;
    // Private targets and redirected primaries can end part way through
    // a tile row (e.g. 1080). Reserve the padded colors and flag plane.
    const U flags=(((a.w+1023)/1024)*64*((a.h+63)/64)*16+4095)&~4095u;
    const U bytes=((a.pitch+255)&~255u)*((a.h+15)&~15u);
    return flags+bytes<=16*1024*1024;
}
constexpr U attachmentPages(const Header &a){
    if(!renderOnly(a))return 0;
    U meta=((a.w+1023)/1024)*64*((a.h+63)/64)*16;
    return (((a.pitch+255)&~255u)*((a.h+15)&~15u)+meta+4095)/4096;
}
constexpr U linearPages(const Header &a){
    return U((storageBytes(a)+4095)/4096);
}
constexpr U backingPages(const Header &a){
    return renderOnly(a)?attachmentPages(a):linearPages(a);
}
constexpr bool scanBacking(const Header &a,U pages){
    return pages && pages==backingPages(a) && linearPages(a)<=4500 && pages<=4625;
}
inline bool validHeader(const Header &a) {
    if (a.magic != resourceMagic || (a.flags != mipImage && a.stride && !renderOnly(a)) || !a.w || !a.h)
        return false;
    if (a.flags != primaryImage && (a.refreshN || a.refreshD))
        return false;
    if (a.flags == bufferData)
        return !a.format && a.w <= 16 * 1024 * 1024 && a.h == 1 && a.pitch == ((a.w + 63u) & ~63u);
    if (a.format == 103)
        return (a.flags==paddedImage || a.flags==primaryImage) && a.w<=1920 && a.h<=3200 &&
               !((a.w|a.h)&1) && a.pitch==videoPitch(a.w,a.h) &&
               storageBytes(a)<=1440*3200*4;
    if (byteSurface(a.format))
        return a.flags == paddedImage && a.w <= 8192 && a.h <= 8192 &&
               a.pitch == linearPitch(a.w, a.format) && storageBytes(a) <= maxStorage;
    // The physical primary has a fixed B,G,R,A byte order. RGBA can be a
    // redirected swap-chain image, a render target or a shader input.
    if(a.format==28 && a.flags==primaryImage)
        return a.w<=1920 && a.h<=3200 && a.pitch==linearPitch(a.w,a.format) && storageBytes(a)<=maxStorage;
    if (sampledColor(a.format)) {
        if (a.w>8192 || a.h>8192 || storageBytes(a)>maxStorage) return false;
        if (a.flags==mipImage)
            return a.stride>=2 && a.stride<=14 && ((a.w|a.h)>>(a.stride-1)) && a.pitch==mipPitch(a.w);
        return a.flags==((a.w%16)?paddedImage:0u) && a.pitch==linearPitch(a.w,a.format);
    }
    if (a.format != 87 && a.format != 28)
        return false;
    if (a.flags == mipImage)
        return a.stride >= 2 && a.stride <= 14 && a.w <= 8192 && a.h <= 8192 &&
               ((a.w | a.h) >> (a.stride - 1)) && a.pitch == mipPitch(a.w) &&
               storageBytes(a) <= maxStorage;
    if (a.flags == paddedImage)
        return a.w <= 8192 && a.h <= 8192 && (a.w % 16) && a.pitch == ((a.w * 4 + 63u) & ~63u);
    if (a.format == 28)
        return !a.flags && a.w <= 8192 && a.h <= 8192 && !(a.w % 16) && a.pitch == a.w * 4;
    if (a.flags == primaryImage)
        return a.w <= 8192 && a.h <= 8192 && a.pitch == linearPitch(a.w, a.format) &&
               (!a.refreshN || a.refreshD) && storageBytes(a) <= maxStorage;
    return !a.flags;
}
inline bool sameHeader(const Header &a, const Header &b) {
    return a.magic == b.magic && a.w == b.w && a.h == b.h && a.pitch == b.pitch &&
           a.format == b.format && a.stride == b.stride && a.flags == b.flags &&
           a.refreshN == b.refreshN && a.refreshD == b.refreshD;
}
} // namespace zorn::wd
