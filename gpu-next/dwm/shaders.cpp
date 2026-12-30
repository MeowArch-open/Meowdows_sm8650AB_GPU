#include "path.h"
#include "a750.h"
namespace zorn::desktop {
namespace {
constexpr Fence client = 1ull << 30;
Fence read(ShaderSlot &s) {
    return Fence(InterlockedCompareExchange64(&s.state, 0, 0));
}
// A bucket only narrows the search. Both the namespace and the full id
// must match. Publication and collection hold the adapter lock.
U bucket(Fence ns, U id) { return (U(ns) * 97u + id) & 255u; }
ShaderSlot *lookup(Scheduler &s, Fence ns, U id) {
    if (!ns || !id)
        return nullptr;
    for (U link = s.buckets[bucket(ns, id)]; link; link = s.shaders[link - 1].next) {
        auto &e = s.shaders[link - 1];
        if (e.code && e.owner == ns && e.module.id == id)
            return &e;
    }
    return nullptr;
}
bool reference(Scheduler &s, Metadata &m, U id, Stage stage, const Draw &draw, U &pos) {
    auto slot = lookup(s, m.namespaceId, id);
    if (!slot || slot->closing || slot->stage != stage || !consumes(draw, slot->module.used, stage, pos))
        return false;
    // An incompatible blend/PS pair must be rejected during Render,
    // before a job or a hardware fence exists. Only inspect trusted code.
    if (stage == Stage::Pixel && dualSource(draw.blend)) {
        auto p = static_cast<const adreno::Program *>(slot->code);
        if (!s.catalog || !p || !p->binary || !adreno::secondExport(p->binary->state))
            return false;
    }
    Fence state = read(*slot);
    if (!(state & client))
        return false;
    U token = U(state >> 32);
    for (U i = 0; i < m.modules; i++)
        if (m.keys[i] == token)
            return true;
    if (m.modules == moduleLimit)
        return false;
    m.keys[m.modules++] = token;
    return true;
}
void unpin(Scheduler &s, const Metadata &m, U count) {
    while (count)
        InterlockedDecrement64(&s.shaders[m.keys[--count] & shaderMask].state);
}
} // namespace
// The backend lends immutable trusted code until collectShader returns it.
// Management, resolution and collection require the adapter lock. Never
// register a pointer or shader machine code received through a user DDI.
bool publishShader(Scheduler &s, Context &c, Stage stage, const Module &m, const void *code) {
    if (!code || !c.device || !c.namespaceId || c.system || !m.id || m.id <= c.lastModule ||
        U(stage) > 1)
        return false;
    for (U i = 0; i < shaderCount; i++) {
        auto &slot = s.shaders[i];
        if (slot.code)
            continue;
        // Leave the previous generation in a collected slot. Quarantine
        // that slot on exhaustion rather than wrapping or disabling all ids.
        const U generation = U(read(slot) >> 32) >> shaderBits;
        if (generation == (~0u >> shaderBits))
            continue;
        const U token = ((generation + 1) << shaderBits) | i;
        auto &head = s.buckets[bucket(c.namespaceId, m.id)];
        slot.next = head;
        head = static_cast<unsigned short>(i + 1);
        if (++s.liveShaders > s.peakShaders)
            s.peakShaders = s.liveShaders;
        slot.owner = c.namespaceId;
        slot.stage = stage;
        slot.module = m;
        slot.code = code;
        slot.lastRead=0;
        slot.closing=false;
        c.lastModule = m.id;
        InterlockedExchange64(&slot.state, LONG64((Fence(token) << 32) | client));
        return true;
    }
    ++s.slotMisses;
    return false;
}
bool releaseShader(Scheduler &s, Fence ns, U id) {
    auto slot = lookup(s, ns, id);
    if (!slot)
        return false;
    return (InterlockedAnd64(&slot->state, ~LONG64(client)) & client) != 0;
}
const void *collectShader(Scheduler &s, Fence ns, U id) {
    auto slot = lookup(s, ns, id);
    if (!slot || U(read(*slot)))
        return nullptr;
    auto link = &s.buckets[bucket(ns, id)];
    while (*link && &s.shaders[*link - 1] != slot)
        link = &s.shaders[*link - 1].next;
    if (!*link || !s.liveShaders)
        return nullptr;
    *link = slot->next;
    slot->next = 0;
    --s.liveShaders;
    auto code = slot->code;
    slot->code = nullptr;
    return code;
}
bool resolveShaders(Scheduler &s, Metadata &m) {
    if (!packed(m.command))
        return false;
    Codec in{m.command.payload, 0, false};
    auto &d = s.scratch;
    m.modules = 0;
    for (U i = 0; i < m.command.operations; i++) {
        U pos = 0;
        if (!in.draw(d) || !reference(s, m, d.vs, Stage::Vertex, d, pos) ||
            !reference(s, m, d.ps, Stage::Pixel, d, pos) || pos != d.size)
            return false;
    }
    return m.modules && in.pos == m.command.payload.size;
}
// SubmitCommand: a stale render cannot borrow a recycled slot. The token,
// client ownership bit and in-flight count change as one 64-bit value.
bool retainShaders(Scheduler &s, const Metadata &m) {
    if (m.modules > moduleLimit || (m.command.magic == graphics) != bool(m.modules))
        return false;
    for (U i = 0; i < m.modules; i++) {
        U key = m.keys[i];
        auto &slot = s.shaders[key & shaderMask];
        bool ok = false;
        for (U tries = 0; tries <= capacity; tries++) {
            Fence old = read(slot);
            if (U(old >> 32) != key || !(old & client) || (old & (client - 1)) >= capacity)
                break;
            if (Fence(InterlockedCompareExchange64(&slot.state, LONG64(old + 1), LONG64(old))) ==
                old) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            unpin(s, m, i);
            return false;
        }
    }
    return true;
}
void retireShaders(Scheduler &s, const Metadata &m) {
    unpin(s, m, m.modules);
}
bool heldShaders(Scheduler &s, const Metadata &m, Programs &p) {
    if (!m.modules || m.modules > moduleLimit)
        return false;
    p.count = m.modules;
    for (U i = 0; i < m.modules; i++) {
        auto &slot = s.shaders[m.keys[i] & shaderMask];
        Fence state = read(slot);
        if (U(state >> 32) != m.keys[i] || !(state & (client - 1)) || slot.owner != m.namespaceId ||
            !slot.code)
            return false;
        p.objects[i] = &slot;
    }
    return true;
}
} // namespace zorn::desktop
