#ifndef DISKPULSE_CORE_SNAPSHOT_H
#define DISKPULSE_CORE_SNAPSHOT_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

#define DP_MAX_HISTORY_PROCESS_ROWS 256

typedef struct Snapshot {
    FILETIME    utc_time;
    LONGLONG    mono_qpc;
    double      elapsed_sec;
    double      collection_sec;
    ProcessList processes;
    DiskList    disks;
    SelfMetrics self;
    ULONGLONG   dropped_display_count;
    BOOL        truncated;
    size_t      total_process_count;
    ULONGLONG   sample_index;
    BOOL        gap_before;
    BOOL        pdh_available;
    DWORD       pdh_error;
} Snapshot;

Snapshot *snapshot_create(void);
void      snapshot_destroy(Snapshot *snap);
Snapshot *snapshot_clone_full(const Snapshot *src);
Snapshot *snapshot_clone_compact(const Snapshot *src, size_t max_rows);

#endif
