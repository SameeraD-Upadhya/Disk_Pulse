#include "core/types.h"

#include <stdlib.h>

DpMetric metric_ok(double value)
{
    DpMetric m;
    m.value  = value;
    m.status = DP_STATUS_OK;
    m.error  = ERROR_SUCCESS;
    return m;
}

DpMetric metric_unavailable(DpStatus status, DWORD error)
{
    DpMetric m;
    m.value  = 0.0;
    m.status = (status == DP_STATUS_OK) ? DP_STATUS_QUERY_FAILED : status;
    m.error  = error;
    return m;
}

BOOL metric_read(const DpMetric *metric, double *out_value)
{
    if (metric == NULL || out_value == NULL || metric->status != DP_STATUS_OK) {
        return FALSE;
    }
    *out_value = metric->value;
    return TRUE;
}

BOOL process_id_equal(ProcessId a, ProcessId b)
{
    return (a.pid == b.pid) && (a.creation_time == b.creation_time);
}

void process_row_destroy(ProcessRow *row)
{
    if (row == NULL) {
        return;
    }
    free(row->image_path);
    row->image_path = NULL;
}
