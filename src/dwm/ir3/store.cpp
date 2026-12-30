#include "store.h"
namespace zorn::desktop::broker {
namespace {
template <class T> bool same(const T *a, const T *b, U n) {
    auto l = reinterpret_cast<const unsigned char *>(a),
         r = reinterpret_cast<const unsigned char *>(b);
    for (U i = 0; i < sizeof(T) * n; i++)
        if (l[i] != r[i])
            return false;
    return true;
}
} // namespace
Entry *Catalog::find(Fence ticket) {
    if (ticket)
        for(U i=0;i<capacity();++i){
            auto &e=at(i);
            if (e.ticket == ticket && e.phase != Phase::Empty)
                return &e;
        }
    return nullptr;
}
Entry *Catalog::request(const Source &s, const U *words, void *owner,
                        bool (*pinned)(void *, const adreno::Program *)) {
    if(s.words>requestWords){++large;return nullptr;}
    if(!pinned || !validSource(s,words) || sequence==~Fence(0)){
        ++invalid;
        return nullptr;
    }
    U key = U(s.stage) + s.words;
    for (U i = 0; i < s.words; i++)
        key = (key ^ words[i]) * 16777619u;
    Entry *victim = nullptr;
    requests++;
    // Do not query every live shader while servicing an exact cache hit.
    for(U i=0;i<capacity();++i){
        auto &e=at(i);
        if (e.key == key && e.phase != Phase::Empty && same(&e.source, &s, 1) &&
            same(e.tokens, words, s.words)) {
            e.stamp = ++clock;
            e.waiters++;
            hits++;
            return &e;
        }
        if (!e.waiters && e.phase==Phase::Empty)victim=&e;
    }
    // Preserve the base working set limit unless every old entry is held.
    if(!victim){
        for(U i=0;i<capacity();++i){
            auto &e=at(i);
            if(!e.waiters && (!victim || e.stamp<victim->stamp) && !pinned(owner,&e.program))
                victim=&e;
        }
        if(victim)++evictions;
        else if(activated<reserved){
            victim=&spare[activated++]->items[0];
        }else{
            ++exhausted;
            return nullptr;
        }
    }
    ++pending;
    auto &e = *victim;
    e.key = key;
    e.stamp = ++clock;
    e.ticket = ++sequence;
    e.waiters = 1;
    e.source = s;
    __builtin_memcpy(e.tokens, words, s.words * 4);
    e.program = {};
    e.rejection = 0;
    e.phase = Phase::Queued;
    return &e;
}
bool Catalog::fetch(Work &r) {
    if (!correct(r.protocol) || r.ticket)
        return false;
    Entry *oldest = nullptr;
    for(U i=0;i<capacity();++i){
        auto &e=at(i);
        if (e.phase == Phase::Queued && (!oldest || e.ticket < oldest->ticket))
            oldest = &e;
    }
    if (oldest) {
        r.ticket = oldest->ticket;
        r.source = oldest->source;
        __builtin_memset(r.tokens + r.source.words, 0, 4 * (requestWords - r.source.words));
        __builtin_memcpy(r.tokens, oldest->tokens, 4 * r.source.words);
        oldest->phase = Phase::Compiling;
    }
    return true;
}
// Called by the serialized broker, once per failed compilation (not on
// cache hits). The passive snapshot worker reads only the committed prefix.
void Catalog::remember(const Entry &e) {
    auto &s = e.source;
    U n = __atomic_load_n(&sampleCount, __ATOMIC_RELAXED);
    if (n >= 4 || s.words > 128)
        return;
    for (U i = 0; i < n; ++i)
        if (samples[i].key == e.key && same(&samples[i].source, &s, 1) &&
            same(samples[i].tokens, e.tokens, s.words))
            return;
    auto &dst = samples[n];
    dst = {};
    dst.key = e.key;
    dst.source.stage = s.stage;
    dst.source.words = s.words;
    dst.source.inputs.count = s.inputs.count;
    dst.source.outputs.count = s.outputs.count;
    __builtin_memcpy(dst.source.inputs.entries, s.inputs.entries, s.inputs.count * sizeof(Parameter));
    __builtin_memcpy(dst.source.outputs.entries, s.outputs.entries, s.outputs.count * sizeof(Parameter));
    __builtin_memcpy(dst.tokens, e.tokens, s.words * sizeof(U));
    __atomic_store_n(&sampleCount, n + 1, __ATOMIC_RELEASE);
}
bool Catalog::deliver(const Answer &r) {
    if (!correct(r.protocol) || r.reserved || r.success > 1)
        return false;
    auto e = find(r.ticket);
    if (!e || e->phase != Phase::Compiling)
        return false;
    --pending;
    e->rejection = r.success ? 2u : 1u;
    e->phase = Phase::Rejected;
    auto &h = r.stage.info;
    if (r.success && h.bytes && h.bytes <= sizeof(e->code) && !(h.bytes % 128)) {
        e->binary = {r.stage.state, h};
        e->program = {&e->binary, e->code, h.bytes};
        if (adreno::valid(e->program, e->source.stage)) {
            __builtin_memcpy(e->code, r.stage.code, h.bytes);
            e->rejection = 0;
            e->phase = Phase::Ready;
            consumed++;
            return true;
        }
    }
    if (!r.success)
        remember(*e);
    rejected++;
    return true;
}
void Catalog::release(Entry &e) {
    if (!e.waiters)
        return;
    if (!--e.waiters && (e.phase == Phase::Queued || e.phase == Phase::Compiling)) {
        ++abandoned;
        --pending;
        e.phase = Phase::Empty;
    }
}
} // namespace zorn::desktop::broker
