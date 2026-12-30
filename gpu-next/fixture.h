#pragma once
#include "frames.h"
// Private test interchange between the QEMU WDK callback replay and the
// offline Turnip recorder. No pointers, command streams, or pixel data.
namespace zorn {
struct Fixture {
    U w, h, pitch, base[images];
    Edit edits[3];
};
static_assert(sizeof(Fixture) == 128);
} // namespace zorn
