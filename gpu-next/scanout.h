#pragma once
#include "frames.h"
namespace zorn::scanout {
// A release belongs to the frame that was replaced, never to the new
// scanout. The caller owns the display for the entire session.
struct Frame {
    U index;
    Fence signal;
};
constexpr Frame original = {slots, 0};
template <class Device> U run(Device &d, U buffers, U count) {
    if (buffers < 2 || buffers > slots || !count)
        return 401;
    Frame front = original;
    Frame submitted[slots] = {};
    U result = 0;
    U issued = 0;
    Fence last = 0;
    auto produce = [&]() {
        U index = issued % buffers;
        if (index == front.index || submitted[index].signal)
            return false;
        Frame next = {index, 0};
        if (!d.render(issued, next) || next.index != index || next.signal <= last)
            return false;
        submitted[index] = next;
        last = next.signal;
        ++issued;
        return true;
    };
    for (U i = 0; i < count; i++) {
        if (issued == i && !produce()) {
            result = 402;
            break;
        }
        Frame f = submitted[i % buffers];
        if (!f.signal || !d.complete(f)) {
            result = 403;
            break;
        }
        if (!d.begin(front, f)) {
            result = 404;
            break;
        }
        // Render into a third free buffer while the DPU latches the new
        // address. With two buffers wait for the previous scanout to retire.
        if (issued < count && (issued % buffers) != front.index && !produce())
            result = 405;
        if (!d.latch(f)) {
            result = 406;
            break;
        }
        Frame previous = front;
        front = f;
        submitted[f.index] = {};
        if (previous.signal && !d.release(previous)) {
            result = 407;
            break;
        }
        if (result)
            break;
    }
    // Once a flush was issued even a failed latch can have changed the
    // address on the wire. Restore via the device's last programmed address.
    if (!d.restore())
        return 408;
    if (!result && front.signal && !d.release(front))
        return 409;
    return result;
}
} // namespace zorn::scanout
