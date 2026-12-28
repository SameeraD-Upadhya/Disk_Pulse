#ifndef DISKPULSE_CORE_TYPES_H
#define DISKPULSE_CORE_TYPES_H

#include <windows.h>

typedef enum DpStatus {
    DP_STATUS_OK = 0,
    DP_STATUS_WAITING,
    DP_STATUS_ACCESS_DENIED,
    DP_STATUS_EXITED,
    DP_STATUS_QUERY_FAILED
} DpStatus;

typedef struct DpMetric {
    double   value;
    DpStatus status;
    DWORD    error;
} DpMetric;

DpMetric metric_ok(double value);
DpMetric metric_unavailable(DpStatus status, DWORD error);
BOOL     metric_read(const DpMetric *metric, double *out_value);

#endif
