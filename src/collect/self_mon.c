#include "collect/self_mon.h"

#include <math.h>
#include <psapi.h>

static ULONGLONG ft_to_u64(FILETIME ft)
{
    return ((ULONGLONG)ft.dwHighDateTime << 32) | (ULONGLONG)ft.dwLowDateTime;
}

void self_monitor_init(SelfMonitor *mon)
{
    if (mon == NULL) {
        return;
    }
    ZeroMemory(mon, sizeof(*mon));
    SYSTEM_INFO si = {0};
    GetSystemInfo(&si);
    mon->logical_cpus = (si.dwNumberOfProcessors > 0) ? si.dwNumberOfProcessors : 1;
}

void self_monitor_reset(SelfMonitor *mon)
{
    if (mon == NULL) {
        return;
    }
    mon->primed         = FALSE;
    mon->prev_cpu_100ns = 0;
    mon->prev_io_bytes  = 0;
    mon->prev_qpc       = 0;
}

void self_monitor_collect(SelfMonitor *mon,
                          const MonoClock *clock,
                          double collection_sec,
                          SelfMetrics *out_metrics)
{
    if (out_metrics == NULL) {
        return;
    }
    out_metrics->cpu_pct           = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_metrics->working_set_bytes = metric_unavailable(DP_STATUS_QUERY_FAILED, ERROR_INVALID_PARAMETER);
    out_metrics->private_bytes     = metric_unavailable(DP_STATUS_QUERY_FAILED, ERROR_INVALID_PARAMETER);
    out_metrics->io_bytes_per_sec  = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_metrics->sampling_delay_ms = metric_ok((collection_sec > 0.0) ? (collection_sec * 1000.0) : 0.0);

    if (mon == NULL || clock == NULL || clock->frequency <= 0) {
        return;
    }

    HANDLE self = GetCurrentProcess();
    LONGLONG now_qpc = clock_now();

    /* Working set and private bytes */
    PROCESS_MEMORY_COUNTERS_EX pmc = {0};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(self, (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc))) {
        out_metrics->working_set_bytes = metric_ok((double)pmc.WorkingSetSize);
        out_metrics->private_bytes     = metric_ok((double)pmc.PrivateUsage);
    } else {
        DWORD err = GetLastError();
        out_metrics->working_set_bytes = metric_unavailable(DP_STATUS_QUERY_FAILED, err);
        out_metrics->private_bytes     = metric_unavailable(DP_STATUS_QUERY_FAILED, err);
    }

    /* Own CPU % (all logical processors) */
    FILETIME ft_create = {0}, ft_exit = {0}, ft_kernel = {0}, ft_user = {0};
    BOOL have_cpu = GetProcessTimes(self, &ft_create, &ft_exit, &ft_kernel, &ft_user);
    ULONGLONG curr_cpu_100ns = have_cpu ? (ft_to_u64(ft_kernel) + ft_to_u64(ft_user)) : 0;

    /* Own I/O bytes/s */
    IO_COUNTERS ioc = {0};
    BOOL have_io = GetProcessIoCounters(self, &ioc);
    ULONGLONG curr_io_bytes = have_io ? (ioc.ReadTransferCount + ioc.WriteTransferCount) : 0;

    if (mon->primed) {
        double elapsed = clock_elapsed_seconds(clock, mon->prev_qpc, now_qpc);
        if (elapsed > 0.0) {
            if (have_cpu && curr_cpu_100ns >= mon->prev_cpu_100ns) {
                double cpu_sec = (double)(curr_cpu_100ns - mon->prev_cpu_100ns) / 10000000.0;
                double pct = (cpu_sec / (elapsed * (double)mon->logical_cpus)) * 100.0;
                if (isfinite(pct) && pct >= 0.0) {
                    out_metrics->cpu_pct = metric_ok((pct > 100.0) ? 100.0 : pct);
                }
            } else if (!have_cpu) {
                out_metrics->cpu_pct = metric_unavailable(DP_STATUS_QUERY_FAILED, GetLastError());
            }
            if (have_io && curr_io_bytes >= mon->prev_io_bytes) {
                double bps = (double)(curr_io_bytes - mon->prev_io_bytes) / elapsed;
                if (isfinite(bps) && bps >= 0.0) {
                    out_metrics->io_bytes_per_sec = metric_ok(bps);
                }
            } else if (!have_io) {
                out_metrics->io_bytes_per_sec = metric_unavailable(DP_STATUS_QUERY_FAILED, GetLastError());
            }
        }
    }

    if (have_cpu) {
        mon->prev_cpu_100ns = curr_cpu_100ns;
    }
    if (have_io) {
        mon->prev_io_bytes = curr_io_bytes;
    }
    mon->prev_qpc = now_qpc;
    mon->primed   = TRUE;
}
