#pragma once
// One serialized owner per chain. IDs name backend-owned images, never addresses.
namespace zorn {
using U = unsigned;
using Fence = unsigned long long;
constexpr U slots = 3, scratch = slots, layer = slots + 1, images = slots + 2;
constexpr U maxEdits = 32, maxDamage = 16, maxOps = maxDamage + 2 * maxEdits;
struct Rect {
    U x, y, w, h;
};
enum class Kind : U { Fill, Over, Scroll, Copy, Snapshot };
constexpr U textureLimit = 4;
struct Edit {
    Kind kind;
    Rect to;
    U sx, sy, rgba;
    U source() const { return rgba; } // Over uses the color field as a texture index.
};
// In-place content updates are owned by a validated writer. Only opaque
// fills are supported. The scheduler orders these before sampling the image.
constexpr U maxPatches = 4;
struct Change {
    U source, count;
    Edit fills[maxPatches];
};
inline bool validated(const Change &u, U w, U h) {
    if (u.source >= textureLimit || !u.count || u.count > maxPatches)
        return false;
    for (U i = 0; i < u.count; i++) {
        const auto &e = u.fills[i];
        Rect r = e.to;
        if (e.kind != Kind::Fill || e.sx || e.sy || (e.rgba >> 24) != 255 || !r.w || !r.h ||
            r.w > w || r.h > h || r.x > w - r.w || r.y > h - r.h)
            return false;
    }
    return true;
}
struct Op {
    Kind kind;
    U dst, src;
    Rect to;
    U sx, sy, rgba;
};
struct Damage {
    Rect box[maxDamage];
    U n;
    void add(Rect);
};
struct Batch {
    Fence signal, after, waitReader;
    U dst, count, repairs;
    Op ops[maxOps];
    Damage changed;
};
struct Buffer {
    Fence version, lastReader;
    bool held;
    Damage missing;
};
struct Chain {
    U width, height, latest;
    Fence serial, issued, complete;
    Buffer storage[slots];
    bool preparing, poisoned, bound, detached;
    Batch pending;
};
// Backend records the sealed metadata in its own command slot before accept.
// init is for newly zeroed chains only. Do not reset a live or lost chain.
bool init(Chain &, U w, U h);
// Only a queue implementing read-before-write GPU dependencies may use Barrier.
// Display ownership and unfinished prior writers are never bypassed.
enum class PriorRead { Retire, Barrier };
const Batch *prepare(Chain &, U dst, const Edit *, U count, PriorRead = PriorRead::Retire);
bool accept(Chain &, Fence);
bool cancel(Chain &, Fence);
bool completed(Chain &, Fence);
bool release(Chain &, U dst, Fence);
bool drained(const Chain &);
void quarantine(Chain &);
} // namespace zorn
