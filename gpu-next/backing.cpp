#include "aperture.h"
namespace zorn {
static constexpr U page = 4096, aperture = segmentPages;
bool describe(Allocation &a, Fence &next, U w, U h, U pitch, U dxgi) {
    if (a.id || next == ~Fence(0) || !w || !h || w > 8192 || h > 8192 || dxgi != 87 ||
        pitch != 4 * w || h > 64u * 1024 * 1024 / pitch)
        return false;
    U bytes = pitch * h;
    a = {w, h, bytes, (bytes + page - 1) / page, ++next, 0, 0, false, false};
    return true;
}
bool validRange(const Allocation &a, const MapRange &r) {
    // Full object only. The first segment offset and the MDL's first PFN
    // are different coordinates. Validate the rounded final page as well.
    if (!a.id || !a.pages || a.leased || (a.epoch & 1) || a.epoch >= ~Fence(0) - 1 ||
        r.segment != 1 || r.byteOffset || r.flags > 1 || r.count != a.pages ||
        r.first >= aperture || r.count > aperture - r.first)
        return false;
    Fence mdlPages = r.mdlBytes / page;
    return r.mdlOffset <= mdlPages && r.count <= mdlPages - r.mdlOffset;
}
bool mapped(Allocation &a, const MapRange &r) {
    if (!validRange(a, r))
        return false;
    a.ready = 0;
    a.timeline = nullptr;
    a.first = U(r.first);
    a.coherent = bool(r.flags);
    a.epoch++;
    return true;
}
bool unmapped(Allocation &a, U segment, Fence first, Fence pages) {
    if (!a.id || !a.pages || a.leased || !(a.epoch & 1) || a.epoch == ~Fence(0) || segment != 1 ||
        a.first != first || a.pages != pages)
        return false;
    a.epoch++;
    a.ready = 0;
    a.timeline = nullptr;
    a.coherent = false;
    a.first = 0;
    return true;
}
View openView(Allocation &a, const void *device, bool readOnly) {
    return {&a, device, a.id, a.epoch, readOnly};
}
bool bind(Bound &b, Chain &c, const void *device, const View (&views)[images]) {
    // Start a fresh chain only. Rotating with different backing requires
    // fresh content history. No partial leases on a failed validation.
    if (!device || b.chain || c.bound || c.detached || !c.width || c.issued || !drained(c))
        return false;
    for (U i = 0; i < images; i++) {
        auto v = views[i];
        auto a = v.allocation;
        if (!a || v.device != device || !v.id || v.id != a->id || v.epoch != a->epoch ||
            !(v.epoch & 1) || a->leased || a->w != c.width || a->h != c.height ||
            (v.readOnly && i != layer))
            return false;
        for (U j = 0; j < i; j++) {
            auto prev = views[j].allocation;
            if (prev->id == a->id ||
                (prev->first < a->first + a->pages && a->first < prev->first + prev->pages))
                return false;
        }
    }
    for (U i = 0; i < images; i++) {
        b.storage[i] = views[i].allocation;
        b.storage[i]->leased = true;
    }
    c.bound = true;
    b.chain = &c;
    return true;
}
bool unbind(Bound &b) {
    if (!b.chain || !drained(*b.chain))
        return false;
    for (auto &a : b.storage) {
        a->leased = false;
        a = nullptr;
    }
    b.chain->bound = false;
    b.chain->detached = true;
    b.chain = nullptr;
    return true;
}
} // namespace zorn
