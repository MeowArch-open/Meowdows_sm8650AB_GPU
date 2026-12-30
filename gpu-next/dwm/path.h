#pragma once
// Aggregate reason only. Never log OS addresses, object ids or page numbers.
namespace zorn::desktop { inline unsigned int locationFailures[3][5], mapGroups[2][6]; }
#include "../engine.h"
#include "batch.h"
#include "../../gpu267/slice.h"
namespace zorn::desktop {
using namespace wd;
// Placement hints are never CPU pointers or proof of a live mapping.
// Count only. Never persist user buffers, allocation handles or addresses.
struct MpoAudit {
    volatile LONG calls, noContext, deferred, accepted, shape, list, entry,
                  placement, owner, surface, gate, busy, notified, notifyFailed;
};
inline MpoAudit mpoAudit;
// Snapshotted in the fixed-size flight recorder. No handles or addresses.
struct PlaneUpdates {
    volatile LONG requests, single, disables, preserved, inherited, accepted,
                  rejected, busy, mixed, alpha, removed, lastMask, lastFailure;
};
inline PlaneUpdates updates;
inline volatile LONG earlyPlacement, correctedPlacement, confirmedPlacement;
// Aggregate Render diagnostics, sampled outside the render path.
// Keep only counts. No handles, command payloads or pixel data.
struct RenderAudit {
    volatile LONG arguments, command, list, patchCount, patchRead, allocation,
                  patch, access, alias, placement, transfer, draw, shaders;
    U partialRGBA, partialBGRA, partialA8, deviceHighWater, deviceFull, contextFull;
    U deviceOpens, deviceCloses, contextOpens, contextCloses, peakContexts,
      pagesAllocated, pagesFreed, deviceBusy, contextBusy, registration[6], movingClients;
};
inline RenderAudit renderAudit{};
static_assert(sizeof(RenderAudit) == 35 * 4);
struct Binding {
    HANDLE allocation;
    Fence identity, epoch;
    U gpu;
};
constexpr U moduleLimit = 16;
// Context module ids are local. Jobs carry an independent generation and
// slot index so a late submit cannot acquire a new module in a recycled slot.
constexpr U shaderBits = 10, shaderCount = 1u << shaderBits, shaderMask = shaderCount - 1;
struct ShaderSlot {
    volatile LONG64 state;
    Fence owner;
    Stage stage;
    Module module;
    const void *code;
    Fence lastRead;
    bool closing;
    unsigned short next; // one based, adapter lock only
};
struct Programs {
    U count;
    const ShaderSlot *objects[moduleLimit];
};
struct Metadata {
    List command;
    Binding bindings[limit];
    HANDLE context;
    Fence namespaceId, serial;
    U fence, prepared, modules, keys[moduleLimit];
    bool present, patchedBlt;
    unsigned char turns; // KMD-private CCW quarter turns captured before DMA allocation.
};
struct Job {
    Metadata meta;
    Fence signal;
    volatile LONG state;
    // Sole service owner, private queue metadata. Never transferred from DMA.
    bool followed,nativePass;
    unsigned char skip,cut;
};
static_assert(sizeof(Job) == sizeof(Metadata) + 16);
struct SequenceStats {
    U launches, occupied, outstanding[3], ordered, draws, dwm, blocked, reader, scan, boundary;
    U retained, multiRetire, depthThree, noSuccessor;
};
static_assert(sizeof(SequenceStats) == 64);
inline SequenceStats sequences;
constexpr U capacity = 16;
struct Context {
    Device *device;
    Fence namespaceId;
    volatile LONG queued;
    bool system;
    U lastModule;
    Fence issued, finished, request;
    U compositor, closing;
    // Render serials only, never handles or DMA pointers. These remain local
    // to this context generation until WDDM reissues or destroys the context.
    U parkedCount, reissued;
    Fence parked[capacity], watermark;
    // Private progress only. Never accept an ordinal in UMD command data.
    unsigned char done[capacity];
    Fence partial[capacity];

