// Only the passive consumer reads this fixed prefix of the ring. The producer
// has already expanded omissions and taken an independent pin for every slot.
// No edits to an armed transaction, no skipped updates to the same layer.
struct Prefix266 {
    U count, mask;
    bool gather;
};
static bool mergeable266(const LayerSet &a, const LayerSet &b, U seen) {
    if (a.plan.logical!=b.plan.logical || !seen || !b.delta || (seen & b.delta) || a.planes < 3 ||
        a.planes > g266::maxLayers || a.planes != b.planes ||
        a.frame.count != a.planes || b.frame.count != b.planes ||
        a.frame.desktop != b.frame.desktop)
        return false;
    U enabled = 0;
    for (U j = 0; j < a.planes; ++j) {
        auto &x = a.report[j];
        auto &y = b.report[j];
        const U z = x.LayerIndex;
        if (!x.Enabled || !y.Enabled || z >= g266::maxLayers || z != y.LayerIndex ||
            (j && a.report[j-1].LayerIndex >= z))
            return false;
        const U bit = 1u << z;
        enabled |= bit;
        if (b.delta & bit) continue;
        // Both reports are fully zero-initialized by the accumulator.
        // Check the actual visible state and generation, not just the PFN.
        if (!a.token[z] || a.token[z] != b.token[z]) return false;
        const auto *p = reinterpret_cast<const unsigned char *>(&x);
        const auto *q = reinterpret_cast<const unsigned char *>(&y);
        for (U k = 0; k < sizeof(x); ++k)
            if (p[k] != q[k]) return false;
    }
    return ((seen | b.delta) & ~enabled) == 0;
}

template<class Ring>
static Prefix266 prefix266(const Ring &ring, U head, U count, bool early) {
    const auto &first = ring[head % displayDepth].layers;
    Prefix266 group{1,first.delta,false};
    if (!first.delta || first.frame.count < 3 || first.planes != first.frame.count)
        return group;
    while (group.count < count) {
        auto &prev = ring[(head + group.count - 1) % displayDepth].layers;
        auto &next = ring[(head + group.count) % displayDepth].layers;
        if (!mergeable266(prev,next,group.mask)) return group;
        group.mask |= next.delta;
        ++group.count;
    }
    // During the early part of a *known* refresh, give independent requests
    // a short common submission window. No sleep or retry loop in this code.
    if (early && count < displayDepth) {
        U missing = 0;
        for (U i = 0; i < first.frame.count; ++i)
            if (i != first.frame.desktop) missing |= 1u << first.z[i];
        group.gather = (missing & group.mask) && (missing & ~group.mask);
    }
    return group;
}

// The last snapshot owns the complete pin set, including every retained
// layer. Earlier snapshot pins are redundant once the prefix is validated.
template<class Ring>
static void releasePrefix266(const Ring &ring, U head, U count) {
    for (U i = 1; i < count; ++i) {
        auto &old = ring[(head+i-1) % displayDepth];
        old.layers.releaseOverlays();
        releaseScan(*old.primary);
    }
}
