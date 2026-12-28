#include "collect/disk.h"

#include <math.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <stdint.h>
#include <stdlib.h>
#include <strsafe.h>
#include <wchar.h>

enum DiskCounterId {
    DISK_CTR_READ_BYTES = 0,
    DISK_CTR_WRITE_BYTES,
    DISK_CTR_READ_OPS,
    DISK_CTR_WRITE_OPS,
    DISK_CTR_READ_LATENCY,
    DISK_CTR_WRITE_LATENCY,
    DISK_CTR_QUEUE_LEN,
    DISK_CTR_COUNT
};

static const WCHAR *const DISK_COUNTER_PATHS[DISK_CTR_COUNT] = {
    L"\\PhysicalDisk(*)\\Disk Read Bytes/sec",
    L"\\PhysicalDisk(*)\\Disk Write Bytes/sec",
    L"\\PhysicalDisk(*)\\Disk Reads/sec",
    L"\\PhysicalDisk(*)\\Disk Writes/sec",
    L"\\PhysicalDisk(*)\\Avg. Disk sec/Read",
    L"\\PhysicalDisk(*)\\Avg. Disk sec/Write",
    L"\\PhysicalDisk(*)\\Current Disk Queue Length"
};

static const BOOL DISK_COUNTER_IS_RATE[DISK_CTR_COUNT] = {
    TRUE,
    TRUE,
    TRUE,
    TRUE,
    TRUE,
    TRUE,
    FALSE
};

struct DiskCollector {
    PDH_HQUERY   query;
    PDH_HCOUNTER counters[DISK_CTR_COUNT];
    BOOL         counter_ok[DISK_CTR_COUNT];
    DWORD        counter_err[DISK_CTR_COUNT];
    BOOL         primed;
};

void disk_list_init(DiskList *list)
{
    if (list == NULL) {
        return;
    }
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

void disk_list_destroy(DiskList *list)
{
    if (list == NULL) {
        return;
    }
    free(list->rows);
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

static BOOL disk_list_reserve(DiskList *list, size_t needed)
{
    if (needed <= list->capacity) {
        return TRUE;
    }
    size_t new_cap = (list->capacity == 0) ? 8 : list->capacity;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            return FALSE;
        }
        new_cap *= 2;
    }
    if (new_cap > SIZE_MAX / sizeof(DiskRow)) {
        return FALSE;
    }
    DiskRow *resized = (DiskRow *)realloc(list->rows, new_cap * sizeof(DiskRow));
    if (resized == NULL) {
        return FALSE;
    }
    list->rows     = resized;
    list->capacity = new_cap;
    return TRUE;
}

void disk_parse_instance_name(const WCHAR *raw,
                              BOOL *has_disk_number,
                              DWORD *disk_number,
                              WCHAR *letters_buf,
                              size_t letters_len)
{
    if (has_disk_number != NULL) {
        *has_disk_number = FALSE;
    }
    if (disk_number != NULL) {
        *disk_number = 0;
    }
    if (letters_buf != NULL && letters_len > 0) {
        letters_buf[0] = L'\0';
    }
    if (raw == NULL) {
        return;
    }

    const WCHAR *p = raw;
    while (*p == L' ') {
        ++p;
    }
    if (*p < L'0' || *p > L'9') {
        return;
    }

    ULONGLONG num = 0;
    while (*p >= L'0' && *p <= L'9') {
        num = num * 10 + (ULONGLONG)(*p - L'0');
        if (num > MAXDWORD) {
            return;
        }
        ++p;
    }

    if (*p != L'\0' && *p != L' ') {
        return;
    }

    if (has_disk_number != NULL) {
        *has_disk_number = TRUE;
    }
    if (disk_number != NULL) {
        *disk_number = (DWORD)num;
    }

    while (*p == L' ') {
        ++p;
    }
    if (letters_buf != NULL && letters_len > 0 && *p != L'\0') {
        StringCchCopyW(letters_buf, letters_len, p);
        size_t len = wcslen(letters_buf);
        while (len > 0 && letters_buf[len - 1] == L' ') {
            letters_buf[--len] = L'\0';
        }
    }
}

static DiskRow *disk_list_find_or_add(DiskList *list,
                                      const WCHAR *instance_name,
                                      BOOL *out_oom)
{
    if (out_oom != NULL) {
        *out_oom = FALSE;
    }
    if (instance_name == NULL || instance_name[0] == L'\0' ||
        _wcsicmp(instance_name, L"_Total") == 0) {
        return NULL;
    }
    for (size_t i = 0; i < list->count; ++i) {
        if (wcscmp(list->rows[i].instance_name, instance_name) == 0) {
            return &list->rows[i];
        }
    }
    if (list->count == SIZE_MAX || !disk_list_reserve(list, list->count + 1)) {
        if (out_oom != NULL) {
            *out_oom = TRUE;
        }
        return NULL;
    }

    DiskRow row = {0};
    StringCchCopyW(row.instance_name, 128, instance_name);
    disk_parse_instance_name(
        row.instance_name,
        &row.has_disk_number,
        &row.disk_number,
        row.drive_letters,
        64);
    DpMetric missing = metric_unavailable(DP_STATUS_QUERY_FAILED, (DWORD)PDH_CSTATUS_NO_INSTANCE);
    row.read_bytes_per_sec  = missing;
    row.write_bytes_per_sec = missing;
    row.read_ops_per_sec    = missing;
    row.write_ops_per_sec   = missing;
    row.read_latency_sec    = missing;
    row.write_latency_sec   = missing;
    row.queue_length        = missing;

    list->rows[list->count] = row;
    return &list->rows[list->count++];
}

