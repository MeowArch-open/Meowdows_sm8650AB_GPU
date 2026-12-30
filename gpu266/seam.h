#pragma once
// Single physical panel, two 720-pixel mixers. No application hints reach
// the driver. Classify each routed pipe after the hardware latch instead.
namespace zorn::g266 {
constexpr unsigned across(unsigned x, unsigned w) {
    return x < 720 && w > 720-x;
}
constexpr unsigned narrowX(unsigned index, bool side) {
    return side ? ((index&1) ? 40u : 760u) : 400u;
}
}