    // Access under the queue lock. Keep a replay ticket until its actual
    // GPU completion, not just until SubmitCommand accepts it again.
    U find(Fence serial) const {
        for (U i=0;i<parkedCount;++i)
            if (parked[i]==serial) return i;
        return parkedCount;
    }
    // Replay belongs to one context generation and an unretired serial.
    // A previous completion can advance the high watermark while an
    // earlier packet remains parked. Only a real parked token may pass.
    bool admit(Fence ns,Fence serial,bool replay) const {
        if(ns!=namespaceId || !serial || serial>issued || serial<=finished ||
           parkedCount>capacity)return false;
        const U i=find(serial);
        if(i<parkedCount)return !(reissued&(1u<<i));
        return !replay && serial>watermark;
    }
    void suspend(Fence serial,U progress=0) {
        auto i=find(serial);
        if (i==parkedCount) {parked[parkedCount++]=serial;done[i]=0;partial[i]=0;}
        if(progress>done[i])done[i]=static_cast<unsigned char>(progress);
        reissued &= ~(1u<<i);
    }
    void complete(Fence serial) {
        U k=find(serial);
        if (k<parkedCount) {
            const U end=--parkedCount;
            parked[k]=parked[end];
            done[k]=done[end];done[end]=0;
            partial[k]=partial[end];partial[end]=0;
            U bit=(reissued>>end)&1u;
            reissued&=~((1u<<k)|(1u<<end));
            if (k!=end) reissued|=bit<<k;
        }
        if (serial>watermark) watermark=serial;
        Fence ready=watermark;
        for (U i=0;i<parkedCount;++i)
            if (parked[i]<=ready) ready=parked[i]-1;
        if (ready>finished) finished=ready;
    }
};
struct Display;
namespace broker {
struct Catalog;
}
// Stable kernel handles. An additional block is linked only while the
// inline slots are exhausted. All list operations require the adapter lock.
struct ClientSlots {
    static constexpr U count = 64;
    Device devices[count];
    Context contexts[count];
    ClientSlots *next;
    U liveDevices, liveContexts;
};
struct Scheduler {
    struct {
        volatile LONG selected[4], updates, commits, requested, submitted, refused, retired;
    } rotationLog;
    volatile LONG orientation; // Current primary VidPN rotation, never applied to a normal flip.
    broker::Catalog *catalog;
    bool osImports;
    U dwmPid, dwmBatches, dwmReads, dwmRetired, dwmScans, imported, servicePolls;
    U lastFailure, firstDwmFailure, umdErrors, drawCalls, renderCalls;
    Fence uploadBytes;
    U firstErrorSite, dwmErrorSite;
    U samplerInfo, dwmSamplerInfo;
    struct ShaderReport {
        U key, stage, words, rejection, count, dwmCount;
    } shaderReports[16];
    struct ResourceReport {
        U dimension, format, usage, bind, map, misc, samples, stride, mips, arrays, flags;
        U count, dwmCount;
    } resourceReports[8];
    struct Error { U site, status, count, dwmCount; } errors[8];
    volatile LONG capture;
    // A trusted encoder only. Must retain context-local shader ids through
    // retirement. Never accept PM4, pointers or addresses supplied by the UMD.
    ShaderSlot shaders[shaderCount];
    U liveShaders, peakShaders;
    // PASSIVE_LEVEL, outside the adapter lock, with the job's resource
    // and shader leases held. Only this worker may write its private slot.
    U (*encode)(void *, Fence, const Programs &, const List &, const Binding *,
                const Header *const *, U, volatile U *, U);
    void *encoder;
    // Nonpaged, fixed-lifetime immutable program catalog. No waits under lock.
    const void *(*lookup)(void *, const Source &, const U *, Usage &);
    // Called under the adapter lock after checking placement. The backend
    // must guarantee the latest synchronized VidMm writes are GPU-visible.
    bool (*visible)(void *, const Binding &, U bytes);
    Draw scratch; // shared only while holding the adapter lock, never kernel stack
    ClientSlots clients;
    Fence lastNamespace;
    Display *display;
    Commands *commands;
    // Nonpaged. One ordered submitter per engine, one passive consumer.
    Job jobs[capacity];
    volatile LONG tail, entering, failed, completed, servicing;
    U current, next;
    volatile LONG *preempt;
    volatile LONG resetting;
    volatile LONG outstanding;
    // Single writer, transferred to the TDR callback only while parked.
    struct Deadline {
        U held, misses, probes, late, reset, refused, firstTag, maxExtraUs;
    } deadline;
    bool watchDeadline;
    const g267::Cut **cutEncoder; // points to the private encoder on this worker
    g267::CutStats cuts;
    g267::Cut cut;
    Fence cutSignal;
    bool cutStopped;
    KSPIN_LOCK ticketLock;
    struct Tickets {
        KSPIN_LOCK *lock;
        KIRQL level;
        explicit Tickets(Scheduler &s) : lock(&s.ticketLock) { KeAcquireSpinLock(lock,&level); }
        Tickets(const Tickets &)=delete;
        Tickets &operator=(const Tickets &)=delete;
        ~Tickets() { KeReleaseSpinLock(lock,level); }
    };
    struct BoundaryStats {
        U requests, withdrawn, deferrals, drained;
        volatile LONG resumed, rejected;
    } boundary;
    void *owner;
    void (*wake)(void *);
    bool (*notify)(void *, U, bool);
    bool (*vertical)(void *, U);
    struct SubmissionStats {
        volatile LONG resident, deferred, patched, direct, directPresent, afterPatch,
                      invalidLocation, invalidSubmit, queued;
    } submissions;
    // Total and DWM subset. Dynamic maps report capacity, not bytes modified.
    struct Traffic { Fence bytes, calls; } traffic[2][4];
    Inspection samples[2][8];
    Inspection transfers[2][2];
    Fence bufferCopies, bufferCopyBytes;
    unsigned short buckets[256];
    U slotMisses, catalogMisses, deferredPolls, reservations;
};
// One adapter per loaded image. An acknowledged drain never authorizes restart.
// This is deliberately separate from Scheduler, Node and the existing trace ABI.
struct StopGate266 {
    enum : LONG { Waiting=0, Drained=1, Fault=2, Expired=3 };
    volatile LONG closing, result, initial, sleeps, rejected;
};
extern StopGate266 stopGate266;
void reap(Scheduler &, Context &);
NTSTATUS APIENTRY escape(HANDLE, const DXGKARG_ESCAPE *);
bool publishShader(Scheduler &, Context &, Stage, const Module &, const void *);
bool releaseShader(Scheduler &, Fence, U);
const void *collectShader(Scheduler &, Fence, U);
bool resolveShaders(Scheduler &, Metadata &);
bool retainShaders(Scheduler &, const Metadata &);
void retireShaders(Scheduler &, const Metadata &);
bool heldShaders(Scheduler &, const Metadata &, Programs &);
struct WindowsCallbacks {
    HANDLE handle;
    DXGKCB_SYNCHRONIZE_EXECUTION sync;
    DXGKCB_NOTIFY_INTERRUPT interrupt;
    DXGKCB_QUEUE_DPC dpc;
};
bool notifyWindows(void *, U, bool);
bool notifyCompletion(WindowsCallbacks &, U, volatile LONG &);
bool notifyVertical(void *, U);
bool attach(Scheduler &, Commands &, Fence timeout, void *owner, void (*wake)(void *),
            bool (*notify)(void *, U, bool));
bool detach(Scheduler &);
bool drainForReset(Scheduler &,Fence,U &,U &);
bool service(Scheduler &, Fence tick, bool firstProbe = false);
void registerContexts(DRIVER_INITIALIZATION_DATA &);
void registerPath(DRIVER_INITIALIZATION_DATA &);
} // namespace zorn::desktop
