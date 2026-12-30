#include "packets.h"
#include "aperture.h"

namespace zorn::pm4 {
namespace {
enum class Field : U {
    Common,
    Descriptor,
    Secondary,
    State,
    Target,
    Source,
    Texture,
    XY,
    End,
    DeltaX,
    DeltaY,
    Color,
    Left,
    Right,
    Top,
    Bottom,
    Count
};
struct Patch {
    U index;
    Field field;
    U offset;
};
struct Blob {
    const U *words;
    U length;
    const Patch *patch;
    U count;
};
struct Unit {
    Blob main, nested, params;
};
struct Library {
    Blob globals, shaders, amble, descriptor;
    Unit units[4];
};
#include "packets.inc"

struct Values {
    U word[U(Field::Count)];
    U &operator[](Field f) { return word[U(f)]; }
};
// Emit each word exactly once. Avoid reading from or copying any GPU image.
bool put(volatile U *dst, U capacity, const Blob &b, const Values &params) {
    if (!b.words || !b.length || b.length > capacity)
        return false;
    U pos = 0;
    for (U j = 0; j < b.count; j++) {
        auto &p = b.patch[j];
        if (p.index < pos || p.index >= b.length || U(p.field) >= U(Field::Count))
            return false;
        for (; pos < p.index; pos++)
            dst[pos] = b.words[pos];
        dst[pos++] = params.word[U(p.field)] + p.offset;
    }
    for (; pos < b.length; pos++)
        dst[pos] = b.words[pos];
    return true;
}
const Library *library(U w, U h) {
    if (w == 1440 && h == 3200)
        return &m0;
    if (w == 3200 && h == 1440)
        return &m1;
    return nullptr;
}
// The recorded overwrite pass uses a fullscreen triangle. Updating the
// render area alone leaves group 19 clipping against the original panel.
// Encode the exact half-extent (1..8192 texels) without kernel FP state.
constexpr U halfBits(U extent) {
    U e=0;
    for(U n=extent;n>1;n>>=1)++e;
    return ((126+e)<<23) | ((extent<< (23-e)) & 0x7fffff);
}
// For the zero-origin viewport, NDC guard limit is (65534-size)/size.
// Encode Adreno's unsigned 3.6 adjustment, rounded toward the viewport.
constexpr U guardAxis(U size) {
    const U num=65534-size;
    U e=0;
    while(e<8 && (size<<(e+1))<=num)++e;
    if(e==8)return 511;
    return (e<<6) | ((num*64/(size<<e))-64);
}
static_assert(halfBits(1440)==0x44340000 && halfBits(3200)==0x44c80000);
static_assert((guardAxis(1440)|(guardAxis(3200)<<10))==0x43559);
static_assert((guardAxis(960)|(guardAxis(544)<<10))==0x6dd83);
inline bool clearViewport(const Program &program,volatile U *draw,volatile U *params,
                          U paramsVa,U w,U h) {
    constexpr U viewport=25180, offset=1024;
    static_assert(offset>=224*4 && offset+18*4<=recordSize);
    if(draw[183]!=0x13700012 || draw[184]!=base+viewport || draw[185])
        return false;
    if(w==program.width && h==program.height)return true;
    // Keep a separate copy per operation in its leased slot. The common
    // template may be referenced by other DMA buffers until they retire.
    auto v=params+offset/4;
    for(U j=0;j<18;++j)v[j]=program.cpu[viewport/4+j];
    if(v[0]!=0x48801086 || v[7]!=0x4880d002 || v[8] ||
       v[9]!=((program.width-1)|((program.height-1)<<16)) || v[13]!=0x40800601 ||
       v[15]!=0x4888c002)return false;
    v[1]=v[2]=halfBits(w);
    v[3]=v[4]=halfBits(h);
    v[9]=(w-1)|((h-1)<<16);
    v[14]=guardAxis(w)|(guardAxis(h)<<10);
    draw[184]=paramsVa+offset;
    return true;
}
bool planes(const U (&va)[images]) {
    for (U i = 0; i < images; i++) {
        if ((va[i] & 4095) || va[i] < window ||
            va[i] > Fence(window) + Fence(segmentPages) * pageBytes - planeBytes)
            return false;
        for (U j = 0; j < i; j++)
            if (va[j] < va[i] + Fence(planeBytes) && va[i] < va[j] + Fence(planeBytes))
                return false;
    }
    return true;
}
bool valid(const Op &o, U dst, U w, U h, U n) {
    Rect r = o.to;
    if (!r.w || !r.h || r.w > w || r.h > h || r.x > w - r.w || r.y > h - r.h || o.sx > w - r.w ||
        o.sy > h - r.h)
        return false;
    switch (o.kind) {
    case Kind::Fill:
        return o.dst == dst && !o.sx && !o.sy;
    case Kind::Over:
        return o.dst == dst && o.src >= layer && o.src - layer < n;
    case Kind::Copy:
        return (o.dst == dst && o.src <= scratch && o.src != dst) ||
               (o.dst == scratch && o.src == dst);
    default:
        return false;
    }
}
U emitOps(const Program &program, U index, const U (&va)[images], const Op *ops, U opCount, U dst,
          const Inputs &inputs, U n, const Change *update, U prefix, bool direct) {
    auto lib = library(program.width, program.height);
    U offset = slotBase(index);
    volatile U *mem = program.cpu + offset / 4;
    Values p = {};
    p[Field::Common] = base;
    constexpr U descriptorStride = 1024;
    static_assert(textureLimit * descriptorStride <= primary);
    for (U j = 0; j < n; j++) {
        p[Field::Texture] = j ? inputs.addresses[j] : va[layer];
        if (!put(mem + j * descriptorStride / 4, descriptorStride / 4, lib->descriptor, p))
            return 0;
    }
    U cursor = 0;
    for (U i = 0; i < prefix + opCount; i++) {
        Op patch{};
        if (i < prefix) {
            const auto &e = update->fills[i];
            patch = {Kind::Fill, dst, 0, e.to, 0, 0, e.rgba};
        }
        const auto &o = i < prefix ? patch : ops[i - prefix];
        p[Field::Descriptor] =
            base + offset + (o.kind == Kind::Over ? (o.src - layer) * descriptorStride : 0);
        bool copy = o.kind == Kind::Copy;
        auto r = o.to;
        const auto &dstSize = inputs.sizes[0];
        bool dynamic = direct && dstSize.w;
        const bool alpha = dynamic && inputs.alphaOnly();
        bool full = dynamic ? (r.w == dstSize.w && r.h == dstSize.h)
                            : (r.w == program.width && r.h == program.height);
        const auto &unit = lib->units[copy ? 2 : (o.kind == Kind::Over ? 1 : (full || dynamic ? 3 : 0))];
        p[Field::Target] = i < prefix ? inputs.addresses[update->source] : va[o.dst];
        p[Field::Source] = copy ? (direct ? inputs.addresses[o.src - layer] : va[o.src]) : 0;
        p[Field::XY] = r.x | (r.y << 16);
        p[Field::End] = (r.x + r.w - 1) | ((r.y + r.h - 1) << 16);
        p[Field::Left] = o.sx << 8;
        p[Field::Right] = (o.sx + r.w - 1) << 8;
        p[Field::Top] = o.sy << 8;
        p[Field::Bottom] = (o.sy + r.h - 1) << 8;
        p[Field::DeltaX] = o.sx - r.x;
        p[Field::DeltaY] = o.sy - r.y;
        p[Field::Color] = o.rgba;
        U ib = secondary + i * recordSize, args = state + i * recordSize;
        p[Field::Secondary] = base + offset + ib;
        p[Field::State] = base + offset + args;
        if (!copy && (!put(mem + ib / 4, recordSize / 4, unit.nested, p) ||
                      !put(mem + args / 4, recordSize / 4, unit.params, p)))
            return 0;
        // Keep draw IBs one level below the submission IB. A third level
        // of nested IBs would not be equivalent to the Turnip recording.
        if (!put(mem + primary / 4 + cursor, (secondary - primary) / 4 - cursor, unit.main, p))
            return 0;
        if (dynamic) {
            auto main = mem + primary / 4 + cursor;
            if (copy) {
                if (unit.main.length != 272 || unit.main.words[247] != 0x48b2c085 ||
                    unit.main.words[257] != 0x408c1704)
                    return 0;
                auto &srcSize = inputs.sizes[1 + o.src - layer];
                // A750 R2D src and dst have independent COLOR_SWAP fields.
                // DXGI can blit a redirected RGBA surface to a BGRA primary.
                if (unit.main.words[248] != 0x500430 || unit.main.words[258] != 0x430)
                    return 0;
                if (inputs.rgbaMask & (1u << (1 + o.src - layer)))
                    main[248] = 0x500030;
                if (inputs.rgbaMask & 1)
                    main[258] = 0x30;
                if (alpha) {
                    // Raw R8 to R8, identical to the byte lane of bufferBlit.
                    // Change both A2D controls, the shader type and both views.
                    if (unit.main.words[232] != 0xf03000 || unit.main.words[234] != 0xf03000 ||
                        unit.main.words[238] != 0xf180)
                        return 0;
                    main[232] = main[234] = 0xf00300;
                    main[238] = 0xf018;
                    main[248] = 0x500003;
                    main[258] = 3;
                }
                main[249] = srcSize.w | (srcSize.h << 15);
                main[252] = srcSize.pitch << 3;
                main[261] = dstSize.pitch >> 6;
            } else if (o.kind == Kind::Fill) {
                if (unit.main.length != 312 || unit.nested.length != 288 ||
                    unit.nested.words[13] != program.width / 16)
                    return 0;
                // Dynamic ClearView is an overwrite even on partial clears.
                // Keep both bin bounds at the allocation extent. Limit BOTH
                // draw scissors to the inclusive box, not the panel geometry.
                const auto b = unit.nested.words;
                const auto c = unit.params.words;
                if (unit.params.length != 224 || c[156] != 0x4880b002 || c[159] != 0x4880b002 ||
                    b[11] != 0x48882286 || b[12] != 0x2030)
                    return 0;
                main[205] = main[208] = (dstSize.w - 1) | ((dstSize.h - 1) << 16);
                auto nested = mem + ib / 4;
                nested[13] = dstSize.pitch >> 6;
                auto params = mem + args / 4;
                if(!clearViewport(program,nested,params,p[Field::State],dstSize.w,dstSize.h))
                    return 0;
                params[157] = params[160] = p[Field::XY];
                params[158] = params[161] = p[Field::End];
                if (alpha) {
                    if (b[18] != 0x48a99601 || b[19] != 0x30 ||
                        b[87] != 0x40810201 || b[88] != 0x30)
                        return 0;
                    nested[12] = nested[19] = nested[88] = 2;
                } else if (inputs.rgbaMask & 1) {
                    nested[12] = 0x30;
                }
            }
        }
        cursor += unit.main.length;
    }
    return cursor;
}
} // namespace
bool initialize(Program &p, volatile U *storage, U w, U h) {
    auto lib = library(w, h);
    if (!lib || p.cpu || !storage)
        return false;
    Values v = {};
    v[Field::Common] = base;
    if (!put(storage, 0x5000 / 4, lib->globals, v) ||
        !put(storage + 0x5000 / 4, 0x20000 / 4, lib->shaders, v) ||
        !put(storage + 0x25000 / 4, 0x1000 / 4, lib->amble, v))
        return false;
    p = {storage, w, h};
    return true;
}
U encode(const Program &program, U index, const U (&va)[images], const Batch &b,
         const Inputs &inputs, const Change *update) {
    auto lib = library(program.width, program.height);
    if (!lib || !program.cpu || !planes(va) || index >= slots || b.dst >= slots || !b.count ||
        b.count > maxOps)
        return 0;
    const U n = inputs.count ? inputs.count : 1;
    if (n > textureLimit || (inputs.count && inputs.addresses[0] != va[layer]))
        return 0;
    for (U j = 1; j < n; j++) {
        U v = inputs.addresses[j];
        if ((v & 4095) || v < window || v > Fence(window) + Fence(segmentPages) * pageBytes - planeBytes)
            return 0;
        for (U k = 0; k < images; k++)
            if (v < va[k] + Fence(planeBytes) && va[k] < v + Fence(planeBytes))
                return 0;
        for (U k = 1; k < j; k++)
            if (v < inputs.addresses[k] + Fence(planeBytes) && inputs.addresses[k] < v + Fence(planeBytes))
                return 0;
    }
    for (U i = 0; i < b.count; i++)
        if (!valid(b.ops[i], b.dst, program.width, program.height, n))
            return 0;

    // Commands of a live producer precede the GPU's reads of that
    // surface. They use the same ordered/CCU-clean draw units as a fill.
    U prefix = 0;
    if (update) {
        if (!validated(*update, program.width, program.height) || update->source >= inputs.count ||
            update->count > maxOps - b.count)
            return 0;
        prefix = update->count;
    }
    return emitOps(program, index, va, b.ops, b.count, b.dst, inputs, n, update, prefix, false);
}
U encodeSurface(const Program &program, U index, U target, const Inputs &inputs, const Op *ops,
                U count) {
    if (inputs.count > textureLimit || (!inputs.alphaOnly() && (inputs.rgbaMask >> (inputs.count + 1))) ||
        (inputs.rgbaMask && !inputs.sizes[0].w))
        return 0;
    if (inputs.sizes[0].w) {
        if (!program.cpu || !library(program.width, program.height) || index >= slots ||
            inputs.count > textureLimit || !ops || !count || count > maxOps)
            return 0;
        U starts[1 + textureLimit]{target}; Fence ends[1 + textureLimit]{};
        for (U i = 0; i <= inputs.count; i++) {
            if (i)
                starts[i] = inputs.addresses[i - 1];
            auto &v = inputs.sizes[i];
            if (!v.w || v.w > 8192 || !v.h || v.h > 8192 || v.pitch != (((inputs.alphaOnly() ? 1u : 4u) * v.w + 63u) & ~63u) ||
                starts[i] % 4096 || starts[i] < window ||
                Fence(starts[i]) + v.pitch * v.h > window + Fence(segmentPages) * pageBytes)
                return 0;
            ends[i] = Fence(starts[i]) + v.pitch * v.h;
            for (U j = 0; j < i; j++)
                if (starts[i] < ends[j] && starts[j] < ends[i])
                    return 0;
        }
        auto &d = inputs.sizes[0];
        bool fixed = d.w == program.width && d.h == program.height;
        for (U i = 0; i < count; i++) {
            const auto &o = ops[i];
            auto r = o.to;
            if (o.dst || !r.w || !r.h || r.w > d.w || r.h > d.h || r.x > d.w - r.w ||
                r.y > d.h - r.h)
                return 0;
            if (o.kind == Kind::Fill) {
                if (o.src || o.sx || o.sy)
                    return 0;
            } else {
                if ((o.kind != Kind::Copy && o.kind != Kind::Over) || o.src < layer ||
                    o.src - layer >= inputs.count || o.rgba)
                    return 0;
                auto &src = inputs.sizes[1 + o.src - layer];
                if (r.w > src.w || r.h > src.h || o.sx > src.w - r.w || o.sy > src.h - r.h ||
                    (o.kind == Kind::Over && (inputs.rgbaMask || !fixed || d.w != src.w || d.h != src.h)))
                    return 0;
            }
        }
        U va[images]{target};
        if (inputs.count)
            va[layer] = inputs.addresses[0];
        return emitOps(program, index, va, ops, count, 0, inputs, inputs.count, nullptr, 0, true);
    }
    if (!program.cpu || !library(program.width, program.height) || !count || count > maxOps ||
        !ops || index >= slots || inputs.count > textureLimit)
        return 0;
    auto plane = [](U v) {
        return !(v & 4095) && v >= window && v <= Fence(window) + Fence(segmentPages) * pageBytes - planeBytes;
    };
    auto overlap = [](U a, U b) { return a < b + Fence(planeBytes) && b < a + Fence(planeBytes); };
    if (!plane(target))
        return 0;
    for (U i = 0; i < inputs.count; i++) {
        U a = inputs.addresses[i];
        if (!plane(a) || overlap(a, target))
            return 0;
        for (U j = 0; j < i; j++)
            if (overlap(a, inputs.addresses[j]))
                return 0;
    }
    for (U i = 0; i < count; i++) {
        auto &op = ops[i];
        auto r = op.to;
        if (op.dst || !r.w || !r.h || r.w > program.width || r.h > program.height ||
            r.x > program.width - r.w || r.y > program.height - r.h ||
            op.sx > program.width - r.w || op.sy > program.height - r.h)
            return 0;
        if (op.kind == Kind::Fill) {
            if (op.src || op.sx || op.sy)
                return 0;
        } else if ((op.kind != Kind::Over && op.kind != Kind::Copy) || op.src < layer ||
                   op.src >= layer + inputs.count)
            return 0;
    }
    U va[images] = {target};
    if (inputs.count)
        va[layer] = inputs.addresses[0];
    return emitOps(program, index, va, ops, count, 0, inputs, inputs.count, nullptr, 0, true);
}
} // namespace zorn::pm4