static BOOL read_counter_array(PDH_HCOUNTER counter,
                               PDH_FMT_COUNTERVALUE_ITEM_W **out_items,
                               DWORD *out_count,
                               DWORD *out_status)
{
    *out_items  = NULL;
    *out_count  = 0;
    *out_status = ERROR_SUCCESS;

    DWORD buf_size = 0;
    DWORD item_count = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(
        counter, PDH_FMT_DOUBLE, &buf_size, &item_count, NULL);

    for (int attempt = 0; attempt < 3; ++attempt) {
        if (st == ERROR_SUCCESS && item_count == 0) {
            return TRUE;
        }
        if (st != (PDH_STATUS)PDH_MORE_DATA || buf_size == 0) {
            *out_status = (DWORD)st;
            return FALSE;
        }

        PDH_FMT_COUNTERVALUE_ITEM_W *buf =
            (PDH_FMT_COUNTERVALUE_ITEM_W *)malloc(buf_size);
        if (buf == NULL) {
            *out_status = ERROR_OUTOFMEMORY;
            return FALSE;
        }

        st = PdhGetFormattedCounterArrayW(
            counter, PDH_FMT_DOUBLE, &buf_size, &item_count, buf);
        if (st == ERROR_SUCCESS) {
            *out_items = buf;
            *out_count = item_count;
            return TRUE;
        }

        free(buf);
        if (st != (PDH_STATUS)PDH_MORE_DATA) {
            *out_status = (DWORD)st;
            return FALSE;
        }
    }

    *out_status = (DWORD)st;
    return FALSE;
}

static BOOL disk_collector_open_query(DiskCollector *collector, DWORD *out_error)
{
    if (collector->query != NULL) {
        PdhCloseQuery(collector->query);
        collector->query = NULL;
    }
    collector->primed = FALSE;

    PDH_STATUS st = PdhOpenQueryW(NULL, 0, &collector->query);
    if (st != ERROR_SUCCESS) {
        if (out_error != NULL) {
            *out_error = (DWORD)st;
        }
        return FALSE;
    }

    int added = 0;
    for (int i = 0; i < DISK_CTR_COUNT; ++i) {
        PDH_STATUS cst = PdhAddEnglishCounterW(
            collector->query, DISK_COUNTER_PATHS[i], 0, &collector->counters[i]);
        if (cst == ERROR_SUCCESS) {
            collector->counter_ok[i]  = TRUE;
            collector->counter_err[i] = ERROR_SUCCESS;
            added++;
        } else {
            collector->counters[i]    = NULL;
            collector->counter_ok[i]  = FALSE;
            collector->counter_err[i] = (DWORD)cst;
        }
    }

    if (added == 0) {
        if (out_error != NULL) {
            *out_error = collector->counter_err[0];
        }
        PdhCloseQuery(collector->query);
        collector->query = NULL;
        return FALSE;
    }

    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }
    return TRUE;
}

static int compare_disk_rows(const void *a, const void *b)
{
    const DiskRow *da = (const DiskRow *)a;
    const DiskRow *db = (const DiskRow *)b;
    if (da->has_disk_number && db->has_disk_number) {
        if (da->disk_number < db->disk_number) {
            return -1;
        }
        if (da->disk_number > db->disk_number) {
            return 1;
        }
    } else if (da->has_disk_number != db->has_disk_number) {
        return da->has_disk_number ? -1 : 1;
    }
    return _wcsicmp(da->instance_name, db->instance_name);
}

DiskCollector *disk_collector_create(DWORD *out_error)
{
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }

    DiskCollector *collector = (DiskCollector *)calloc(1, sizeof(DiskCollector));
    if (collector == NULL) {
        if (out_error != NULL) {
            *out_error = ERROR_OUTOFMEMORY;
        }
        return NULL;
    }

    if (!disk_collector_open_query(collector, out_error)) {
        disk_collector_destroy(collector);
        return NULL;
    }

    return collector;
}

void disk_collector_destroy(DiskCollector *collector)
{
    if (collector == NULL) {
        return;
    }
    if (collector->query != NULL) {
        PdhCloseQuery(collector->query);
        collector->query = NULL;
    }
    free(collector);
}

void disk_collector_reset(DiskCollector *collector)
{
    if (collector == NULL) {
        return;
    }
    collector->primed = FALSE;
}

