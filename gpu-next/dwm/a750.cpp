#include "mip.h"
#include "../../gpu266/attachment.h"
#include "a750.h"
#include "../aperture.h"
namespace zorn::desktop::adreno {
namespace {
constexpr U invalid = 252;
constexpr U width(U v) { return v ? 32 - __builtin_clz(v) : 0; }
constexpr U parity(U x) {
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x9669u >> (x & 15)) & 1;
}
constexpr U reg(U r, U n) {
    return 0x40000000u | (parity(r) << 27) | (r << 8) | (parity(n) << 7) | n;
}
constexpr U cmd(U op, U n) {
    return 0x70000000u | (parity(op) << 23) | (op << 16) | (parity(n) << 15) | n;
}
static_assert(reg(0xa018, 3) == 0x48a01883 && cmd(0x3f, 3) == 0x70bf8003);
U bits(float x) { return __builtin_bit_cast(U, x); }
bool finite(float x) { return (bits(x) & 0x7f800000) != 0x7f800000; }
U pack(U x, U y, U z, U w) { return x | (y << 8) | (z << 16) | (w << 24); }
bool add(Routes &r, U id, U mask, U offset, bool flat) {
    if (r.n >= 32 || id >= invalid || !mask || mask > 15 || offset + width(mask) > 128)
        return false;
    for (U i = 0; i < width(mask); i++) {
        U bit = offset + i;
        if (!(mask & (1u << i)))
            continue;
        auto &word = r.occupied[bit / 32];
        if (word & (1u << (bit % 32)))
            return false;
        word |= 1u << (bit % 32);
        if (flat)
            r.flat[bit / 16] |= 1u << (2 * (bit % 16));
    }
    r.outputs[r.n / 2] |= (id | (mask << 8)) << (16 * (r.n % 2));
    r.offsets[r.n / 4] |= offset << (8 * (r.n % 4));
    r.n++;
    U end = offset + width(mask);
    if (end > r.components)
        r.components = end;
    return true;
}
} // namespace
bool connect(Routes &r, const a750_layout &vs, const a750_layout &ps) {
    r = {};
    if (vs.clip || vs.cull || ps.varyings > 124 || vs.position >= invalid)
        return false;
    for (U loc = 0; loc < 32; loc++) {
        U in = ps.interface_slots[loc], out = vs.interface_slots[loc];
        if (!in)
            continue;
        if ((in & ~0x17f0fu) || (out & ~0xff0fu) || ((in & 15) & ~out) ||
            !add(r, out >> 8, in & 15, (in >> 8) & 127, in >> 16))
            return false;
    }
    if (r.components != ps.varyings)
        return false;
    // VPC transfers through the highest requested component, including
    // holes in a sparse mask. Keep the producer write masks and the
    // overlap test above exact, then enable the entire transfer span.
    for (U v : ps.interface_slots) {
        for (U i = 0; i < width(v & 15u); ++i) {
            const U bit = ((v >> 8) & 127) + i;
            r.occupied[bit / 32] |= 1u << (bit % 32);
        }
    }
    // Position and point size are consumed by rasterization. Their lanes
    // do not participate in the fragment shader's varying mask.
    U mask[4];
    for (U i = 0; i < 4; i++)
        mask[i] = r.occupied[i];
    if (!add(r, vs.position, 15, r.components, false))
        return false;
    r.psize = 255;
    if (vs.point_size != invalid) {
        r.psize = r.components;
        if (!add(r, vs.point_size, 1, r.psize, false))
            return false;
    }
    for (U i = 0; i < 4; i++)
        r.occupied[i] = mask[i];
    return true;
}
bool valid(const Program &p, Stage stage) {
    if (!p.binary || !p.code)
        return false;
    auto &h = p.binary->info;
    auto &x = p.binary->state;
    if (h.gen != 7 || h.stage != (stage == Stage::Vertex ? 0u : 4u) || !h.dwords || h.dwords % 2 ||
        h.dwords > p.bytes / 4 || h.bytes != p.bytes || p.bytes > 32768 || p.bytes % 128 ||
        h.constants >> 14 || h.images >> 16 || h.samplers >> 16 || x.constants > 1020 ||
        x.constants % 4 || !x.instructions || x.instructions > p.bytes / 128 || x.private_bytes ||
        x.immediate_words || x.full_regs > 63 || x.half_regs > 63 || x.branches > 63 ||
        x.prefetch_count > 4 || (x.flags & 0xffc0u) || ((x.flags >> 16) & ~h.images) ||
        x.sysval_count > 255 || x.clip || x.cull)
        return false;
    if (stage == Stage::Vertex) {
        if (x.position >= invalid || x.vertex > invalid || x.instance > invalid || x.prefetch_count)
            return false;
        for (U i = 0; i < 32; i++)
            if (bool(x.attributes & (1u << i)) != bool(x.fetch[i]) ||
                (x.fetch[i] && (!(x.fetch[i] & 15) || (x.fetch[i] >> 4) >= invalid)))
                return false;
    } else {
        if (!exportRegister(x.color & 65535) || ((x.color >> 16) && !secondExport(x)) ||
            x.face > invalid || x.coord > invalid ||
            x.attributes || x.ij[3] != invalid || x.varyings > 124)
            return false;
        for (U v : x.ij)
            if (v > invalid)
                return false;
    }
    U samplers = 0, images = 0;
    for (U i = 0; i < x.prefetch_count; i++) {
        U c = x.prefetch[i];
        if (c >> 24 != 4 || !(c & (15u << 19)) || x.bary >= 7 ||
            (x.ij[x.bary] != invalid && x.ij[x.bary] != 0))
            return false;
        samplers |= 1u << ((c >> 7) & 7);
        images |= 1u << ((c >> 10) & 7);
    }
    return h.prefetch_images == images && h.prefetch_samplers == samplers &&
           !(images & ~h.images) && !(samplers & ~h.samplers);
}
namespace {
// Offsets and capacities in dwords. Primary, nested commands and private
// data have disjoint bounds even when a malformed draw exhausts its slot.
struct Writer {
    volatile U *dst;
    U begin, at, end;
    bool bad = false;
    void word(U v) {
        if (at >= end) {
            bad = true;
            return;
        }
        dst[at++] = v;
    }
    template <typename... T> void r(U address, T... values) {
        word(reg(address, sizeof...(values)));
        (word(U(values)), ...);
    }
    template <typename... T> void op(U code, T... values) {
        word(cmd(code, sizeof...(values)));
        (word(U(values)), ...);
    }
    void array(U address, const U *v, U n) {
        if (!n)
            return;
        if (n > 127) {
            bad = true;
            return;
        }
        word(reg(address, n));
        for (U i = 0; i < n; i++)
            word(v[i]);
    }
    U allocate(U length, U align = 1) {
        U base = (at + align - 1) & ~(align - 1);
        if (base > end || length > end - base) {
            bad = true;
            return 0;
        }
        at = base + length;
        return base;
    }
};
struct Encoder {
    Scratch &s;
    U va;
    Writer list, states, heap;
    // The first six state groups have only these three inputs in a
    // single IB. Reissue their exact headers after the per-draw reset.
    // Never read back WC memory or depend on previous GPU register values.
    struct StaticGroups {
        U vertex, pixel, dual, count;
        struct Ref { U flags, address; } refs[6];
    } cached{};
    U address(U i) const { return va + 4 * i; }
    U gpu(U id) const { return s.inputs.addresses[id - 1]; }
    void group(U id, U mask = 7) {
        auto &b = states;
        if (b.bad || b.at <= b.begin || b.at - b.begin > 65535 || id > 31) {
            list.bad = true;
            return;
        }
        list.op(0x43, (id << 24) | (mask << 20) | (b.at - b.begin), address(b.begin), 0);
        b.begin = b.at;
    }
    void saveGroup(U id, U mask = 7) {
        if (cached.count >= 6 || states.bad || states.at <= states.begin) {
            list.bad = true;
            return;
        }
        cached.refs[cached.count++] = {(id << 24) | (mask << 20) | (states.at - states.begin),
                                      address(states.begin)};
        group(id, mask);
    }
    const Program *shader(U id, Stage stage, U &addr) {
        for (U i = 0; i < s.inputs.count; i++) {
            auto &item = s.inputs.items[i];
            if (item.id != id)
                continue;
            const auto &p = item.program;
            if (!valid(p, stage))
                return nullptr;
            if (!s.uploaded[i]) {
                U start = heap.allocate(p.bytes / 4, 32);
                if (!start)
                    return nullptr;
                for (U j = 0; j < p.bytes / 4; j++)
                    heap.dst[start + j] = p.code[j];
                s.uploaded[i] = address(start);
            }
            addr = s.uploaded[i];
            return &p;
        }
        return nullptr;
    }
    bool attributes(const a750_layout &v);
    bool descriptors(const Binary &shader, bool vertex);
    void pipeline(const Binary &vs, const Binary &ps, U vertex, U pixel);
    void vertexState(const a750_layout &v, U vertex);
    bool raster();
    bool draw();
};
bool Encoder::attributes(const a750_layout &v) {
    auto &d = s.draw;
    auto &b = states;
    U decoded[64]{}, fetch[32]{}, count = 0, streams = 0;
    for (U i = 0; i < 32; i++) {
        if (!(v.attributes & (1u << i)))
            continue;
        auto a = d.layout.list;
        U j = 0;
        for (; j < d.layout.count; j++)
            if (a[j].location == i)
                break;
        if (j == d.layout.count)
            return false;
        auto &x = a[j];
        const auto &stream = d.vertex[x.slot];
        // D3D11 IA: unbound slots return four zeroes, including W.
        // A *bound* out-of-range fetch keeps the format defaults instead.
        bool absent = !stream.id;
        auto fmt = fetchFormat(absent ? 2 : x.format);
        if (!fmt.code)
            return false;
        U swap = !absent && x.format == 87 ? 1 : 0;
        U offset = absent || stream.bytes == stream.offset ? 0 : x.offset;
        decoded[count * 2] = (fmt.integer ? 0x40000000u : 0xc0000000u) | (swap << 28) |
                             (fmt.code << 20) | (U(x.perInstance != 0) << 17) | (offset << 5) | x.slot;
        decoded[count * 2 + 1] = x.vfdStep();
        streams |= 1u << x.slot;
        fetch[count++] = v.fetch[i];
    }
    b.r(0xa000, count * 0x101);
    b.array(0xa0d0, fetch, count);
    b.r(0xa001, pack(v.vertex, v.instance, invalid, invalid));
    group(1, 6);
    if (count) {
        b.array(0xa090, decoded, count * 2);
        group(29);
        U zeros = 0;
        for (U i = 0; i < width(streams); i++) {
            auto &stream = d.vertex[i];
            if (!(streams & (1u << i))) {
                b.r(0xa010 + 4 * i, 0, 0, 0);
            } else if (stream.offset == stream.bytes) {
                // A stride-zero constant in the immutable batch heap. No
                // indirection into allocation zero or a neighbouring mapping.
                if (!zeros) {
                    U pos = heap.allocate(4, 4);
                    if (heap.bad)
                        return false;
                    for (U j = 0; j < 4; j++)
                        heap.dst[pos + j] = 0;
                    zeros = address(pos);
                }
                b.r(0xa010 + 4 * i, zeros, 0, 16);
            } else {
                b.r(0xa010 + 4 * i, gpu(stream.id) + stream.offset, 0,
                    stream.bytes - stream.offset);
            }
        }
        group(9);
        b.word(cmd(0x5c, width(streams) * 2));
        for (U i = 0; i < width(streams); i++) {
            b.word(0xa013 + 4 * i);
            b.word((streams & (1u << i)) && d.vertex[i].bytes != d.vertex[i].offset
                       ? d.vertex[i].stride
                       : 0);
        }
        group(27);
    }
    b.r(0xa00e, d.index.id ? U(d.vertexOffset) : d.first, d.firstInstance);
    group(13);
    return true;
}
bool Encoder::descriptors(const Binary &shader, bool vertex) {
    const auto &info = shader.info;
    U tex = width(info.images), samp = width(info.samplers);
    U t = tex ? heap.allocate(16 * tex, 16) : 0;
    U a = samp ? heap.allocate(4 * samp, 4) : 0;
    if (heap.bad)
        return false;
    for (U i = 0; i < 16 * tex; i++)
        heap.dst[t + i] = 0;
    for (U i = 0; i < 4 * samp; i++)
        heap.dst[a + i] = 0;
    U cb = 0, sm = 0, im = 0;
    auto &d = s.draw;
    auto &b = states;
    for (U i = 0; i < d.size; i++) {
        auto &e = d.bindings[i];
        if ((e.binding < 160) != vertex)
            continue;
        U k = e.binding % 160;
        if (k < 14) {
            ConstantDescriptor cbv{};
            if(!e.allocation){
                if(e.bytes || !unboundConstant(e.range))return false;
            }else if (!constantDescriptor(e.range,e.bytes,gpu(e.allocation),cbv))
                return false;
            // CP_LOAD_STATE6, direct UBO descriptor. SIZE is in vec4s.
            b.op(vertex ? 0x32 : 0x34, (1u << 22) | ((vertex ? 8 : 12) << 18) | (2 << 14) | k, 0, 0,
                 cbv.address,cbv.size);
            cb |= 1u << k;
        } else if (k >= 16 && k < 32) {
            U slot = k - 16;
            if (slot >= samp)
                return false;
            auto &v = e.sampler;
            if (!v.valid())
                return false;
            auto p = heap.dst + a + 4 * slot;
            p[0] = v.word0();
            p[1] = v.word1();
            p[2] = v.word2();
            sm |= 1u << slot;
        } else if (k >= 32 && k < 48) {
            U slot = k - 32;
            if (slot >= tex)
                return false;
            if(!e.allocation){
                if(e.bytes || !unboundImage(e.range))return false;
                // A7xx uses the same all-zero 16-dword null descriptor
                // for images and typed buffers. The heap was cleared above.
                im |= 1u << slot;
                continue;
            }
            auto &h = *s.inputs.headers[e.allocation - 1];
            auto p = heap.dst + t + 16 * slot;
            if (bool((shader.state.flags >> 16) & (1u << slot)) != bool(e.bytes))
                return false;
            if (e.bytes) {
                const auto &r = e.range;
                if (!validBufferView(r, e.bytes) || h.flags != wd::bufferData || h.w != e.bytes)
                    return false;
                auto fmt = fetchFormat(r.format);
                U start = gpu(e.allocation) + r.first * fmt.bytes;
                // A7xx FDL6 buffer view. Bounds in elements, aligned base
                // plus initial offset in texels. Missing channels read 0/1.
                U swiz = ((fmt.components > 1 ? 1u : 4u) << 7) |
                         ((fmt.components > 2 ? 2u : 4u) << 10) |
                         ((fmt.components > 3 ? 3u : 5u) << 13);
                p[0] = (fmt.code << 22) | swiz | (r.format == 87 ? 1u << 30 : 0);
                p[1] = r.elements;
                p[2] = (4u << 29) | (((start & 63u) / fmt.bytes) << 16) | 16u;
                p[4] = start & ~63u;
                im |= 1u << slot;
                continue;
            }
            if (h.flags == wd::mipImage) {
                const auto &r = e.range;
                if (!mipDescriptor(p, h, gpu(e.allocation), r.first, r.elements,r.format))
                    return false;
                im |= 1u << slot;
                continue;
            }
            if (!wd::sampleTag(h.format,e.range.format) || e.range.first || e.range.elements)
                return false;
            p[0] = unormTexture(e.range.format?e.range.format:h.format);
            p[1] = h.w | (h.h << 15);
            p[2] = 0x20000000 | (h.pitch << 7);
            p[4] = gpu(e.allocation);
            p[5] = 0x20000;
            if(wd::renderOnly(h) && !g266::sampleTarget(p,{gpu(e.allocation),
                    wd::attachmentPages(h)*pageBytes,h.w,h.h}))return false;
            im |= 1u << slot;
        } else
            return false;
    }
    if (tex)
        b.r(vertex ? 0xa8a8 : 0xa9e4, address(t), 0);
    if (samp)
        b.r(vertex ? 0xa8a0 : 0xa9e0, address(a), 0);
    if (cb || tex || samp)
        group(vertex ? 10 : 12, vertex ? 7 : 6);
    return cb == info.constants && sm == info.samplers && im == info.images;
}
U config(const binary_info &h) {
    return 0x100u | (width(h.images) << 9) | (width(h.samplers) << 17);
}
U control(const a750_layout &x) {
    return (x.branches << 14) | (x.full_regs << 7) | (x.half_regs << 1);
}
void Encoder::pipeline(const Binary &vs, const Binary &ps, U vertex, U pixel) {
    const auto &v = vs.state;
    const auto &p = ps.state;
    auto &b = states;
    const bool dual = dualSource(s.draw.blend);
    if (cached.count == 6 && cached.vertex == vertex && cached.pixel == pixel &&
        cached.dual == U(dual)) {
        for (const auto &ref : cached.refs)
            list.op(0x43, ref.flags, ref.address, 0);
        return;
    }
    cached.vertex = vertex;
    cached.pixel = pixel;
    cached.dual = U(dual);
    cached.count = 0;
    b.r(0xab00, 5);
    b.r(0xab1f, 0x9f);
    b.r(0xa823, config(vs.info));
    b.r(0xa827, 0x100u | (v.constants >> 2));
    b.r(0xa83b, 0);
    b.r(0xa83f, 0);
    b.r(0xa863, 0);
    b.r(0xa867, 0);
    b.r(0xa894, 0);
    b.r(0xa898, 0);
    b.r(0xab04, config(ps.info));
    b.r(0xab03, 0x100u | (p.constants >> 2));
    saveGroup(0);
    b.r(0xa002, 0xfcfc);
    saveGroup(3);
    b.r(0xa003, 0xfcfcfcfc, 0xfc);
    saveGroup(4);
    b.r(0xa005, 0xfcfc);
    saveGroup(5);
    const auto &r = s.routes;
    b.op(0x5c, 0x9216, 0, 0x9305, 0, 0x9808, 0);
    b.array(0xa803, r.outputs, (r.n + 1) / 2);
    b.array(0xa813, r.offsets, (r.n + 3) / 4);
    b.r(0x9301, r.components | (p.varyings << 8) | (r.psize << 16));
    b.r(0x9101, 0xffff00);
    b.r(0x9311, 0xffff00);
    b.r(0x8001, 0);
    b.r(0x9b01, r.components | (r.psize != 255 ? 256 : 0));
    b.r(0xa802, r.n);
    b.r(0x9104, 0xffffff);
    b.r(0x9314, 0xffffff);
    b.r(0x809b, 0);
    b.array(0x9200, r.flat, (p.varyings + 15) / 16);
    for (U i = 0; i < p.varyings; i += 16)
        b.r(0x9208 + i / 16, 0);
    saveGroup(7, 6);
    U varying = p.varyings ? 1 : 0;
    U dbl = (p.flags & A750_DOUBLE) ? 1 : 0;
    U flags = control(p) | (dbl << 20) | (varying << 22) | (1u << 24);
    if (p.flags & A750_MERGED)
        flags |= 1u << 31;
    if (p.flags & A750_EARLY)
        flags |= 1u << 28;
    if (p.flags & A750_LOD)
        flags |= 1u << 26;
    b.r(0xa980, flags);
    b.r(0xab05, p.instructions);
    b.r(0xa982, 0, pixel, 0, 0, 0, 0, 0);
    b.r(0xa9a9, 0);
    b.r(0xaa01, 0);
    b.r(0xa006, 0);
    b.r(0x9806, 0);
    b.r(0x8110, 2);
    const auto inputs = pixelInputs(p);
    U prefetch = 0x1ff7fc0u | p.prefetch_count | inputs.ijDisable;
    if (p.flags & A750_QUAD_END)
        prefetch |= 16;
    b.word(reg(0xa99e, p.prefetch_count + 1));
    b.word(prefetch);
    for (U i = 0; i < p.prefetch_count; i++)
        b.word(p.prefetch[i]);
    if (p.prefetch_count) {
        b.word(reg(0xa9a3, p.prefetch_count));
        for (U i = 0; i < p.prefetch_count; i++)
            b.word(0);
    }
    auto &ij = p.ij;
    U zw = p.coord == invalid ? invalid : p.coord + 2;
    b.r(0xa9c7, 7, 0xfcfcfc00 | p.face, pack(ij[0], ij[4], ij[2], ij[5]),
        pack(ij[1], ij[6], p.coord, zw), 0xfcfc);
    b.r(0xa9ae, inputs.control);
    b.r(0xa9c6, dbl | (varying << 1));
    b.r(0x8005, inputs.interp);
    b.r(0x8809, inputs.interp | (varying << 10), inputs.face);
    b.r(0x8810, 0);
    b.r(0x8101, 0);
    b.r(0x8109, 0);
    b.r(0x9212, ~r.occupied[0], ~r.occupied[1], ~r.occupied[2], ~r.occupied[3]);
    b.r(0x9304, 0xff00ff00u | (varying << 16) | p.varyings);
    // A7xx uses two FS output registers but only one destination surface.
    // Select the path per draw, including when a batch switches back to RT0.
    b.r(0xa98c, 0xfcfcfc00u | U(dual));
    if (dual)
        b.r(0xa98e, p.color & 65535, (p.color >> 16) - 1);
    else
        b.r(0xa98e, p.color & 65535);
    b.r(0xa98b, dual ? 255 : 15);
    b.r(0xaa02, 0, 0);
    b.r(0x880b, U(dual));
    b.r(0x880d, dual ? 255 : 15);
    saveGroup(8, 6);
}
void Encoder::vertexState(const a750_layout &v, U vertex) {
    auto &b = states;
    b.r(0xa800, control(v) | ((v.flags & A750_MERGED) ? 1u << 20 : 0) |
                    ((v.flags & A750_EARLY) ? 1u << 21 : 0));
    b.r(0xa824, v.instructions);
    b.r(0xa81b, 0, vertex, 0, 0, 0, 0, 0);
    b.r(0xa825, 0);
    b.r(0xa82d, 0);
    b.r(0x9b07, 0);
    b.r(0xa008, 0);
    b.r(0x910c, 0);
    b.r(0x910b, 0);
    // Group 1 also contains the input destinations emitted by attributes().
}
bool blend(U &bits, U src, U dst, U op, bool alpha) {
    constexpr U factor[] = {99, 0, 1, 4, 5, 6, 7, 10, 11, 8, 9, 16, 99, 99, 12, 13, 20, 21, 22, 23};
    if (src >= 20 || dst >= 20 || factor[src] == 99 || factor[dst] == 99 || !op || op > 5)
        return false;
    auto get = [&](U n) { return factor[n] + (n >= 14 && n <= 15 && alpha ? 2 : 0); };
    bits = get(src) | ((op - 1) << 5) | (get(dst) << 8);
    return true;
}
bool Encoder::raster() {
    auto &b = states;
    const auto &d = s.draw;
    auto &v = d.viewport;
    for (auto f : v)
        if (!finite(f))
            return false;
    if (!(v[2] > 0 && v[3] > 0 && v[0] >= -32768 && v[1] >= -32768 && v[2] <= 32768 &&
          v[3] <= 32768 && v[0] + v[2] <= 32768 && v[1] + v[3] <= 32768 && v[4] >= 0 &&
          v[4] <= v[5] && v[5] <= 1))
        return false;
    b.r(0x80a0, 2);
    group(18);
    b.r(0x8100, 0);
    b.r(0x810b, 0);
    b.r(0x8898, 0);
    b.r(0x8094, 0);
    b.r(0x8870, 0);
    group(17);
    b.r(0x8010, bits(v[0] + v[2] * 0.5f), bits(v[2] * 0.5f), bits(v[1] + v[3] * 0.5f),
        bits(-v[3] * 0.5f), bits(v[4]), bits(v[5] - v[4]));
    U corner = ((d.height - 1) << 16) | (d.width - 1);
    b.r(0x80d0, 0, corner);
    b.r(0x8070, bits(v[4]), bits(v[5]));
    b.r(0x8006, 0); // conservative guard band
    b.r(0x88c0, bits(v[4]), bits(v[5]));
    group(19);
    auto &r = d.scissor;
    b.r(0x80b0, r.x | (r.y << 16), (r.x + r.w - 1) | ((r.y + r.h - 1) << 16));
    group(20);
    // A7xx has three copies of polygon mode (Turnip tu6_emit_rast).
    // Program all of them for each draw, including the return to solid.
    // Preserve W clipping, viewport and depth clamp when skipping near/far.
    const bool wire = (d.rasterFlags & wireTriangles) != 0;
    const U polygon = wire ? 2u : 3u;
    b.r(0x8090, (wire ? 0x10u : 0x2010u) | ((d.rasterFlags & frontCCW) ? 0 : 4) | (d.cull - 1));
    b.r(0x8000, 0xe0u | ((d.rasterFlags & disableDepthClip) ? 6u : 0u));
    b.r(0x9108, polygon);
    b.r(0x9809, polygon);
    b.r(0x9307, polygon);
    b.r(0x9107, 0);
    b.r(0x9317, 0);
    b.r(0x8801, 0);
    b.r(0x8116, 0);
    b.r(0xa9aa, 0);
    b.r(0x980a, 0);
    b.r(0x8099, 0);
    b.r(0x8091, 0xffc00001, 16);
    group(21);
    b.r(0x8095, 0, 0, 0);
    group(22);
    b.r(0x8860, bits(d.factor[0]), bits(d.factor[1]), bits(d.factor[2]), bits(d.factor[3]));
    group(23);
    b.r(0x8880, 0);
    b.r(0x8115, 0);
    b.r(0x8888, 0);
    b.r(0x8889, 0);
    b.r(0x8887, 0);
    group(24);
    b.r(0x8871, 0);
    b.r(0x8114, 0);
    b.r(0x8878, 0, 0);
    group(25);
    b.r(0x80a4, 0);
    b.r(0x8804, 0);
    b.r(0xb304, 0);
    group(26);
    auto &x = d.blend;
    U rgb = 1, alpha = 1;
    if (x.enabled && (!blend(rgb, x.colorSrc, x.colorDst, x.colorOp, false) ||
                      !blend(alpha, x.alphaSrc, x.alphaDst, x.alphaOp, true)))
        return false;
    U read = x.enabled || x.mask != 15;
    const U extra = U(dualSource(x));
    b.r(0xa989, 0x100 | read | (extra << 9));
    b.r(0x8865, 0xffff0100u | read | (extra << 9));
    b.r(0x8820, (x.mask << 7) | (x.enabled ? 3 : 0), rgb | (alpha << 16));
    b.r(0xa98d, 1 + extra);
    b.r(0x880c, 1 + extra);
    group(28);
    b.r(0x88f4, 0);
    b.r(0xa9ad, 0);
    b.r(0x80f4, 0);
    group(31);
    return true;
}
bool Encoder::draw() {
    const auto &d = s.draw;
    U vaddr = 0, paddr = 0;
    auto v = shader(d.vs, Stage::Vertex, vaddr), p = shader(d.ps, Stage::Pixel, paddr);
    if (!v || !p || (dualSource(d.blend) && !secondExport(p->binary->state)) ||
        !connect(s.routes, v->binary->state, p->binary->state))
        return false;
    const auto &vs = *v->binary, &ps = *p->binary;
    // Clear all previous groups, including sparse texture slots and attributes.
    list.op(0x43, 0x40000, 0, 0);
    bool strip = d.index.id && stripTopology(d.topology);
    if (strip)
        list.r(0x9803, d.index.stride == 2 ? 0xffffu : ~0u);
    list.r(0x9b00, strip);
    list.r(0x9109, strip);
    list.r(0x9802, 0);
    list.r(0xb300, 0, 4);
    list.r(0x80a2, 0, 4);
    list.r(0x8802, 0, 4);
    pipeline(vs, ps, vaddr, paddr);
    vertexState(vs.state, vaddr);
    if (!attributes(vs.state) || !descriptors(vs, true) || !descriptors(ps, false) || !raster() ||
        heap.bad || states.bad || list.bad)
        return false;
    // Turnip tu_util.h and adreno_pm4.xml pc_di_primtype. GRAS_SU_POINT_SIZE
    // is 16 in 12.4 units and GRAS_SU_CNTL.LINEHALFWIDTH is 2 in 6.2.
    U primitive = a750Primitive(d.topology);
    if (!primitive)
        return false;
    if (d.index.id) {
        auto &i = d.index;
        list.op(0x38, primitive | 0x100 | (i.stride == 2 ? 0x400 : 0x800), d.instances, d.count,
                d.first, gpu(i.id) + i.offset, 0, (i.bytes - i.offset) / i.stride);
    } else
        list.op(0x38, primitive | 0xd80, d.instances, d.count);
    return !list.bad;
}
} // namespace
U record(Scratch &s, U entry, volatile U *dest, U words,const g267::Cut *cut) {
    auto &q = s.inputs;
    auto &l = s.list;
    if (!dest || words != (pm4::stride - pm4::primary) / 4 ||
        entry < pm4::base + pm4::slotStart + pm4::primary ||
        (entry - pm4::base - pm4::slotStart - pm4::primary) % pm4::stride ||
        (entry - pm4::base - pm4::slotStart - pm4::primary) / pm4::stride >= slots || !q.objects ||
        q.objects > limit || q.objects != l.resources || q.count > 16 || !q.count)
        return 0;
    for (U i = 0; i < q.objects; i++) {
        auto h = q.headers[i];
        if (!h || !wd::validHeader(*h) || h->pitch % 64 || !h->pitch || q.addresses[i] % 4096 ||
            q.addresses[i] < window ||
            Fence(q.addresses[i]) + Fence(wd::backingPages(*h))*pageBytes > window + Fence(segmentPages) * 4096)
            return 0;
        for (U j = 0; j < i; j++)
            if (q.addresses[j] == q.addresses[i])
                return 0;
    }
    for (U &id : s.uploaded)
        id = 0;
    constexpr U lists = 1024, states = lists + 0x4000, heap = states + 0x4000;
    // Words incl. worst alignment for immutable code, two stages of
    // sixteen textures and samplers, and one zero attribute per draw.
    static_assert(heap + binaryLimit * (8192 + 31) +
                  drawLimit * (2 * (256 + 15 + 64 + 3) + 4 + 3) <=
                  (pm4::stride - pm4::primary) / 4);
    Encoder enc{s,
                entry,
                {dest, lists, lists + pm4::passHead, states},
                {dest, states, states, heap},
                {dest, heap, heap, words}};
    // Each draw has passed range and binding checks before encoding.
    // Only seal after the last byte and the complete resource set match.
    // A rejected prefix remains private in the unpublished tail slot.
    static_assert(g267::Cut::limit==drawLimit);
    if(cut && !cut->valid(entry,l.operations))return 0;
    U ordinal=0;
    if (!walkDraws(l,q.headers,s.draw,[&](){
        if(!cut)return enc.draw();
        U i=ordinal++;
        if(i<cut->skip)return true; // walkDraws still validates every reference
        auto &b=enc.list;
        // A750 CP_COND_EXEC tests gate != 0 && signed(gate) < 2.
        // Skip a complete draw-state group and its marker together. Never
        // patch a published IB, branch into a draw, or expose a predicate VA.
        if(i>cut->skip)b.op(0x44,cut->gate(),0,cut->gate(),0,2,0);
        const U begin=b.at;
        if(b.bad || !enc.draw())return false;
        b.op(0x3d,cut->stamp(i),0,cut->tag);
        if(b.bad || b.at-begin>0x3fff)return false;
        if(i>cut->skip)b.dst[begin-1]=b.at-begin;
        return true;
    }))return 0;
    auto h = q.headers[0];
    return pm4::graphicsPass(dest, entry, q.addresses[0], h->pitch, h->w, h->h,
                             enc.list.at - lists, h->format)
               ? pm4::passWords
               : 0;
}
} // namespace zorn::desktop::adreno
