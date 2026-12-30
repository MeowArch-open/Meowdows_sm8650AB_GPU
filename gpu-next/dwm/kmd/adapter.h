#pragma once
inline void *operator new(size_t, void *p) noexcept {
    return p;
}
#include "../plane.h"
#include "../device.h"
#include "../broker.h"
#include "meter.h"
#include "dvfs.h"
#include "../../../gpu266/modes266.h"
#include "../../../gpu266/plan.h"
#include "../../../gpu266/control266.h"
#include "../../../gpu267/display_irq.h"
#include "../../../gpu266/kick266.h"
#include "../../../gpu267/panel274.h"
#include "../../../gpu268/wake.h"
#include "../../../gpu269/session.h"
#include "../../../gpu270/end270.h"
#include "../../../gpu271/interval271.h"
#include "../../../gpu272/pulse272.h"
#include "../../../gpu268/power.h"
#include "../../../gpu268/drain.h"
#include "../../../gpu268/video.h"
#include "../../../gpu267/flow.h"
#include "../../../gpu267/recovery.h"
#include "../../../gpu267/timeout.h"
#include "../../../gpu267/flight.h"

namespace zorn::desktop::mini {
constexpr U width = 1440, height = 3200, row = 5760;
constexpr U scanPages = pm4::planeBytes / pageBytes, privateSlots = 2;
constexpr U clientPages = segmentPages - scanPages * privateSlots;
static_assert(clientPages > 0 && scanPages == 4500);
struct Bus {
    PULONG base[4];
    bool open();
    void close();
    U read(U block, U off) { return READ_REGISTER_ULONG(base[block] + off / 4); }
    void write(U block, U off, U value) { WRITE_REGISTER_ULONG(base[block] + off / 4, value); }
    void barrier() { KeMemoryBarrier(); }
    Fence now() {
        ULONG64 q;
        return KeQueryInterruptTimePrecise(&q);
    }
    void sleep() {
        LARGE_INTEGER t{};
        t.QuadPart = -5000;
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
};
struct Trace {
    U version, stage, status, detail;
    U clockHz, events, fence, fail, visible, commits, sourceHz;
    U shaders, hits, rejected, compiled, draws, batches;
    U flips, displayCounter, displayedOffset, gpuCopies;
    Fence gpuBytes, heartbeat;
    U preempts, queries, resourceQueries, clockSamples;
    U captureCount;
    Fence readbackBytes;
    U dwmPid, dwmBatches, dwmReads, dwmRetired, dwmScans, imported, servicePolls;
    U lastFailure, firstDwmFailure, umdErrors, drawCalls, renderCalls;
    Fence uploadBytes;
    U firstErrorSite, dwmErrorSite;
};
static_assert(sizeof(Trace) == 200);
struct Startup {
    struct Query {
        U type, inputSize, outputSize, result;
    } query[16];
    U checks, enumerations, lastModeStatus, scanRequests, rawLine, initLine;
};
static_assert(sizeof(Startup) == 280);
// Aggregate output evidence only. The worker owns the current scan lease.
// No sampled colors are persisted. A zero flip marks an unpublished record.
struct ScanSample {
    U flip, sourceOffset, front, dwm, routed, nonblack, changed, hash;
};
struct ScanHistory {
    U vsyncs, failures, lastAddress, lastFlip;
    ScanSample samples[8];
};
static_assert(sizeof(ScanHistory) == 272);
// One physical adapter. Store full generation cookies, never an unlocked
// Object pointer. Only the passive display worker inspects the front pair.
inline PVOID volatile retiring[objectLimit];
struct Retirement {
    volatile LONG waits, cleared, parks, drops, failed, longestUs;
};
inline Retirement retirement;
struct Node {
    Adapter adapter;
    Hardware hardware;
    Commands commands;
    Scheduler scheduler;
    Display display;
    adreno::DeviceEncoder encoder;
    DXGKRNL_INTERFACE os;
    DXGK_DISPLAY_INFORMATION post;
    WindowsCallbacks callbacks;
    PDEVICE_OBJECT physical;
    HANDLE thread;
    KEVENT event;
    LONG volatile stopping, failed, preempt;
    U preemptionId;
    Bus bus;
    PanelOutput<Bus> *panel;
    void *memory[privateSlots];
    HANDLE targets[privateSlots];
    Trace trace;
    Startup startup;
    HANDLE logger, history;
    KEVENT finish;
    ScanHistory scan;
    struct {
        U highResolution, resamples, activeWaits, waitUs, peakWaitUs, waitsOver2ms;
        U passes, serviceUs, peakServiceUs, eventWakes;
    } pacing;
    struct {
        volatile LONG calls, totalUs, over100us, over1ms;
    } ownership;
    Recorder recorder;
    power::Control power;
    // Cumulative hardware time (100 ns ticks) for full and repeated work checks.
    // Only the serialized engine owner updates these counters.
    struct Phase {
        U calls, faults, routes, banks, irq;
    } phases[2];
    // Only the serialized surface worker updates these fields.
    Fence auditedAt, previousCheck;
    U checksLeft;
    struct Completion {
        volatile LONG live, pending, events, dpcs, burst, reason;
        U original, enabled, at, last;
        LONG seen;
        U waits;
    } irq;
    static_assert(sizeof(Completion) == 48);
    NextSource nextSource;
    struct FlipStats {
        volatile LONG pending, requests, dpcs, promoted;
        U arrivals, delayUs, maxUs, over1ms, wideAudits, wideReuses;
    } flip;
    static_assert(sizeof(FlipStats) == 40);
    volatile LONG64 submittedAt;
    KEVENT patternEvent;
    bool burstHistory; // monitor-owned
    // One writer per field. No shared command pointers or image data.
    struct Health266 {
        volatile LONG d0, lowPower, reset, tdr, resumeAfterLow, lastState;
        U initial[4], observed[4], primarySamples, initialValid;
        U center, side, other, centerLate, sideLate;
        U limited, idle, warm, strict, partial, decisions, hotMax;
    } health;
    g266::Runtime runtime266;
    g266::Tuning tune266;
    g267::DisplayIrq panelIrq;
    g268::Wake wake268;
    g268::Power load268;
    g268::Drain drain268;
    g269::Session session269;
    g270::Stats end270;
    g271::Window window271;
    g272::Pulse pulse272;
    g267::Flow flow;
    g267::Recovery recovery;
    g267::Timeout timeout267;
    g267::IrqEpoch epoch267;
    g267::FlightLog history267;
    U sampledSerial267, sampledState267;
    Fence sampledAt267;
    g274::Panel panel274;
    static_assert(sizeof(Health266)==28*4);
};
static_assert(__builtin_offsetof(Node, adapter) == 0);
inline Node &node(HANDLE handle) {
    return *static_cast<Node *>(handle);
}
void registerModes(DRIVER_INITIALIZATION_DATA &);
void registerClock(DRIVER_INITIALIZATION_DATA &);
void registerDisplay(DRIVER_INITIALIZATION_DATA &);
NTSTATUS APIENTRY reset267(HANDLE);
NTSTATUS APIENTRY restart267(HANDLE);
NTSTATUS queuePrimary(Node &, const DXGKARG_SETVIDPNSOURCEADDRESS *);
void recordDisplay();
void recordPhases(void *dst);
void recordPulse(void *dst);
bool recordPattern(void *dst);
inline bool mixerReady,extendedReady;
struct PanelStats {
    U logicalW,logicalH,hz,rateChanges,level,lightSets,lightStatus;
    volatile LONG multiCheck,multiSupported,multiSet,multiLatched,maxLatched,scaleSubmits;
    volatile LONG layerCount[9],partial,changes,disables;
};
inline PanelStats panelStats{};
struct Geometry275 {
    U tag,assigned,revision[2],armed;
    volatile LONG support[3],submitted[3],latched[3],pairs,pairedQuick,restores;
    U commits,verified,released,rejected,postedWait;
};
inline Geometry275 geometry275{};
// Count complete logical stacks separately from the number of DMA pipes.
// Rows are Check, Set after retained-plane reconstruction, and hardware latch.
// Each histogram is indexed by count including the desktop, for each mode.
struct Routes276 {
    volatile LONG counts[3][3][9], wide[3][3][9];
    void record(U stage,const g266::Frame &f,U logical=0){
        if(stage>=3 || !f.count || f.count>8 || f.desktop>=f.count)return;
        const U w=f.view[f.desktop].image.w;
        U key=logical?logical:w;
        U mode=key==720?2:key==1080?1:0;
        InterlockedIncrement(&counts[stage][mode][f.count]);
        for(U j=0;j<f.count;++j)if(j!=f.desktop && f.view[j].dst.w>w/2){
            InterlockedIncrement(&wide[stage][mode][f.count]);
            break;
        }
    }
};
inline Routes276 routes276{};
inline U deferredStarts279;
// Driver lifetime, not reset by a desktop/mode transition.
inline g266::Recheck280 recheck280;
// Check, Set and post-latch feature counters. OS transactions only.
struct WindowsPlanes {
    volatile LONG supported[6],accepted[6],latched[6];
    volatile LONG nativeQueued,nativeCompleted,converted,convertedDone;
};
inline WindowsPlanes osPlanes{};
inline g268::Video nv268{};
inline bool panelAssigned;
inline KEVENT panelGate266;
inline volatile LONG rateWaiters266;
bool ownsDsi(Node &);
inline U inheritedHz;

inline volatile LONG mixerReports;
void registerCaps(DRIVER_INITIALIZATION_DATA &);
NTSTATUS startEngine(Node &);
void stopEngine(Node &);
BOOLEAN APIENTRY gpuInterrupt(void *, ULONG);
void APIENTRY gpuDpc(void *);
void snapshot(Node &, bool);
void NTAPI monitor(void *);
} // namespace zorn::desktop::mini