namespace zorn::pm4 {
bool graphicsPass(volatile U *packet, U entry, U target, U pitch, U width, U height,
                  U nestedWords, U format) {
    constexpr U nestedOffset = 4096;
    if ((format != 65 && format != 28 && format != 87) || !packet || entry < base + slotStart + primary ||
        (entry - base - slotStart - primary) % stride ||
        (entry - base - slotStart - primary) / stride >= slots || nestedWords <= passHead ||
        nestedWords > 0x4000 || !width || !height || width > 8192 || height > 8192 || pitch % 64 ||
        pitch < (format == 65 ? 1u : 4u) * width || pitch > 32768 || target % 4096 || target < window ||
        Fence(target) + Fence(pitch) * height > window + Fence(segmentPages) * 4096)
        return false;
    auto &setup = m0.units[1];
    auto &a = setup.main;
    auto &b = setup.nested;
    if (a.length != passWords || a.count != 4 || a.patch[3].index != 288 || b.length < passHead ||
        b.count < 5 || b.patch[4].index != 138 || b.words[passHead] >> 16 != 0x7043 ||
        ((a.words[287] >> 16) & 127) != 0x3f)
        return false;
    Values p{};
    p[Field::Common] = base;
    p[Field::Secondary] = entry + nestedOffset;
    p[Field::Target] = target;
    const Blob prologue{b.words, passHead, b.patch, 4};
    auto nested = packet + nestedOffset / 4;
    if (!put(packet, passWords, a, p) || !put(nested, passHead, prologue, p))
        return false;
    packet[205] = packet[208] = ((height - 1) << 16) | (width - 1);
    packet[290] = nestedWords;
    nested[4] = 0;
    nested[5] = ((height - 1) << 16) | (width - 1);
    nested[16] = pitch / 64;
    // A7xx RB_MRT[0].BUF_INFO, linear 8_8_8_8_UNORM. Only BGRA uses WXYZ.
    if (b.words[38] != 0x48882286 || b.words[39] != 0x2030)
        return false;
    nested[39] = format == 28 ? 0x30 : 0x2030;
    nested[40] = pitch / 64;
    if (format == 65) {
        // Match Turnip sysmem: RB resolve, RB MRT, SP PS MRT and GRAS LRZ
        // must all describe the one-byte target. No 32-bit reinterpretation.
        if (b.words[12] != 0x4888d704 || b.words[13] != 0x1820 ||
            b.words[45] != 0x48a99601 || b.words[46] != 0x30 ||
            b.words[114] != 0x40810201 || b.words[115] != 0x30)
            return false;
        nested[13] = 2u << 7;
        nested[39] = nested[46] = nested[115] = 2;
    }
    return true;
}
} // namespace zorn::pm4

