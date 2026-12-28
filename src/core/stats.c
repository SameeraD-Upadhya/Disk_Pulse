#include "core/stats.h"

#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

static int compare_doubles(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da < db) {
        return -1;
    }
    if (da > db) {
        return 1;
    }
    return 0;
}

static DpMetric compute_median_metric(double *values, size_t count)
{
    if (values == NULL || count == 0) {
        return metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    }
    qsort(values, count, sizeof(double), compare_doubles);
    double med = (count % 2 == 1)
                     ? values[count / 2]
                     : 0.5 * (values[count / 2 - 1] + values[count / 2]);
    return metric_ok(med);
}

static BOOL push_double(double **arr, size_t *count, size_t *cap, double val)
{
    if (*count == *cap) {
        size_t new_cap = (*cap == 0) ? 64 : (*cap * 2);
        if (new_cap < *cap || new_cap > SIZE_MAX / sizeof(double)) {
            return FALSE;
        }
        double *resized = (double *)realloc(*arr, new_cap * sizeof(double));
        if (resized == NULL) {
            return FALSE;
        }
        *arr = resized;
        *cap = new_cap;
    }
    (*arr)[(*count)++] = val;
    return TRUE;
}

void stats_compute_process(Snapshot *const *snaps,
                           size_t snap_count,
                           ProcessId id,
                           ProcessStats *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->read_peak           = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_stats->read_avg            = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_stats->write_peak          = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_stats->write_avg           = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_stats->valid_read_samples  = 0;
    out_stats->valid_write_samples = 0;
    out_stats->total_samples       = snap_count;

    if (snaps == NULL || snap_count == 0) {
        return;
    }

    double r_sum = 0.0, r_peak = 0.0;
    double w_sum = 0.0, w_peak = 0.0;
    size_t r_cnt = 0, w_cnt = 0;

    for (size_t i = 0; i < snap_count; ++i) {
        const Snapshot *s = snaps[i];
        if (s == NULL) {
            continue;
        }
        for (size_t j = 0; j < s->processes.count; ++j) {
            const ProcessRow *row = &s->processes.rows[j];
            if (!process_id_equal(row->id, id)) {
                continue;
            }
            double val = 0.0;
            if (metric_read(&row->read_bytes_per_sec, &val)) {
                r_sum += val;
                if (r_cnt == 0 || val > r_peak) {
                    r_peak = val;
                }
                r_cnt++;
            }
            if (metric_read(&row->write_bytes_per_sec, &val)) {
                w_sum += val;
                if (w_cnt == 0 || val > w_peak) {
                    w_peak = val;
                }
                w_cnt++;
            }
            break;
        }
    }

    out_stats->valid_read_samples  = r_cnt;
    out_stats->valid_write_samples = w_cnt;
    if (r_cnt > 0) {
        out_stats->read_peak = metric_ok(r_peak);
        out_stats->read_avg  = metric_ok(r_sum / (double)r_cnt);
    }
    if (w_cnt > 0) {
        out_stats->write_peak = metric_ok(w_peak);
        out_stats->write_avg  = metric_ok(w_sum / (double)w_cnt);
    }
}

void stats_compute_session_medians(Snapshot *const *snaps,
                                   size_t snap_count,
                                   const WCHAR *selected_disk,
                                   SessionMedians *out_medians)
{
    if (out_medians == NULL) {
        return;
    }
    out_medians->disk_read_median  = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_medians->disk_write_median = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_medians->proc_read_median  = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
    out_medians->proc_write_median = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);

    if (snaps == NULL || snap_count == 0) {
        return;
    }

    double *dr = NULL, *dw = NULL, *pr = NULL, *pw = NULL;
    size_t dr_n = 0, dr_c = 0, dw_n = 0, dw_c = 0;
    size_t pr_n = 0, pr_c = 0, pw_n = 0, pw_c = 0;

    for (size_t i = 0; i < snap_count; ++i) {
        const Snapshot *s = snaps[i];
        if (s == NULL) {
            continue;
        }
        BOOL have_dr = FALSE, have_dw = FALSE;
        double max_dr = 0.0, max_dw = 0.0;
        for (size_t d = 0; d < s->disks.count; ++d) {
            const DiskRow *disk = &s->disks.rows[d];
            if (selected_disk != NULL && selected_disk[0] != L'\0' &&
                wcscmp(disk->instance_name, selected_disk) != 0) {
                continue;
            }
            double v = 0.0;
            if (metric_read(&disk->read_bytes_per_sec, &v)) {
                if (!have_dr || v > max_dr) {
                    max_dr = v;
                    have_dr = TRUE;
                }
            }
            if (metric_read(&disk->write_bytes_per_sec, &v)) {
                if (!have_dw || v > max_dw) {
                    max_dw = v;
                    have_dw = TRUE;
                }
            }
        }
        if (have_dr) {
            push_double(&dr, &dr_n, &dr_c, max_dr);
        }
        if (have_dw) {
            push_double(&dw, &dw_n, &dw_c, max_dw);
        }

        for (size_t p = 0; p < s->processes.count; ++p) {
            const ProcessRow *row = &s->processes.rows[p];
            double v = 0.0;
            if (metric_read(&row->read_bytes_per_sec, &v)) {
                push_double(&pr, &pr_n, &pr_c, v);
            }
            if (metric_read(&row->write_bytes_per_sec, &v)) {
                push_double(&pw, &pw_n, &pw_c, v);
            }
        }
    }

    out_medians->disk_read_median  = compute_median_metric(dr, dr_n);
    out_medians->disk_write_median = compute_median_metric(dw, dw_n);
    out_medians->proc_read_median  = compute_median_metric(pr, pr_n);
    out_medians->proc_write_median = compute_median_metric(pw, pw_n);

    free(dr);
    free(dw);
    free(pr);
    free(pw);
}
