#include "core/snapshot.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strsafe.h>

Snapshot *snapshot_create(void)
{
    Snapshot *snap = (Snapshot *)calloc(1, sizeof(Snapshot));
    if (snap == NULL) {
        return NULL;
    }
    process_list_init(&snap->processes);
    disk_list_init(&snap->disks);
    snap->pdh_available = TRUE;
    snap->pdh_error     = ERROR_SUCCESS;
    return snap;
}

void snapshot_destroy(Snapshot *snap)
{
    if (snap == NULL) {
        return;
    }
    process_list_destroy(&snap->processes);
    disk_list_destroy(&snap->disks);
    free(snap);
}

static BOOL clone_process_row(const ProcessRow *src, ProcessRow *dst)
{
    *dst = *src;
    dst->image_path = NULL;
    if (src->image_path != NULL) {
        size_t len = wcslen(src->image_path) + 1;
        if (len == 0 || len > SIZE_MAX / sizeof(WCHAR)) {
            return FALSE;
        }
        WCHAR *copy = (WCHAR *)malloc(len * sizeof(WCHAR));
        if (copy == NULL) {
            return FALSE;
        }
        StringCchCopyW(copy, len, src->image_path);
        dst->image_path = copy;
    }
    return TRUE;
}

static BOOL clone_disks(const DiskList *src, DiskList *dst)
{
    disk_list_init(dst);
    if (src->count == 0) {
        return TRUE;
    }
    if (src->count > SIZE_MAX / sizeof(DiskRow)) {
        return FALSE;
    }
    DiskRow *rows = (DiskRow *)malloc(src->count * sizeof(DiskRow));
    if (rows == NULL) {
        return FALSE;
    }
    memcpy(rows, src->rows, src->count * sizeof(DiskRow));
    dst->rows     = rows;
    dst->count    = src->count;
    dst->capacity = src->count;
    return TRUE;
}

static BOOL process_row_qualifies_compact(const ProcessRow *row)
{
    if (row->status != DP_STATUS_OK || row->io.status != DP_STATUS_OK) {
        return TRUE;
    }
    double val = 0.0;
    if (metric_read(&row->read_bytes_per_sec, &val) && val > 0.0) {
        return TRUE;
    }
    if (metric_read(&row->write_bytes_per_sec, &val) && val > 0.0) {
        return TRUE;
    }
    if (metric_read(&row->read_ops_per_sec, &val) && val > 0.0) {
        return TRUE;
    }
    if (metric_read(&row->write_ops_per_sec, &val) && val > 0.0) {
        return TRUE;
    }
    return FALSE;
}

static Snapshot *snapshot_clone_impl(const Snapshot *src, BOOL compact, size_t max_rows)
{
    if (src == NULL) {
        return NULL;
    }
    Snapshot *dst = snapshot_create();
    if (dst == NULL) {
        return NULL;
    }

    dst->utc_time              = src->utc_time;
    dst->mono_qpc              = src->mono_qpc;
    dst->elapsed_sec           = src->elapsed_sec;
    dst->collection_sec        = src->collection_sec;
    dst->self                  = src->self;
    dst->dropped_display_count = src->dropped_display_count;
    dst->total_process_count   = (src->total_process_count > 0)
                                     ? src->total_process_count
                                     : src->processes.count;
    dst->sample_index          = src->sample_index;
    dst->gap_before            = src->gap_before;
    dst->pdh_available         = src->pdh_available;
    dst->pdh_error             = src->pdh_error;
    dst->truncated             = src->truncated;

    if (!clone_disks(&src->disks, &dst->disks)) {
        snapshot_destroy(dst);
        return NULL;
    }

    size_t keep_count = 0;
    for (size_t i = 0; i < src->processes.count; ++i) {
        if (!compact || process_row_qualifies_compact(&src->processes.rows[i])) {
            if (compact && keep_count >= max_rows) {
                dst->truncated = TRUE;
                break;
            }
            keep_count++;
        }
    }

    if (keep_count > 0) {
        if (keep_count > SIZE_MAX / sizeof(ProcessRow)) {
            snapshot_destroy(dst);
            return NULL;
        }
        ProcessRow *rows = (ProcessRow *)calloc(keep_count, sizeof(ProcessRow));
        if (rows == NULL) {
            snapshot_destroy(dst);
            return NULL;
        }
        dst->processes.rows     = rows;
        dst->processes.capacity = keep_count;

        for (size_t i = 0; i < src->processes.count && dst->processes.count < keep_count; ++i) {
            const ProcessRow *row = &src->processes.rows[i];
            if (!compact || process_row_qualifies_compact(row)) {
                if (!clone_process_row(row, &dst->processes.rows[dst->processes.count])) {
                    snapshot_destroy(dst);
                    return NULL;
                }
                dst->processes.count++;
            }
        }
    }

    return dst;
}

Snapshot *snapshot_clone_full(const Snapshot *src)
{
    return snapshot_clone_impl(src, FALSE, 0);
}

Snapshot *snapshot_clone_compact(const Snapshot *src, size_t max_rows)
{
    return snapshot_clone_impl(src, TRUE, max_rows);
}
