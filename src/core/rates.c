#include "core/rates.h"

#include <stdint.h>
#include <stdlib.h>

typedef struct RateBaseline {
    ProcessId         id;
    ProcessIoCounters io;
    LONGLONG          sample_qpc;
} RateBaseline;

struct RateTable {
    MonoClock     clock;
    RateBaseline *entries;
    size_t        count;
    size_t        capacity;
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

BOOL rates_update(RateTable *table, ProcessRow *rows, size_t count)
{
    if (table == NULL || (rows == NULL && count > 0)) {
        return FALSE;
    }

    BOOL ok = TRUE;
    for (size_t i = 0; i < count; ++i) {
        ProcessRow *row = &rows[i];
        if (row->status != DP_STATUS_OK || row->io.status != DP_STATUS_OK) {
            continue;
        }
        RateBaseline *base = rates_find(table, row->id);
        if (base != NULL) {
            base->io         = row->io;
            base->sample_qpc = row->sample_qpc;
        } else if (rates_append(table, row) == NULL) {
            ok = FALSE;
        }
    }
    return ok;
}
