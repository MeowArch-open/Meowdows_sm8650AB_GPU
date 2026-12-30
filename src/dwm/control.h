#pragma once
#include "program.h"
namespace zorn::desktop {
// Device-private messages. No userspace pointers, IR3 binaries or PM4.
// hDevice and hContext come from the runtime and are checked by the KMD.
enum class Action : U {
    Register = 1,
    Forget,
    Snapshot,
    Poll,
    Compiled,
    Abandon,
    ClientError,
    Upload,
    SamplerInfo,
    ResourceInfo,
    Inspect,
    Origin,
    Maps,
    Planes, BufferUploads, Repeated279
};
// First occurrence per D3D device. Counts are not presentation counts.
enum class PlaneEvent : U {
    Legacy, Modern, Callback, Caps, Check, Supported, Submit, Forward, Accepted,
    Unsupported, RasterDefault, Raster0, Raster1, Raster2, Raster4, Raster8, Raster16,
    RasterInvalid, Bind1, BindMulti,
    FlipFlags, LayerIndex, Empty, PlaneShape, Duplicate, Desktop720, Desktop1080,
    CallbackFailure, Count
};
// First four groups partition explicit texture writes. The remaining
// attributes overlap those groups. A second upload is not proof of equal data.
struct UploadCount { Fence bytes, calls; };
inline UploadCount uploadKinds[2][9];
// Only count successful, tight, repeated, private, non-presentable RGBA UPs.
// A diagnostic group contains the same profile and byte count throughout.
constexpr U profile279 = 1u | 4u | 32u, maxReports279 = 16;
inline bool repeat279(U profile, Fence bytes) {
    return profile == profile279 && bytes >= 65536 && bytes <= 1048576 && !(bytes & 3);
}
// Process attribution is diagnostic only. Never grant compositor privileges.
struct Source279 {
    U pid, app;
    Fence bytes, whole, repeated;
    U calls, reports, grouped, tiles;
};
static_assert(sizeof(Source279)==48);
inline Source279 sources279[64];
inline Source279 &source279(U pid) {
    if (pid) {
        for (U j=0; j<63; ++j) {
            auto &v=sources279[j];
            if (!v.pid) v.pid=pid;
            if (v.pid==pid) return v;
        }
    }
    return sources279[63]; // unknown or overflow
}
inline U planeEvents[U(PlaneEvent::Count)];
// Each client reports first use and first error independently of SetErrorCb.
enum class DxSlot : U {
    Gamma, Mode, Priority, Residency, Blt, Blt1, Offer, Reclaim, Resolve, Rotate, Present1, Present, ArrayPresent,
    Count
};
struct DxResult {
    U clients, failed, pid, role, hr, firstPid, firstRole;
};
inline DxResult dxResults[U(DxSlot::Count)];
constexpr U controlVersion = 0x3144435a;
struct Control {
    U signature;
    Action action;
    Fence serial;
    Module module;
    U done;
};
// Successful unlock capacity, never a claim about actual bytes modified.
// staging/ordinary, discard with flush, other discard, retained IA, other IA.
struct MapReport {
    Control header;
    U modes[5];
};
struct Observation { Control header; Inspection value; };
struct Origin {
    Control header;
    U category, count;
    struct Frame { U timestamp, imageSize, offset; } frames[24];
};
struct ResourceInfo {
    Control header;
    U dimension, format, usage, bind, map, misc, samples, stride, mips, arrays, flags;
};
struct Register {
    Control header;
    Source source;
    U tokens[maxWords];
};
static_assert(sizeof(Control) == 48 && sizeof(Register) == 48 + 1552 + maxWords * 4);
} // namespace zorn::desktop
