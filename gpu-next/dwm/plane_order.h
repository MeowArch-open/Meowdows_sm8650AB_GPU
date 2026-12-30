#pragma once
namespace zorn::desktop {
// LayerIndex is Windows Z order, with 0 on top. VIG0/1 always fetch
// the full native surface. DMA0 can be on either side of that surface.
// Validate the selected surface separately (size, pitch, clip and format).
template <class Plane>
unsigned desktopPlane(const Plane *planes, unsigned count, unsigned enabled) {
    if (enabled != 3)
        return enabled >> 1;
    for (unsigned i = 0; i < count; ++i) {
        if (planes[i].LayerIndex != 1)
            continue;
        const auto &c = planes[i].PlaneAttributes.ClipRect;
        return !c.left && !c.top && c.right == 1440 && c.bottom == 3200 ? 1 : 0;
    }
    return 1;
}
}
