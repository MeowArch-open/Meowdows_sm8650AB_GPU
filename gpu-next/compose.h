#pragma once
#include "frames.h"
#include "layout.h"

namespace zorn::compose {
constexpr U background = 0xff21170f;
inline bool valid(const Layout176 &layout, U sequence, U w, U h) {
    if (!w || !h || w > 8192 || h > 8192 || !sequence || layout.sequence != sequence ||
        layout.count > layerLimit)
        return false;
    for (U i = 0; i < layout.count; i++) {
        const auto &s = layout.surfaces[i];
        if (!s.width || !s.height || s.width > w || s.height > h || s.sx > w - s.width ||
            s.sy > h - s.height || s.x < -int(w) || s.x > int(w) || s.y < -int(h) || s.y > int(h))
            return false;
    }
    return true;
}
inline bool same(const Surface176 &a, const Surface176 &b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height && a.sx == b.sx &&
           a.sy == b.sy;
}
inline bool intersect(Rect bounds, const Surface176 &s, Rect &r) {
    int x = int(bounds.x), y = int(bounds.y), right = int(bounds.x + bounds.w),
        bottom = int(bounds.y + bounds.h);
    if (s.x > x)
        x = s.x;
    if (s.y > y)
        y = s.y;
    if (s.x + int(s.width) < right)
        right = s.x + int(s.width);
    if (s.y + int(s.height) < bottom)
        bottom = s.y + int(s.height);
    if (x >= right || y >= bottom)
        return false;
    r = {U(x), U(y), U(right - x), U(bottom - y)};
    return true;
}
// Recompose each damaged rectangle from the background up. A second visit to
// overlapping damage starts from a clear, so translucent layers are applied
// once.
inline U build(U w, U h, const Layout176 *before, const Layout176 &now, Edit (&edits)[maxEdits],
               const U *sources = nullptr, const U *previous = nullptr,
               const Change *update = nullptr) {
    if (update && (!sources || !validated(*update, w, h)))
        return 0;
    if ((before && (!valid(*before, before->sequence, w, h) || before->sequence == ~0u)) ||
        !valid(now, before ? before->sequence + 1 : 1, w, h))
        return 0;
    if (before && bool(sources) != bool(previous))
        return 0;
    if (sources)
        for (U i = 0; i < now.count; i++)
            if (sources[i] >= textureLimit)
                return 0;
    Rect screen{0, 0, w, h};
    Damage damage{};
    if (!before)
        damage.add(screen);
    else {
        for (U k = 0; k < now.count || k < before->count; k++) {
            if (k < now.count && k < before->count && (!sources || sources[k] == previous[k]) &&
                same(now.surfaces[k], before->surfaces[k])) {
                // A stationary layer can still have a new content version.
                // Clip damage in source space before translating to the screen.
                if (update && update->source == sources[k]) {
                    const auto &s = now.surfaces[k];
                    for (U j = 0; j < update->count; j++) {
                        Rect m = update->fills[j].to;
                        Surface176 area = {
                            s.x + int(m.x) - int(s.sx), s.y + int(m.y) - int(s.sy), 0, 0, m.w, m.h};
                        Rect clip{}, dirty{};
                        if (intersect(screen, s, clip) && intersect(clip, area, dirty))
                            damage.add(dirty);
                    }
                }
                continue;
            }
            Rect r;
            if (k < before->count && intersect(screen, before->surfaces[k], r))
                damage.add(r);
            if (k < now.count && intersect(screen, now.surfaces[k], r))
                damage.add(r);
        }
    }
    // With no visible changes the caller may retain its existing front.
    if (!damage.n)
        return 0;
    // Bound command storage. Coalesce the cheapest pair first, never discard
    // pixels.
    while (damage.n * (1 + now.count) > maxEdits - 1) {
        U best = ~0u, ai = 0, bi = 0;
        Rect merged{};
        for (U a = 0; a < damage.n; a++)
            for (U b = a + 1; b < damage.n; b++) {
                Rect x = damage.box[a], y = damage.box[b];
                U l = x.x < y.x ? x.x : y.x, t = x.y < y.y ? x.y : y.y;
                U r = x.x + x.w > y.x + y.w ? x.x + x.w : y.x + y.w,
                  d = x.y + x.h > y.y + y.h ? x.y + x.h : y.y + y.h;
                U score = (r - l) * (d - t) + w * h * 2 - x.w * x.h - y.w * y.h;
                if (score < best) {
                    best = score;
                    ai = a;
                    bi = b;
                    merged = {l, t, r - l, d - t};
                }
            }
        damage.box[ai] = merged;
        damage.box[bi] = damage.box[--damage.n];
    }
    U n = 0;
    for (U i = 0; i < damage.n; i++) {
        Rect r = damage.box[i];
        edits[n++] = {Kind::Fill, r, 0, 0, background};
        for (U k = 0; k < now.count; k++) {
            Rect clip;
            const auto &s = now.surfaces[k];
            if (intersect(r, s, clip))
                edits[n++] = {Kind::Over, clip, s.sx + U(int(clip.x) - s.x),
                              s.sy + U(int(clip.y) - s.y), sources ? sources[k] : 0};
        }
    }
    return n;
}
} // namespace zorn::compose
