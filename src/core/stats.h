#ifndef DISKPULSE_CORE_STATS_H
#define DISKPULSE_CORE_STATS_H

#include <stddef.h>
#include <windows.h>
#include "core/snapshot.h"

typedef struct ProcessStats {
    DpMetric read_peak;
    DpMetric read_avg;
    DpMetric write_peak;
    DpMetric write_avg;
    size_t   valid_read_samples;
    size_t   valid_write_samples;
    size_t   total_samples;
} ProcessStats;

typedef struct SessionMedians {
    DpMetric disk_read_median;
    DpMetric disk_write_median;
    DpMetric proc_read_median;
    DpMetric proc_write_median;
} SessionMedians;

void stats_compute_process(Snapshot *const *snaps,
                           size_t snap_count,
                           ProcessId id,
                           ProcessStats *out_stats);

void stats_compute_session_medians(Snapshot *const *snaps,
                                   size_t snap_count,
                                   const WCHAR *selected_disk,
                                   SessionMedians *out_medians);

#endif
