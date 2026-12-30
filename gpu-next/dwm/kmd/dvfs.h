#pragma once

// One owner (the passive worker), one outstanding GMU request. Only use
// entries installed by gpu123/board.py at cold boot. Never program a PLL.
namespace zorn::desktop::mini {
namespace power {
// gpu209/opp.py. Index 0 here corresponds to HFI PERF[1].
constexpr U mhz[] = {231,310,366,422,500,578,629,680,720,770,834,903};
constexpr U bw[] = {1,1,3,5,5,5,6,7,7,7,8,9};
constexpr U peak[] = {0,2136718,3000000,6074218,6671875,8171875,
                      10687500,12449218,14398437,16500000};
constexpr U top = 11;
constexpr U vote(U i) {
    return U((Fence(peak[bw[i]] / 4) * 65534 / peak[9]) << 16) | 0x100 | bw[i];
}
// Read-only TSENS v2, GPUSS-0..7 on controller 2, hardware IDs 1..8.
// K80 qcom_tsens.ko get_temp_tsens_valid polls the per-sensor VALID
// field for up to 20 ms. Do not gate v2 samples on the global TRDY bit.
// Spread retries across worker wakes. Only a complete, fresh set can cool
// the governor. Hot channels constrain it even before the set is complete.
struct Thermal {
    U current, maximum, invalid, cap;
    U mask, high, first, last, attempts, recovered, missed, rounds;
    Fence retry, expires;
    void finish(bool complete) {
        last = mask;
        ++rounds;
        retry = expires = 0;
        current = complete ? high : 0;
        if (!complete) {
            if (invalid < 4095)
                ++invalid;
            missed |= 255 ^ mask;
            if (cap > 3)
                cap = 3;
            return;
        }
        recovered += first != 255;
        if (high >= 900 || (cap == 0 && high >= 850))
            cap = 0;
        else if (high >= 850 || (cap <= 3 && high >= 800))
            cap = 3;
        else if (high >= 800 || (cap <= 6 && high >= 750))
            cap = 6;
        else
            cap = top;
    }
    template<class Read> void observe(Fence now, Read read) {
        if (retry && now >= expires) {
            finish(false);
            return;
        }
        if (retry && now < retry)
            return;
        if (!retry) {
            mask = high = 0;
            expires = now + 200000;
        }
        ++attempts;
        for (U i = 0; i < 8; ++i) {
            if (mask & (1u << i))
                continue;
            U word = read(i), v = word & 4095;
            if (!(word & (1u << 21)) || !v || v > 1500)
                continue;
            mask |= 1u << i;
            if (v > high)
                high = v;
        }
        if (!retry)
            first = mask;
        if (high > maximum)
            maximum = high;
        if (high >= 900)
            cap = 0;
        else if (high >= 850 && cap > 3)
            cap = 3;
        else if (high >= 800 && cap > 6)
            cap = 6;
        if (mask == 255)
            finish(true);
        else
            retry = now + 10000;
    }
};
constexpr U command = 30, words = 4;
enum Fault : U { Ok, Map, Ownership, Layout, Foreign, Response, Timeout, Handoff };
// Extra linear RGBA scan traffic, KB/s, on top of the firmware VIG pair.
// This is a bounded proxy on the existing GMU path, not an MDSS bus vote.
// Keep each verified perf/BW pair intact. Never override thermal limits.
constexpr U displayFloor(U extent, U hz, U cap, bool stable) {
    if (!extent || !hz || !cap || stable)
        return 0;
    // At 1:1 the extra pipe reads one row on each covered panel line.
    // Spreading those bytes across all 3200 lines underestimates demand
    // while the beam is inside the window. Bound this proxy at OPP 3.
    Fence bytes = Fence(3200) * (extent & 65535) * 4 * hz;
    // Average bandwidth requested by vote() is one quarter of peak.
    U i=0;
    while (i<3 && i<cap && Fence(peak[bw[i]] / 4) * 1000 < bytes)
        ++i;
    return i;
}
struct Policy {
    Fence time, xo, busy, hold;
    // Uses the padding at the end of the original 48-byte policy.
    U batches, flips, desired, lightTicks;
    void sample(Fence now, Fence ticks, Fence active, U jobs, U frames, bool stable,
                U queued = 0) {
        Fence delta = now - time, dx = ticks - xo, db = active - busy;
        U work = jobs - batches, views = frames - flips;
        bool valid = time && delta >= 200000 && delta <= 5000000 &&
                     dx >= delta * 18 / 10 && dx <= delta * 2 && db <= dx &&
                     work <= 100000 && views <= 200;
        time = now;
        xo = ticks;
        busy = active;
        batches = jobs;
        flips = frames;
        if (!valid || stable) {
            hold = desired = lightTicks = 0;
            return;
        }
        // Pick a frequency from two independent load signals. For an
        // interactive burst a queue can be CPU-limited even at low GX busy.
        // No hysteresis on thermal reduction, idle or stable-power requests.
        constexpr U busyPct[] = {0,2,4,6,9,12,16,20,25,32,40,50};
        constexpr U movingRate[] = {0,80,140,220,300,400,500,600,700,820,970,1100};
        bool moving = views && Fence(views) * 10000000 >= delta * 10;
        U need = 0;
        for (U i = 1; i <= top; ++i)
            if (db * 100 >= dx * busyPct[i] ||
                (moving && Fence(work) * 10000000 >= delta * movingRate[i]))
                need = i;
        // A burst of small batches can request 903 MHz indefinitely even
        // at single-digit GX occupancy. Keep the full interactive boost on
        // entry. After 150 ms of light, progressing work bound only the
        // batch-rate contribution at 680 MHz (the first BW7 pair). Never
        // damp a saturated command queue or the independent busy signal.
        constexpr U sustain = 7, horizon = 1500000;
        static_assert(mhz[sustain] == 680 && bw[sustain] == 7);
        // Always give a new burst at least one complete decision even
        // after a long sample. At the normal cadence collect three.
        const bool continued = lightTicks != 0;
        if (!moving || need < sustain || queued > 1 || db * 100 >= dx * 16)
            lightTicks = 0;
        else if (lightTicks < horizon) {
            if (db * 100 >= dx * 9)
                lightTicks = 0;
            else
                lightTicks = delta >= horizon - lightTicks ? horizon : lightTicks + U(delta);
        }
        if (continued && lightTicks == horizon && need > sustain)
            need = sustain;
        // A stationary workload may fill all slots without presenting.
        // Scale an active, saturated queue independently of the flip count.
        // Do not boost for display waits or idle, queued-but-blocked work.
        if (!moving && queued == 3 && work && db * 100 >= dx * 16 && need < 7)
            need = 7;
        // A full 50 ms window with no draw batches, no flips, no queued
        // work and <0.1% busy can end the boost early. govern() still
        // applies the live and staged display floors after this decision.
        if (delta >= 500000 && !work && !views && !queued && db * 1000 < dx) {
            hold = desired = 0;
            return;
        }
        if (need >= desired) {
            desired = need;
            hold = now + 1500000;
        } else if (now >= hold) {
            desired = need == 0 || desired - need <= 3 ? need : desired - 3;
            hold = now + 1000000;
        }
    }
};
struct Channel {
    volatile U *ring;
    Fence sent;
    U index, target, pending, sequence, end, error, requests, acks, maxUs;
    bool valid() const {
        auto t = ring;
        if (!t || t[0] || t[1] != 168 || t[2] != 6 || t[3] != 12 || t[4] != 3 || t[5] != 3)
            return false;
        for (U i = 0; i < 3; ++i) {
            auto q = t + 6 + 12 * i;
            if (q[0] != 1 || q[1] != 0x60009000 + i * 4096 || q[2] != 0xa00 + i ||
                q[3] != 1024 || q[4] || q[5] || (q[10] & ~1020u) || (q[11] & ~1020u))
                return false;
        }
        return true;
    }
    // Check the previous exact four-word command, including the initial
    // firmware low vote. A foreign producer must never be overwritten.
    bool previous(U at) const {
        auto p = ring + 1024 + ((at - words) & 1023);
        return p[0] == ((sequence << 20) | (words << 8) | command) &&
               p[1] == 1 && p[2] == (index + 1) && p[3] == vote(index);
    }
    template<class IO>
    void service(IO &io, Fence now, U next) {
        if (error || (!pending && next == index))
            return;
        if (!io.owned()) {
            error = Ownership;
            return;
        }
        if (!valid() || next > top || index > top || target > top) {
            error = Layout;
            return;
        }
        auto t = ring;
        U at = t[17], rd = t[28], wr = t[29];
        if ((at | rd | wr) & ~1020u) {
            error = Layout;
            return;
        }
        if (pending) {
            if (at != end) {
                error = Foreign;
                return;
            }
            if (rd == wr) {
                if (now - sent >= 1000000)
                    error = Timeout;
                return;
            }
            io.fence();
            auto rx = t + 2048 + rd;
            U h = rx[0], n = (h >> 8) & 255, echo = rx[1];
            if (n < 3 || ((n + 3) & ~3u) != ((wr - rd) & 1023) ||
                ((h & 255) != 126 && (h & 255) != command) || ((h >> 16) & 15) != 1 ||
                (echo >> 20) != sequence || (echo & 255) != command ||
                rx[2] || t[16] != end) {
                error = Response;
                return;
            }
            io.fence();
            t[28] = wr;
            io.fence();
            io.clear();
            U us = U((now - sent) / 10);
            if (us > maxUs)
                maxUs = us;
            ++acks;
            index = target;
            pending = 0;
            return;
        }
        if (t[16] != at || rd != wr || (requests && end != at)) {
            error = Foreign;
            return;
        }
        if (!requests)
            sequence = 5; // PERF, BW, TEST, START, then the boot low vote
        if (!previous(at)) {
            error = Handoff;
            return;
        }
        sequence = (sequence + 1) & 4095;
        if (!sequence)
            sequence = 1;
        auto dst = t + 1024 + at;
        dst[0] = (sequence << 20) | (words << 8) | command;
        dst[1] = 1;
        dst[2] = next + 1;
        dst[3] = vote(next);
        io.fence();
        end = (at + words) & 1023;
        t[17] = end;
        io.fence();
        io.door();
        pending = 1;
        sent = now;
        target = next;
        ++requests;
    }
};
struct Control {
    Channel channel;
    Policy governor;
    Fence next, poll;
    volatile U *sensors;
    Thermal thermal;
};
} // namespace power
} // namespace zorn::desktop::mini
