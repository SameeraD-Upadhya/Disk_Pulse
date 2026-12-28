#include "core/rates.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct RateBaseline {
    ProcessId         id;
    ProcessIoCounters io;
    LONGLONG          sample_qpc;
    ULONGLONG         last_seen_gen;
} RateBaseline;

struct RateTable {
    MonoClock     clock;
    RateBaseline *entries;
    size_t        count;
    size_t        capacity;
    ULONGLONG     generation;
};

RateTable *rates_create(const MonoClock *clock)
{
    if (clock == NULL || clock->frequency <= 0) {
        return NULL;
    }
    RateTable *table = (RateTable *)calloc(1, sizeof(RateTable));
    if (table == NULL) {
        return NULL;
    }
    table->clock = *clock;
    return table;
}

void rates_destroy(RateTable *table)
{
    if (table == NULL) {
        return;
    }
    free(table->entries);
    table->entries  = NULL;
    table->count    = 0;
    table->capacity = 0;
    free(table);
}

void rates_clear(RateTable *table)
{
    if (table == NULL) {
        return;
    }
    table->count = 0;
}

size_t rates_count(const RateTable *table)
{
    return (table != NULL) ? table->count : 0;
}

static RateBaseline *rates_find(RateTable *table, ProcessId id)
{
    for (size_t i = 0; i < table->count; ++i) {
        if (process_id_equal(table->entries[i].id, id)) {
            return &table->entries[i];
        }
    }
    return NULL;
}

static BOOL rates_reserve(RateTable *table, size_t needed)
{
    if (needed <= table->capacity) {
        return TRUE;
    }
    size_t new_cap = (table->capacity == 0) ? 256 : table->capacity;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            return FALSE;
        }
        new_cap *= 2;
    }
    if (new_cap > SIZE_MAX / sizeof(RateBaseline)) {
        return FALSE;
    }
    RateBaseline *resized = (RateBaseline *)realloc(table->entries, new_cap * sizeof(RateBaseline));
    if (resized == NULL) {
        return FALSE;
    }
    table->entries  = resized;
    table->capacity = new_cap;
    return TRUE;
}

static RateBaseline *rates_append(RateTable *table, const ProcessRow *row)
{
    if (table->count == SIZE_MAX || !rates_reserve(table, table->count + 1)) {
        return NULL;
    }
    RateBaseline *entry = &table->entries[table->count++];
    entry->id         = row->id;
    entry->io         = row->io;
    entry->sample_qpc = row->sample_qpc;
    return entry;
}

static void set_row_metrics_unavailable(ProcessRow *row, DpStatus status, DWORD error)
{
    row->read_bytes_per_sec  = metric_unavailable(status, error);
    row->write_bytes_per_sec = metric_unavailable(status, error);
    row->read_ops_per_sec    = metric_unavailable(status, error);
    row->write_ops_per_sec   = metric_unavailable(status, error);
}

static BOOL counters_decreased(const ProcessIoCounters *prev, const ProcessIoCounters *curr)
{
    return curr->read_bytes < prev->read_bytes ||
           curr->write_bytes < prev->write_bytes ||
           curr->read_ops < prev->read_ops ||
           curr->write_ops < prev->write_ops;
}

BOOL rates_update(RateTable *table, ProcessRow *rows, size_t count)
{
    if (table == NULL || (rows == NULL && count > 0)) {
        return FALSE;
    }

    table->generation++;
    if (table->generation == 0) {
        for (size_t i = 0; i < table->count; ++i) {
            table->entries[i].last_seen_gen = 0;
        }
        table->generation = 1;
    }

    BOOL ok = TRUE;
    for (size_t i = 0; i < count; ++i) {
        ProcessRow *row = &rows[i];
        if (row->status != DP_STATUS_OK) {
            set_row_metrics_unavailable(row, row->status, row->error);
            continue;
        }
        if (row->io.status != DP_STATUS_OK) {
            set_row_metrics_unavailable(row, row->io.status, row->io.error);
            continue;
        }

        RateBaseline *base = rates_find(table, row->id);
        if (base != NULL) {
            base->last_seen_gen = table->generation;
            if (counters_decreased(&base->io, &row->io)) {
                /* Take a new baseline instead of reporting a negative or wrapped rate. */
                base->io         = row->io;
                base->sample_qpc = row->sample_qpc;
                set_row_metrics_unavailable(row, DP_STATUS_WAITING, ERROR_SUCCESS);
                continue;
            }
            double elapsed = clock_elapsed_seconds(&table->clock, base->sample_qpc, row->sample_qpc);
            if (elapsed > 0.0) {
                double r_bps = (double)(row->io.read_bytes - base->io.read_bytes) / elapsed;
                double w_bps = (double)(row->io.write_bytes - base->io.write_bytes) / elapsed;
                double r_ops = (double)(row->io.read_ops - base->io.read_ops) / elapsed;
                double w_ops = (double)(row->io.write_ops - base->io.write_ops) / elapsed;
                if (isfinite(r_bps) && isfinite(w_bps) && isfinite(r_ops) && isfinite(w_ops)) {
                    row->read_bytes_per_sec  = metric_ok(r_bps);
                    row->write_bytes_per_sec = metric_ok(w_bps);
                    row->read_ops_per_sec    = metric_ok(r_ops);
                    row->write_ops_per_sec   = metric_ok(w_ops);
                } else {
                    set_row_metrics_unavailable(row, DP_STATUS_QUERY_FAILED, ERROR_ARITHMETIC_OVERFLOW);
                }
                base->io         = row->io;
                base->sample_qpc = row->sample_qpc;
            } else {
                set_row_metrics_unavailable(row, DP_STATUS_WAITING, ERROR_SUCCESS);
            }
        } else {
            RateBaseline *added = rates_append(table, row);
            if (added != NULL) {
                added->last_seen_gen = table->generation;
                set_row_metrics_unavailable(row, DP_STATUS_WAITING, ERROR_SUCCESS);
            } else {
                set_row_metrics_unavailable(row, DP_STATUS_QUERY_FAILED, ERROR_OUTOFMEMORY);
                ok = FALSE;
            }
        }
    }

    size_t keep = 0;
    for (size_t i = 0; i < table->count; ++i) {
        if (table->entries[i].last_seen_gen == table->generation) {
            if (keep != i) {
                table->entries[keep] = table->entries[i];
            }
            keep++;
        }
    }
    table->count = keep;

    return ok;
}
