#ifndef DISKPULSE_COLLECT_SELF_MON_H
#define DISKPULSE_COLLECT_SELF_MON_H

#include <windows.h>
#include "core/clock.h"
#include "core/types.h"

typedef struct SelfMonitor {
    BOOL      primed;
    DWORD     logical_cpus;
    ULONGLONG prev_cpu_100ns;
    ULONGLONG prev_io_bytes;
    LONGLONG  prev_qpc;
} SelfMonitor;

void self_monitor_init(SelfMonitor *mon);
void self_monitor_reset(SelfMonitor *mon);
void self_monitor_collect(SelfMonitor *mon,
                          const MonoClock *clock,
                          double collection_sec,
                          SelfMetrics *out_metrics);

#endif