static DpMetric pdh_item_to_metric(const PDH_FMT_COUNTERVALUE_ITEM_W *item,
                                   BOOL is_rate,
                                   BOOL primed)
{
    if (is_rate && !primed) {
        return metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    }
    DWORD cst = item->FmtValue.CStatus;
    if ((cst == (DWORD)PDH_CSTATUS_VALID_DATA || cst == (DWORD)PDH_CSTATUS_NEW_DATA) &&
        isfinite(item->FmtValue.doubleValue) &&
        item->FmtValue.doubleValue >= 0.0) {
        return metric_ok(item->FmtValue.doubleValue);
    }
    return metric_unavailable(DP_STATUS_QUERY_FAILED, cst);
}

static DpMetric *disk_row_metric_ptr(DiskRow *row, int counter_id)
{
    switch (counter_id) {
    case DISK_CTR_READ_BYTES:
        return &row->read_bytes_per_sec;
    case DISK_CTR_WRITE_BYTES:
        return &row->write_bytes_per_sec;
    case DISK_CTR_READ_OPS:
        return &row->read_ops_per_sec;
    case DISK_CTR_WRITE_OPS:
        return &row->write_ops_per_sec;
    case DISK_CTR_READ_LATENCY:
        return &row->read_latency_sec;
    case DISK_CTR_WRITE_LATENCY:
        return &row->write_latency_sec;
    case DISK_CTR_QUEUE_LEN:
        return &row->queue_length;
    default:
        return NULL;
    }
}

BOOL disk_collector_collect(DiskCollector *collector,
                            DiskList *out_list,
                            DWORD *out_error)
{
    BOOL                         ok    = FALSE;
    DWORD                        err   = ERROR_SUCCESS;
    PDH_FMT_COUNTERVALUE_ITEM_W *items = NULL;
    DiskList                     tmp;

    disk_list_init(&tmp);
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }
    if (collector == NULL || collector->query == NULL || out_list == NULL) {
        err = ERROR_INVALID_PARAMETER;
        goto cleanup;
    }

    PDH_STATUS st = PdhCollectQueryData(collector->query);
    if (st != ERROR_SUCCESS) {
        if (st == (PDH_STATUS)PDH_NO_DATA) {
            /* No disk instances present right now (e.g., removable media unplugged). */
            disk_list_destroy(out_list);
            *out_list = tmp;
            disk_list_init(&tmp);
            collector->primed = FALSE;
            ok = TRUE;
            goto cleanup;
        }
        /* Reopen the query after hardware changes invalidate old handles. */
        DWORD reopen_err = ERROR_SUCCESS;
        if (!disk_collector_open_query(collector, &reopen_err)) {
            err = (DWORD)st;
            goto cleanup;
        }
        st = PdhCollectQueryData(collector->query);
        if (st != ERROR_SUCCESS) {
            err = (DWORD)st;
            goto cleanup;
        }
    }

    BOOL was_primed = collector->primed;
    DWORD counter_read_err[DISK_CTR_COUNT];
    for (int c = 0; c < DISK_CTR_COUNT; ++c) {
        counter_read_err[c] = collector->counter_ok[c] ? ERROR_SUCCESS : collector->counter_err[c];
        if (!collector->counter_ok[c]) {
            continue;
        }
        DWORD count = 0;
        DWORD cst   = ERROR_SUCCESS;
        if (!read_counter_array(collector->counters[c], &items, &count, &cst)) {
            counter_read_err[c] = cst;
            continue;
        }
        for (DWORD i = 0; i < count; ++i) {
            BOOL oom = FALSE;
            DiskRow *row = disk_list_find_or_add(&tmp, items[i].szName, &oom);
            if (oom) {
                err = ERROR_OUTOFMEMORY;
                goto cleanup;
            }
            if (row != NULL) {
                DpMetric *target = disk_row_metric_ptr(row, c);
                if (target != NULL) {
                    *target = pdh_item_to_metric(&items[i], DISK_COUNTER_IS_RATE[c], was_primed);
                }
            }
        }
        free(items);
        items = NULL;
    }

    for (int c = 0; c < DISK_CTR_COUNT; ++c) {
        if (counter_read_err[c] == ERROR_SUCCESS) {
            continue;
        }
        for (size_t r = 0; r < tmp.count; ++r) {
            DpMetric *target = disk_row_metric_ptr(&tmp.rows[r], c);
            if (target != NULL) {
                *target = metric_unavailable(DP_STATUS_QUERY_FAILED, counter_read_err[c]);
            }
        }
    }

    if (tmp.count > 1) {
        qsort(tmp.rows, tmp.count, sizeof(DiskRow), compare_disk_rows);
    }

    disk_list_destroy(out_list);
    *out_list = tmp;
    disk_list_init(&tmp);
    collector->primed = TRUE;
    ok = TRUE;

cleanup:
    free(items);
    disk_list_destroy(&tmp);
    if (!ok && out_error != NULL) {
        *out_error = err;
    }
    return ok;
}
