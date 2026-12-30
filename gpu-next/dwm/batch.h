#pragma once
#include "wire.h"
#include "state.h"
#include "../allocation.h"

namespace zorn::desktop {
// The UMD names handles only. Check both independently resolved extents,
// including the real allocation pitch for non-aligned windows.
inline bool validTransfers(const List &l, const wd::Header *const *headers, U turns=0) {
    if(turns && (turns>3 || l.magic!=api || l.resources!=2))return false;
    if (l.magic == byteCopy) {
        if (!validBytes(l) || !headers)
            return false;
        for (U i = 0; i < 2; ++i) {
            auto *h = headers[i];
            if (!h || !wd::validHeader(*h) || (h->flags != wd::bufferData && h->flags != wd::mipImage))
                return false;
        }
        auto &o = l.ops[0];
        if (headers[0]->flags == wd::mipImage || headers[1]->flags == wd::mipImage)
            return wd::sameHeader(*headers[0], *headers[1]) && !o.to.x && !o.sx &&
                   o.to.w == wd::storageBytes(*headers[0]);
        return o.to.x + o.to.w <= headers[0]->w && o.sx + o.to.w <= headers[1]->w;
    }
    if (!validList(l, 8192, 8192) || !headers)
        return false;
    for (U i = 0; i < l.resources; i++) {
        auto p = headers[i];
        if (!p || !wd::validHeader(*p) || p->format == 103 || p->flags == wd::bufferData || p->flags == wd::mipImage || p->w > 8192 ||
            p->h > 8192 || p->pitch != wd::linearPitch(p->w, p->format))
            return false;
    }
    auto &d = *headers[0];
    for (U i = 0; i < l.operations; i++) {
        auto &op = l.ops[i];
        auto r = op.to;
        if (wd::sampledColor(d.format) && (turns || op.kind!=Kind::Copy))return false;
        if(turns && (op.kind!=Kind::Copy || wd::byteSurface(d.format)))return false;
        if (r.x + r.w > ((turns&1)?d.h:d.w) || r.y + r.h > ((turns&1)?d.w:d.h))
            return false;
        // validList already checked Fill operands. Dynamic targets use a
        // clipped replace pass at their own pitch, including non-panel sizes.
        if (op.kind == Kind::Fill) {
            if (d.format == 61)
                return false;
            continue;
        }
        auto &src = *headers[1 + op.src - layer];
        if ((wd::sampledColor(src.format) || wd::sampledColor(d.format)) && src.format!=d.format)
            return false;
        if (((wd::byteSurface(d.format) || wd::byteSurface(src.format)) && d.format != src.format) ||
            op.sx + r.w > src.w || op.sy + r.h > src.h)
            return false;
        if (op.kind == Kind::Over && (d.format != 87 || src.format != 87 || d.w != 1440 || d.h != 3200 || src.w != d.w || src.h != d.h))
            return false;
    }
    return true;
}
// Keep the OS-private DMA metadata small. Only bound streams, active
// attributes and descriptors are copied. Shader ids are context-local.
// The only resource references on the wire are 1-based allocation slots.
struct Codec {
    Payload &payload;
    U pos;
    bool writing;
    // G212 leaves only the initial VS, PS and tagged target uncompressed.
    // A two-bit code per word selects zero/byte/half/word, including for
    // floating point bits. No inherited state. Accept the previous raw
    // and first-raw formats for recorded workloads.
    bool compact = false;
    bool raw(void *p, U count) {
        if (payload.size > sizeof(payload.data) || pos > payload.size || count > payload.size - pos)
            return false;
        if (writing)
            __builtin_memcpy(payload.data + pos, p, count);
        else
            __builtin_memcpy(p, payload.data + pos, count);
        pos += count;
        return true;
    }
    bool bytes(void *p, U count) {
        if (!compact)
            return raw(p, count);
        auto dst = static_cast<unsigned char *>(p);
        if (count % 4)
            return false;
        for (U at = 0; at < count;) {
            U offset = pos;
            unsigned char sizes = 0;
            if (!raw(&sizes, 1))
                return false;
            for (U shift = 0; shift < 8; shift += 2) {
                if (at == count) {
                    if (sizes >> shift)
                        return false;
                    break;
                }
                U value = 0;
                if (writing) {
                    __builtin_memcpy(&value, dst + at, 4);
                    sizes |= (value > 65535 ? 3u : value > 255 ? 2u : U(value != 0)) << shift;
                }
                U mode = (sizes >> shift) & 3u;
                if (mode && !raw(&value, 1u << (mode - 1)))
                    return false;
                if (!writing)
                    __builtin_memcpy(dst + at, &value, 4);
                at += 4;
            }
            if (writing)
                payload.data[offset] = sizes;
        }
        return true;
    }
    static constexpr U tag = 0x80000000u, dense = 0x40000000u;
    static constexpr U prefix = __builtin_offsetof(Draw, target) + sizeof(U);
    static constexpr U tagAt = prefix - 1;
    bool grouped() const {
        return payload.size >= prefix && (payload.data[tagAt] & ((tag | dense) >> 24));
    }
    bool draw(Draw &d) {
        const bool first = pos == 0;
        if (!writing)
            d = {};
        auto start = reinterpret_cast<unsigned char *>(&d);
        U skip = 0;
        if (first) {
            if (!raw(start, prefix))
                return false;
            if (writing)
                payload.data[tagAt] |= dense >> 24;
            if ((d.target & (dense | tag)) == (dense | tag))
                return false;
            compact = writing || (d.target & dense);
            d.target &= ~(dense | tag);
            skip = prefix;
        } else
            compact = grouped();
        if (!bytes(start + skip, __builtin_offsetof(Draw, vertex) - skip) ||
            !bytes(&d.layout.count, sizeof(U)) || d.layout.count > 32 ||
            !bytes(d.layout.list, d.layout.count * sizeof(Attribute)))
            return false;
        U used = 0;
        for (U i = 0; i < d.layout.count; i++) {
            U k = d.layout.list[i].slot;
            if (k >= 32)
                return false;
            if (!(used & (1u << k)) && !bytes(&d.vertex[k], sizeof(Stream)))
                return false;
            used |= 1u << k;
        }
        constexpr U begin = __builtin_offsetof(Draw, viewport);
        return bytes(reinterpret_cast<unsigned char *>(&d) + begin,
                     __builtin_offsetof(Draw, bindings) - begin) &&
               d.size <= 2 * maxBindings && bytes(d.bindings, d.size * sizeof(Descriptor));
    }
};
// DXGI_FORMAT codes, also used by the UMD and offline shader backend.
// DXGI formats and A750 VFD codes. Integer inputs must not set FLOAT.
struct FetchFormat {
    U bytes, code, components;
    bool integer;
};
constexpr FetchFormat fetchFormat(U f) {
    switch (f) {
    case 2:
        return {16, 0x82, 4, false};
    case 3: // R32G32B32A32_UINT
        return {16, 0x83, 4, true};
    case 4: // R32G32B32A32_SINT
        return {16, 0x84, 4, true};
    case 6:
        return {12, 0x74, 3, false};
    case 7: // R32G32B32_UINT
        return {12, 0x72, 3, true};
    case 8: // R32G32B32_SINT
        return {12, 0x73, 3, true};
    case 10:
        return {8, 0x62, 4, false};
    case 11: // R16G16B16A16_UNORM
        return {8, 0x60, 4, false};
    case 12: // R16G16B16A16_UINT
        return {8, 0x63, 4, true};
    case 13: // R16G16B16A16_SNORM
        return {8, 0x61, 4, false};
    case 14: // R16G16B16A16_SINT
        return {8, 0x64, 4, true};
    case 16:
        return {8, 0x67, 2, false};
    case 17: // R32G32_UINT
        return {8, 0x68, 2, true};
    case 18: // R32G32_SINT
        return {8, 0x69, 2, true};
    case 24: // R10G10B10A2_UNORM
        return {4, 0x36, 4, false};
    case 25: // R10G10B10A2_UINT
        return {4, 0x3a, 4, true};
    case 26: // R11G11B10_FLOAT
        return {4, 0x42, 3, false};
    case 28:
        return {4, 0x30, 4, false};
    case 30: // R8G8B8A8_UINT
        return {4, 0x33, 4, true};
    case 31: // R8G8B8A8_SNORM
        return {4, 0x32, 4, false};
    case 32: // R8G8B8A8_SINT
        return {4, 0x34, 4, true};
    case 34:
        return {4, 0x45, 2, false};
    case 35: // R16G16_UNORM
        return {4, 0x43, 2, false};
    case 36: // R16G16_UINT
        return {4, 0x46, 2, true};
    case 37: // R16G16_SNORM
        return {4, 0x44, 2, false};
    case 38:
        return {4, 0x47, 2, true};
    case 41:
        return {4, 0x4a, 1, false};
    case 42:
        return {4, 0x4b, 1, true};
    case 43:
        return {4, 0x4c, 1, true};
    case 49: // R8G8_UNORM
        return {2, 0x0f, 2, false};
    case 50: // R8G8_UINT
        return {2, 0x11, 2, true};
    case 51: // R8G8_SNORM
        return {2, 0x10, 2, false};
    case 52: // R8G8_SINT
        return {2, 0x12, 2, true};
    case 54: // R16_FLOAT
        return {2, 0x17, 1, false};
    case 56: // R16_UNORM
        return {2, 0x15, 1, false};
    case 57: // R16_UINT
        return {2, 0x18, 1, true};
    case 58: // R16_SNORM
        return {2, 0x16, 1, false};
    case 59: // R16_SINT
        return {2, 0x19, 1, true};
    case 61: // R8_UNORM
        return {1, 0x03, 1, false};
    case 62:
        return {1, 0x05, 1, true};
    case 63: // R8_SNORM
        return {1, 0x04, 1, false};
    case 64: // R8_SINT
        return {1, 0x06, 1, true};
    case 87:
        return {4, 0x30, 4, false};
    default:
        return {};
    }
}
constexpr U attributeBytes(U f) { return fetchFormat(f).bytes; }
constexpr bool validBufferView(const BufferRange &r, U bytes) {
    U size = attributeBytes(r.format);
    return size && size != 12 && r.elements && (Fence(r.first) + r.elements) * size <= bytes;
}
constexpr bool validStream(const Stream &v) {
    return v.id ? v.bytes && v.offset <= v.bytes && v.stride <= 2048
                : !v.bytes && !v.offset && !v.stride;
}
constexpr bool validAttribute(const Attribute &a, const Stream &v) {
    U size = attributeBytes(a.format);
    U align = size > 4 ? 4 : size;
    return size && a.offset <= 2047 && validStream(v) &&
           !((v.stride | (a.offset + v.offset)) & (align - 1));
}
template <typename Visit> bool references(Draw &d, Visit visit) {
    if (!d.target || !d.vs || !d.ps || !d.instances || !d.count ||
        d.first > ~U(0) - (d.count - 1) || d.firstInstance > ~U(0) - (d.instances - 1) ||
        !d.width || !d.height || !basicTopology(d.topology) || !d.cull || d.cull > 3 ||
        !validRaster(d.rasterFlags,d.topology) || !validBlend(d.blend) || d.layout.count > 32 ||
        d.size > 2 * maxBindings || !visit(d.target, 0, true))
        return false;
    auto r = d.scissor;
    if (!r.w || !r.h || r.w > d.width || r.h > d.height || r.x > d.width - r.w ||
        r.y > d.height - r.h)
        return false;
    auto &ib = d.index;
    if (ib.id && ((ib.stride != 2 && ib.stride != 4) || ib.offset % ib.stride ||
                  ib.offset + (Fence(d.first) + d.count) * ib.stride > ib.bytes ||
                  !visit(ib.id, ib.bytes, false)))
        return false;
    if (!ib.id && (ib.bytes || ib.stride || ib.offset || d.vertexOffset))
        return false;
    U used = 0, locations = 0, divisors[32]{};
    for (U i = 0; i < d.layout.count; i++) {
        auto &a = d.layout.list[i];
        if (a.slot >= 32 || a.location >= 32)
            return false;
        U mask = 1u << a.slot;
        // VFD bounds the fetch, including indexed draws. An absent slot
        // has a single canonical wire encoding and never carries an address.
        if (!validAttribute(a, d.vertex[a.slot]) || (locations & (1u << a.location)))
            return false;
        locations |= 1u << a.location;
        if (used & mask) {
            if (divisors[a.slot] != a.perInstance)
                return false;
            continue;
        }
        used |= mask;
        divisors[a.slot] = a.perInstance;
        auto &v = d.vertex[a.slot];
        if (v.id && !visit(v.id, v.bytes, false))
            return false;
    }
    for (U i = 0; i < d.size; i++) {
        auto &b = d.bindings[i];
        U k = b.binding % 160;
        if (b.binding >= 320 || k == 14 || k == 15)
            return false;
        if (i && d.bindings[i - 1].binding >= b.binding)
            return false;
        if (k >= 16 && k < 32) {
            if (b.allocation || b.bytes || !b.sampler.valid())
                return false;
            continue;
        }
        if (k>=32 && k<48 && !b.allocation){
            if(b.bytes || !unboundImage(b.range))return false;
            continue;
        }
        if (k<14 && !b.allocation){
            if(b.bytes || !unboundConstant(b.range))return false;
            continue;
        }
        if ((k < 16 ? !constantWindow(b.range,b.bytes)
                    : b.bytes && !validBufferView(b.range, b.bytes)) ||
            !visit(b.allocation, b.bytes, false))
            return false;
    }
    return true;
}
// Independent per-pass accounting. The UMD copy is never transmitted.
// A failed append must not charge either a shader ID or a resource.
constexpr U drawLimit = 12, binaryLimit = 8;
struct PassBudget {
    U count, ids[binaryLimit];
    bool use(U id) {
        for (U i = 0; i < count; ++i)
            if (ids[i] == id)
                return true;
        if (count == binaryLimit)
            return false;
        ids[count++] = id;
        return true;
    }
};
// UMD scratch is device-owned. A failed append preserves every previously
// recorded byte and handle, so the caller can flush at a draw boundary.
inline Added append(Builder &b, const Draw &src, Draw &tmp, PassBudget &budget) {
    auto &l = b.list;
    if (&src == &tmp || l.resources > limit)
        return Added::Invalid;
    if (l.operations && (l.magic != graphics || b.handles[0] != src.target))
        return Added::Flush;
    if (!l.operations) {
        l.magic = graphics;
        l.payload = {};
    }
    tmp = src;
    U n = l.resources;
    U next[limit]{};
    for (U i = 0; i < n; i++)
        next[i] = b.handles[i];
    bool full = false;
    if (!references(tmp, [&](U &id, U, bool dst) {
            if (!id || (!dst && id == src.target))
                return false;
            U i = 0;
            while (i < n && next[i] != id)
                i++;
            if (i == limit) {
                full = true;
                return false;
            }
            if (i == n) {
                next[i] = id;
                n++;
            }
            id = i + 1;
            return true;
        }))
        return full && l.operations ? Added::Flush : Added::Invalid;
    PassBudget candidate = l.operations ? budget : PassBudget{};
    if (l.operations >= drawLimit || !candidate.use(tmp.vs) || !candidate.use(tmp.ps))
        return Added::Flush;
    U old = l.payload.size;
    Codec out{l.payload, old, true};
    l.payload.size = sizeof(l.payload.data);
    if (!out.draw(tmp)) {
        l.payload.size = old;
        return l.operations ? Added::Flush : Added::Invalid;
    }
    l.payload.size = out.pos;
    budget = candidate;
    for (U i = l.resources; i < n; i++) {
        b.handles[i] = next[i];
        l.indices[i] = i;
    }
    l.resources = n;
    l.operations++;
    return Added::Ok;
}
inline bool packed(const List &l) {
    return l.magic == graphics && l.resources && l.resources <= limit && l.operations &&
           l.operations <= maxEdits && l.payload.size && l.payload.size <= sizeof(l.payload.data);
}
// Render validates the entire closed set against the actual KMD objects.
// Do not use the caller's declaration as a buffer length or texture pitch.
template <typename Emit>
bool walkDraws(List &l, const wd::Header *const *headers, Draw &tmp, Emit emit) {
    if (!packed(l))
        return false;
    Codec in{l.payload, 0, false};
    PassBudget budget{};
    if (l.operations > drawLimit)
        return false;
    U used = 0;
    for (U i = 0; i < l.operations; i++) {
        if (headers[0]->flags == wd::mipImage || headers[0]->format == 61 || wd::sampledColor(headers[0]->format) || !in.draw(tmp) ||
            !budget.use(tmp.vs) || !budget.use(tmp.ps) || tmp.width != headers[0]->w || tmp.height != headers[0]->h ||
            !references(tmp, [&](U &id, U bytes, bool dst) {
                if (!id || id > l.resources || (id == 1) != dst)
                    return false;
                used |= 1u << (id - 1);
                auto &h = *headers[id - 1];
                // NV12 can be a video overlay, never a single-plane RGBA
                // target or sampled image in this graphics command stream.
                return bytes ? h.flags == wd::bufferData && h.w == bytes
                             : h.flags != wd::bufferData && h.format != 103;
            }))
            return false;
        for (U n = 0; n < tmp.size; ++n) {
            const auto &b = tmp.bindings[n];
            if (b.binding % 160 < 32 || b.bytes || !b.allocation)
                continue;
            const auto &h = *headers[b.allocation - 1];
            if (!wd::sampleTag(h.format,b.range.format))return false;
            if (h.flags == wd::mipImage) {
                auto &v = b.range;
                if (!v.elements || v.first >= h.stride || v.elements > h.stride - v.first)
                    return false;
            } else if (b.range.first || b.range.elements)
                return false;
        }
        if (!emit())
            return false;
    }
    return in.pos == l.payload.size && used == (1u << l.resources) - 1;
}
inline bool validateDraws(List &l, const wd::Header *const *headers, Draw &tmp) {
    return walkDraws(l, headers, tmp, [] { return true; });
}
} // namespace zorn::desktop
