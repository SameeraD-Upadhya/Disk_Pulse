#ifndef DISKPULSE_CORE_CLOCK_H
#define DISKPULSE_CORE_CLOCK_H

#include <windows.h>

typedef struct MonoClock {
    LONGLONG frequency;
} MonoClock;

BOOL     clock_init(MonoClock *clk);
LONGLONG clock_now(void);
double   clock_elapsed_seconds(const MonoClock *clk, LONGLONG start, LONGLONG end);

#endif
