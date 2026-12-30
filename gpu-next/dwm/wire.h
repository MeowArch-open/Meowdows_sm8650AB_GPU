#pragma once
#include "../frames.h"
// Private user/kernel ABI. The runtime translates each allocation-list
// element to a device-local open. No user addresses, pointers or PM4.
namespace zorn::desktop {
constexpr U api = 0x3247575a, graphics = 0x3347575a, limit = 16, transferLimit = 1 + textureLimit;
struct Payload {
    U size;
    unsigned char data[sizeof(Op) * maxEdits - sizeof(U)];
};
struct List {
    U magic, resources, operations;
    U indices[limit]; // First is the output, subsequent entries are read-only.
    union {
        Op ops[maxEdits];
        Payload payload;
    };
};
static_assert(sizeof(Op) == 40 && sizeof(List) == 1356);
// Byte offsets are independent of image geometry. Only a single bounded
// copy between distinct buffers or identical whole chains is allowed, never a user-supplied GPU VA.
constexpr U byteCopy = 0x3447575a;
inline bool validBytes(const List &l) {
    if (l.magic != byteCopy || l.resources != 2 || l.operations != 1)
        return false;
    auto &o = l.ops[0];
    const U max = 16u << 20;
    return o.kind == Kind::Copy && !o.dst && o.src == layer && !o.to.y && !o.sy &&
           !o.rgba && o.to.h == 1 && o.to.w && o.to.w <= max &&
           o.to.x <= max - o.to.w && o.sx <= max - o.to.w;
}
inline bool validList(const List &l, U w, U h) {
    if (l.magic != api || !l.operations || l.operations > maxEdits || !l.resources ||
        l.resources > transferLimit || !w || !h)
        return false;
    U used = 1;
    for (U i = 0; i < l.operations; i++) {
        auto &o = l.ops[i];
        auto r = o.to;
        if (o.dst || !r.w || !r.h || r.w > w || r.h > h || r.x > w - r.w || r.y > h - r.h ||
            o.sx > w - r.w || o.sy > h - r.h)
            return false;
        if (o.kind == Kind::Fill) {
            if (o.src || o.sx || o.sy)
                return false;
        } else {
            if ((o.kind != Kind::Over && o.kind != Kind::Copy) || o.src < layer ||
                o.src - layer >= l.resources - 1 || o.rgba)
                return false;
            used |= 1u << (1 + o.src - layer);
        }
    }
    return used == ((1u << l.resources) - 1);
}
inline bool initializes(const List &l, U w, U h) {
    const auto &first = l.ops[0];
    return (first.kind == Kind::Fill || first.kind == Kind::Copy) && first.to.w == w &&
           first.to.h == h;
}
// Resource flusher for the user driver. Refuse unsupported operations and
// split only BETWEEN draws. A repeat source reuses one allocation entry.
enum class Added { Ok, Flush, Invalid };
struct Builder {
    List list;
    U handles[limit];
    bool begin(U target) {
        if (!target || list.operations)
            return false;
        handles[0] = target;
        list.magic = api;
        list.resources = 1;
        list.indices[0] = 0;
        return true;
    }
    Added add(Kind kind, Rect dst, U source, U x, U y, U color) {
        if (list.magic != api || !list.resources || !dst.w || !dst.h)
            return Added::Invalid;
        if (list.operations == maxEdits)
            return Added::Flush;
        Op op{kind, 0, 0, dst, x, y, color};
        if (kind == Kind::Fill) {
            if (source || x || y)
                return Added::Invalid;
        } else {
            if ((kind != Kind::Copy && kind != Kind::Over) || !source || source == handles[0] ||
                color)
                return Added::Invalid;
            U i = 1;
            while (i < list.resources && handles[i] != source)
                i++;
            if (i == transferLimit)
                return Added::Flush;
            if (i == list.resources) {
                handles[i] = source;
                list.indices[i] = i;
                list.resources++;
            }
            op.src = layer + i - 1;
        }
        list.ops[list.operations++] = op;
        return Added::Ok;
    }
};
} // namespace zorn::desktop
