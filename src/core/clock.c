#include "core/clock.h"

BOOL clock_init(MonoClock *clk)
{
    if (clk == NULL) {
        return FALSE;
    }
    LARGE_INTEGER freq = {0};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) {
        clk->frequency = 0;
        return FALSE;
    }
    clk->frequency = freq.QuadPart;
    return TRUE;
}

LONGLONG clock_now(void)
{
    LARGE_INTEGER now = {0};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

double clock_elapsed_seconds(const MonoClock *clk, LONGLONG start, LONGLONG end)
{
    if (clk == NULL || clk->frequency <= 0 || end <= start) {
        return 0.0;
    }
    return (double)((ULONGLONG)end - (ULONGLONG)start) / (double)clk->frequency;
}
