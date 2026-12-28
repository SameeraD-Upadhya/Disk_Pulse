#ifndef DISKPULSE_CORE_RATES_H
#define DISKPULSE_CORE_RATES_H

#include <stddef.h>
#include <windows.h>
#include "core/clock.h"
#include "core/types.h"

typedef struct RateTable RateTable;

RateTable *rates_create(const MonoClock *clock);
void       rates_destroy(RateTable *table);
void       rates_clear(RateTable *table);
BOOL       rates_update(RateTable *table, ProcessRow *rows, size_t count);
size_t     rates_count(const RateTable *table);

#endif
