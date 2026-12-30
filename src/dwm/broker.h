#pragma once
#include "path.h"
#include "control.h"
#include "ir3/store.h"
namespace zorn::desktop::broker {
// First staging report per DDI device. Last bucket aggregates overflow.
// The escape path updates this under the adapter mutex, outside ring polling.
struct StagingGroup {
    U pid, role, geometry, reports, panelSize, differentSize;
};
inline StagingGroup staging[32];
struct OriginSample {
    U pid, role, category, count;
    Origin::Frame frames[24];
};
inline OriginSample origins[44];
struct FirstIssue { U pid, role, devices, values[14]; };
inline FirstIssue issues[2];
inline U residency[15]; // closed devices, pending/staging stats, no-wait maps
U caller279();
U compositorPid(U &pid, U &role, U &app);
NTSTATUS serve(Adapter &, const DXGKARG_ESCAPE &);
NTSTATUS registerSource(Scheduler &, Context &, Control &, const Register *);
void cancel(Scheduler &, Context &);
} // namespace zorn::desktop::broker
