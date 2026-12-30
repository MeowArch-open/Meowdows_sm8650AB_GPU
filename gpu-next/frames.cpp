#include "frames.h"

namespace zorn {
static U low(U a, U b) {
    return a < b ? a : b;
}
static U high(U a, U b) {
    return a > b ? a : b;
}
static Rect bounds(Rect a, Rect b) {
    U x = low(a.x, b.x), y = low(a.y, b.y);
    return {x, y, high(a.x + a.w, b.x + b.w) - x, high(a.y + a.h, b.y + b.h) - y};
}
static bool inside(const Chain &c, Rect a) {
    return a.w && a.h && a.x < c.width && a.y < c.height && a.w <= c.width - a.x &&
           a.h <= c.height - a.y;
}
// All repairs refer to the same latest image before any new edits. May copy
// extra pixels in a merged box. Never discard damage when the list fills.
void Damage::add(Rect a) {
    for (U i = 0; i < n;) {
        Rect b = box[i], q = bounds(a, b);
        if (q.w * q.h <= a.w * a.h + b.w * b.h) {
            a = q;
            box[i] = box[--n];
            i = 0;
        } else
            ++i;
    }
    if (n == maxDamage) {
        U best = 0, cost = ~0u;
        for (U i = 0; i < n; i++) {
            Rect q = bounds(a, box[i]);
            U extra = q.w * q.h - box[i].w * box[i].h;
            if (extra < cost) {
                best = i;
                cost = extra;
            }
        }
        box[best] = bounds(a, box[best]);
    } else
        box[n++] = a;
}
bool init(Chain &c, U w, U h) {
    if (c.width || !w || !h || w > 8192 || h > 8192 || w * h > 8192 * 2048)
        return false;
    c.width = w;
    c.height = h;
    c.latest = slots;
    c.serial = c.issued = c.complete = 0;
    c.bound = c.poisoned = c.preparing = false;
    for (auto &b : c.storage) {
        b.version = b.lastReader = 0;
        b.held = false;
        b.missing.n = 1;
        b.missing.box[0] = {0, 0, w, h};
    }
    return true;
}
const Batch *prepare(Chain &c, U dst, const Edit *edits, U count, PriorRead prior) {
    if (c.poisoned || c.detached || c.preparing || !c.width || dst >= slots || !edits || !count ||
        count > maxEdits || c.serial == ~Fence(0))
        return nullptr;
    auto &out = c.storage[dst];
    if (out.held || out.version > c.complete)
        return nullptr;
    Fence wait = out.lastReader > c.complete ? out.lastReader : 0;
    if (wait && (prior != PriorRead::Barrier || wait > c.issued))
        return nullptr;
    auto a = edits[0];
    bool replace =
        a.kind == Kind::Fill && !a.to.x && !a.to.y && a.to.w == c.width && a.to.h == c.height;
    if (c.latest == slots && !replace)
        return nullptr;
    auto &p = c.pending;
    p.waitReader = wait;
    p.after = c.issued;
    p.dst = dst;
    p.count = 0;
    p.changed.n = 0;
    if (!replace && dst != c.latest) {
        for (U i = 0; i < out.missing.n; i++) {
            auto r = out.missing.box[i];
            p.ops[p.count++] = {Kind::Copy, dst, c.latest, r, r.x, r.y, 0};
        }
    }
    p.repairs = p.count;
    for (U i = 0; i < count; i++) {
        const auto e = edits[i];
        const Rect r = e.to;
        if (!inside(c, r))
            return nullptr;
        // Diagnostic only. Save the completed output to an exclusively
        // bound scratch image. Nothing may reuse it until this fence retires.
        if (e.kind == Kind::Snapshot) {
            if (!i || i + 1 != count || r.x || r.y || r.w != c.width || r.h != c.height || e.sx ||
                e.sy || e.rgba)
                return nullptr;
            p.ops[p.count++] = {Kind::Copy, scratch, dst, r, 0, 0, 0};
            continue;
        }
        p.changed.add(r);
        switch (e.kind) {
        case Kind::Fill:
            p.ops[p.count++] = {Kind::Fill, dst, dst, r, 0, 0, e.rgba};
            break;
        case Kind::Over:
            if (e.source() >= textureLimit || !inside(c, {e.sx, e.sy, r.w, r.h}))
                return nullptr;
            p.ops[p.count++] = {Kind::Over, dst, layer + e.source(), r, e.sx, e.sy, 0};
            break;
        case Kind::Scroll:
            if (!inside(c, {e.sx, e.sy, r.w, r.h}))
                return nullptr;
            p.ops[p.count++] = {Kind::Copy, scratch, dst, {0, 0, r.w, r.h}, e.sx, e.sy, 0};
            p.ops[p.count++] = {Kind::Copy, dst, scratch, r, 0, 0, 0};
            break;
        default:
            return nullptr;
        }
    }
    p.signal = ++c.serial;
    c.preparing = true;
    return &p;
}
bool accept(Chain &c, Fence f) {
    auto &p = c.pending;
    if (c.poisoned || !c.preparing || p.signal != f)
        return false;
    if (p.repairs)
        c.storage[c.latest].lastReader = f;
    for (U i = 0; i < slots; i++) {
        auto &b = c.storage[i];
        if (i == p.dst) {
            b.version = f;
            b.held = true;
            b.missing.n = 0;
        } else
            for (U j = 0; j < p.changed.n; j++)
                b.missing.add(p.changed.box[j]);
    }
    c.latest = p.dst;
    c.issued = f;
    c.preparing = false;
    return true;
}
bool cancel(Chain &c, Fence f) {
    if (c.poisoned || !c.preparing || c.pending.signal != f)
        return false;
    c.preparing = false;
    return true;
}
bool completed(Chain &c, Fence f) {
    if (c.poisoned || !f || f < c.complete || f > c.issued)
        return false;
    if (f == c.complete)
        return true;
    for (auto &b : c.storage)
        if (b.version == f) {
            c.complete = f;
            return true;
        }
    return false;
}
bool release(Chain &c, U dst, Fence f) {
    if (c.poisoned || !f || dst >= slots || f > c.complete)
        return false;
    auto &b = c.storage[dst];
    if (!b.held || b.version != f)
        return false;
    b.held = false;
    return true;
}
bool drained(const Chain &c) {
    if (c.poisoned || c.preparing || c.complete != c.issued)
        return false;
    for (auto &b : c.storage)
        if (b.held)
            return false;
    return true;
}
void quarantine(Chain &c) {
    c.poisoned = true;
}
} // namespace zorn
