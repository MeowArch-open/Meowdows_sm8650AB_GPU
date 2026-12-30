#pragma once
#include "path.h"
#include "a750.h"
namespace zorn::desktop::adreno {
// One per ordered WDDM worker. Scratch and code references must be nonpaged
// and outlive the last completion. No application-visible allocation here.
struct DeviceEncoder {
    Scratch scratch;
    U batches, draws;
    const g267::Cut *cut;
};
U encode(void *, Fence, const Programs &, const List &, const Binding *, const wd::Header *const *,
         U, volatile U *, U);
} // namespace zorn::desktop::adreno