namespace zorn::pm4 {
// A750 sysmem R2D. The local Turnip recorder emits the same first 191
// words as graphicsPass, up to (but excluding) the render pass. Relocate
// only its three private common-state addresses. No external IB or shader.
U bufferBlit(volatile U *out, U room, U dst, U src, U bytes) {
    constexpr U header = 191, setup = 15, perRun = 21, tail = 4;
    constexpr Fence high = Fence(window) + Fence(segmentPages) * pageBytes;
    if (!out || !bytes || bytes > (16u << 20) || dst < window || src < window ||
        dst > high - bytes || src > high - bytes || (src < Fence(dst) + bytes && dst < Fence(src) + bytes))
        return 0;
    // Match the largest common format. An odd edge selects R8 for the
    // entire operation, so CCU never merges two different block sizes.
    const U align = dst | src | bytes;
    const U shift = (align & 3) ? 0 : (align & 15) ? 2 : 4;
    const U format = !shift ? 3 : shift == 2 ? 0x4b : 0x83;
    const U control = (format << 8) | (!shift ? 0xf00000 : 0x7f00000);
    const U shader = !shift ? 0xf018 : shift == 2 ? 0xf25c : 0xf41c;
    const U blocks = bytes >> shift;
    auto span = [shift](U a, U b, U remaining) {
        const U x = (a & 63) >> shift, y = (b & 63) >> shift;
        const U maxWidth = 0x4000 - (x > y ? x : y);
        return remaining < maxWidth ? remaining : maxWidth;
    };
    const U skip = ((dst | bytes) & 63) ? 0 : 5;
    U needed = header + setup + tail - skip;
    for (U done = 0; done < blocks;) {
        U off = done << shift;
        done += span(src + off, dst + off, blocks - done);
        needed += perRun;
    }
    const auto &a = m0.units[1].main;
    if (needed > room || a.length != passWords || a.count != 4 || a.patch[2].index != 180 ||
        a.patch[3].index != 288)
        return 0;
    Values p{};
    p[Field::Common] = base;
    if (!put(out, room, {a.words, header, a.patch, 3}, p))
        return 0;
    U n = header;
    // Partial cache lines need a CCU clean, invalidate and idle before 2D.
    const U begin[setup] = {0x70460001, 0x21, 0x70460001, 0x19, 0x70268000,
                            0x488c0101, 0, 0x408c0001, control, 0x48840001, control,
                            0x48b2d201, 0x20000000, 0x40a9bf01, shader};
    for (U i = skip; i < setup; ++i)
        out[n++] = begin[i];
    for (U left = blocks; left;) {
        const U w = span(src, dst, left);
        const U x = (src & 63) >> shift, y = (dst & 63) >> shift;
        // Bases are 64-byte aligned. Both ends are inclusive. Zero pitch
        // is valid for a single row. Never round the last byte upwards.
        const U run[perRun] = {
            0x48b2c085, 0x500000 | format, 0x8000 | (x + w), src & ~63u, 0, 0,
            0x408c1704, format, dst & ~63u, 0, 0,
            0x48840502, y, y + w - 1,
            0x40840104, x << 8, (x + w - 1) << 8, 0, 0,
            0x702c0001, 3};
        for (U word : run)
            out[n++] = word;
        src += w << shift;
        dst += w << shift;
        left -= w;
    }
    out[n++] = 0x70460001;
    out[n++] = 0x21;
    out[n++] = 0x70460001;
    out[n++] = 0x20;
    return n == needed ? n : 0;
}
} // namespace zorn::pm4
