#pragma once
#include "program.h"
namespace zorn::desktop {
struct Attribute {
    // Preserve 0 for per-vertex and 1 for single-step input. Every other
    // value is a divisor, never a bitfield. Zero-step instances never advance:
    // a 32-bit draw has at most UINT_MAX instances, so the last local ordinal
    // is strictly less than UINT_MAX. The start instance is added separately.
    U slot, offset, format, perInstance, location;
    static constexpr U divisor(U rate) { return rate ? rate : ~U(0); }
    constexpr U vfdStep() const { return perInstance ? perInstance : 1; }
};
struct Layout {
    U count;
    Attribute list[32];
};
struct Sampler {
    U filter, u, v, w;
    // Keep the original 28-byte sampler wire layout. The high 24 bits
    // carry the unsigned 4.8 min/max LOD pair above the border index.
    int biasQ8;
    U anisoLog2, border;
    constexpr bool valid() const {
        return (!(filter & ~0x15u) || filter == 0x55) && u >= 1 && u <= 5 && v >= 1 && v <= 5 &&
               w >= 1 && w <= 5 && biasQ8 >= -4096 && biasQ8 <= 4095 && anisoLog2 <= 4 &&
               (!anisoLog2 || filter == 0x55) && !(border & 0xfcu) && (border >> 20) <= ((border >> 8) & 4095);
    }
    constexpr U wrap(U value) const { return value == 2 ? 2 : value == 3 ? 1 : value - 1; }
    // A750 TEX_SAMP, always use the hardware fast border colors. Never
    // interpret a caller-supplied value as a border table address.
    constexpr U word0() const {
        U filtering = anisoLog2 ? 0x14u : ((filter & 4) ? 2u : 0u) | ((filter & 16) ? 8u : 0u);
        return (filter & 1) | filtering | (wrap(u) << 5) | (wrap(v) << 8) | (wrap(w) << 11) | (anisoLog2 << 14) |
               (U(biasQ8) << 19);
    }
    constexpr U word1() const { return border & 0xffffff00u; }
    constexpr U word2() const { return 16u | ((border & 3u) << 2); }
};
struct Blend {
    U enabled, colorSrc, colorDst, colorOp, alphaSrc, alphaDst, alphaOp, mask;
};
// D3D10/11 blend factors are 1..11 and 14..19. A second pixel
// export can participate in either equation while writing only RT0.
constexpr bool dualSource(const Blend &b) {
    return b.enabled && (b.colorSrc >= 16 || b.colorDst >= 16 || b.alphaSrc >= 16 ||
                         b.alphaDst >= 16);
}
constexpr bool validBlend(const Blend &b) {
    auto factor = [](U n) { return (n >= 1 && n <= 11) || (n >= 14 && n <= 19); };
    return b.mask <= 15 &&
           (!b.enabled || (b.enabled == 1 && factor(b.colorSrc) && factor(b.colorDst) &&
                           factor(b.alphaSrc) && factor(b.alphaDst) && b.colorOp >= 1 &&
                           b.colorOp <= 5 && b.alphaOp >= 1 && b.alphaOp <= 5));
}
struct Stream {
    U id, bytes, offset, stride;
};
struct BufferRange {
    U format, first, elements;
};
// Units are 16-byte vectors. D3D11.1 allows a large backing allocation
// but exposes at most 4096 vectors per stage slot. Empty intersections
// have a distinct wire encoding, never a byte offset into the allocation.
// Disjoint wire encodings for empty CBVs and unbound texture/buffer SRVs.
// Neither may reference a VidMm object or contribute an address relocation.
constexpr U emptyImage=~U(0)-1;
constexpr bool unboundImage(BufferRange r){
    return !r.format && r.first==emptyImage && !r.elements;
}
constexpr U emptyConstant=~U(0), constantMax=4096, bufferMaxBytes=16*1024*1024;
constexpr bool constantWindow(BufferRange r,U bytes){
    if(!bytes || bytes>bufferMaxBytes || (bytes&15) || r.format)return false;
    if(!r.elements)return !r.first || r.first==emptyConstant;
    return !(r.first&15) && r.first<bytes/16 && r.elements<=constantMax &&
           r.elements<=bytes/16-r.first && (!(r.elements&15) || r.first+r.elements==bytes/16);
}
constexpr bool constantRange(BufferRange &out,U bytes,U first,U count){
    out={};
    if(!bytes || (bytes&15) || bytes>bufferMaxBytes || (first&15) ||
       count>constantMax || (count&15))return false;
    if(!count || first>=bytes/16){out.first=emptyConstant;return true;}
    const U available=bytes/16-first;
    if(first || count<available)out={0,first,count<available?count:available};
    return constantWindow(out,bytes);
}
// A750 CP_LOAD_STATE6 UBO descriptor, as in tu_descriptor_set.cc.
// A null range has no address. A large legacy bind sees only the prefix.
constexpr bool unboundConstant(BufferRange r){
    return !r.format && !r.elements && r.first==emptyConstant;
}
struct ConstantDescriptor { U address,size; };
constexpr bool constantDescriptor(BufferRange r,U bytes,U base,ConstantDescriptor &dst){
    if(!constantWindow(r,bytes) || !base || (base&15) || bytes-1>~base)return false;
    if(r.first==emptyConstant){dst={};return true;}
    const U capacity=bytes/16;
    const U count=r.elements?r.elements:(capacity<constantMax?capacity:constantMax);
    dst={base+16*r.first,count<<17};
    return true;
}
struct Descriptor {
    U binding, allocation, bytes;
    // Mutually exclusive on the wire. A nonzero byte count on an image
    // binding selects a typed buffer view, never a texture or a sampler.
    union {
        Sampler sampler;
        BufferRange range;
    };
};
// The consuming backend must synchronously retain module and allocation
// references. No pointer to the runtime or to client vertices crosses here.
// D3D point list, line list/strip, triangle list/strip.
constexpr bool basicTopology(U type) { return type >= 1 && type <= 5; }
constexpr bool stripTopology(U type) { return type == 3 || type == 5; }
constexpr U a750Primitive(U type) {
    return type == 1 ? 9 : type == 5 ? 6 : basicTopology(type) ? type : 0;
}
// The low bit retains the original winding ABI. Untrusted draw flags
// are validated in references() before any register packet is built.
constexpr U frontCCW=1, wireTriangles=2, disableDepthClip=4;
constexpr bool validRaster(U flags,U topology) {
    return !(flags & ~(frontCCW|wireTriangles|disableDepthClip)) &&
           (!(flags & wireTriangles) || topology==4 || topology==5);
}
struct Draw {
    U vs, ps, target, width, height, topology, count, first, instances, firstInstance;
    int vertexOffset;
    Stream index, vertex[32];
    Layout layout;
    float viewport[6];
    Rect scissor;
    U cull, rasterFlags;
    Blend blend;
    float factor[4];
    U size;
    Descriptor bindings[maxBindings * 2];
};
static_assert(sizeof(Usage) == 24 && sizeof(Source) == 1552 && sizeof(Parameter) == 12);
inline bool consumes(const Draw &d, const Usage &use, Stage stage, U &i) {
    auto check = [&](U mask, Bind type, U start) {
        while (mask) {
            U slot = start + U(__builtin_ctz(mask));
            if (i >= d.size || d.bindings[i++].binding != binding(stage, type, slot))
                return false;
            mask &= mask - 1;
        }
        return true;
    };
    if (!check(use.constants, Bind::Constant, 0) || !check(use.samplers, Bind::Sampler, 0))
        return false;
    for (U k = 0; k < 4; k++)
        if (!check(use.images[k], Bind::Image, 32 * k))
            return false;
    return true;
}
} // namespace zorn::desktop
