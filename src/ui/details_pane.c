#include "ui/details_pane.h"

#include <stdlib.h>
#include <strsafe.h>
#include "ui/chart.h"
#include "ui/format.h"

static void format_creation_time_utc(ULONGLONG creation_time, WCHAR *buf, size_t len)
{
    if (creation_time == 0) {
        StringCchCopyW(buf, len, L"unavailable (access denied or not read)");
        return;
    }
    FILETIME ft;
    ft.dwLowDateTime  = (DWORD)(creation_time & 0xFFFFFFFFULL);
    ft.dwHighDateTime = (DWORD)(creation_time >> 32);
    SYSTEMTIME st = {0};
    if (FileTimeToSystemTime(&ft, &st)) {
        StringCchPrintfW(
            buf, len, L"%04u-%02u-%02u %02u:%02u:%02u UTC",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    } else {
        StringCchCopyW(buf, len, L"unavailable (invalid timestamp)");
    }
}

BOOL details_pane_create(DetailsPane *pane,
                         HWND parent,
                         HINSTANCE instance,
                         int info_id,
                         int chart_id)
{
    if (pane == NULL || parent == NULL) {
        return FALSE;
    }
    ZeroMemory(pane, sizeof(*pane));

    pane->info_hwnd = CreateWindowExW(
        0, L"STATIC",
        L"Select a process to view details, start time, peak/average rates, and timeline.",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        0, 0, 0, 0, parent, (HMENU)(INT_PTR)info_id, instance, NULL);
    if (pane->info_hwnd == NULL) {
        return FALSE;
    }

    pane->chart_hwnd = chart_create(parent, instance, chart_id);
    if (pane->chart_hwnd == NULL) {
        DestroyWindow(pane->info_hwnd);
        pane->info_hwnd = NULL;
        return FALSE;
    }

    chart_set_title(pane->chart_hwnd, L"Selected process I/O");
    chart_set_empty_text(pane->chart_hwnd, L"Select a process to plot its recorded history.");
    return TRUE;
}

void details_pane_update(DetailsPane *pane,
                         const ProcessRow *selected_row,
                         BOOL has_selection,
                         Snapshot *const *snaps,
                         size_t snap_count,
                         UINT range_sec,
                         LONGLONG qpc_freq)
{
    if (pane == NULL || pane->info_hwnd == NULL) {
        return;
    }
    chart_set_range(pane->chart_hwnd, range_sec, qpc_freq);

    if (!has_selection || selected_row == NULL) {
        SetWindowTextW(
            pane->info_hwnd,
            L"Select a process to view details, start time, peak/average rates, and timeline.");
        chart_set_empty_text(pane->chart_hwnd, L"Select a process to plot its recorded history.");
        chart_set_points(pane->chart_hwnd, NULL, 0);
        return;
    }

    WCHAR start_buf[64];
    format_creation_time_utc(selected_row->id.creation_time, start_buf, 64);

    WCHAR path_buf[MAX_PATH * 2];
    if (selected_row->image_path_status == DP_STATUS_OK && selected_row->image_path != NULL) {
        StringCchCopyW(path_buf, MAX_PATH * 2, selected_row->image_path);
    } else {
        format_metric_unavailable(selected_row->image_path_status, path_buf, MAX_PATH * 2);
    }

    ProcessStats st;
    stats_compute_process(snaps, snap_count, selected_row->id, &st);

    WCHAR rp[64], ra[64], wp[64], wa[64];
    double val = 0.0;
    if (metric_read(&st.read_peak, &val))  { format_byte_rate(val, rp, 64); } else { format_metric_unavailable(st.read_peak.status, rp, 64); }
    if (metric_read(&st.read_avg, &val))   { format_byte_rate(val, ra, 64); } else { format_metric_unavailable(st.read_avg.status, ra, 64); }
    if (metric_read(&st.write_peak, &val)) { format_byte_rate(val, wp, 64); } else { format_metric_unavailable(st.write_peak.status, wp, 64); }
    if (metric_read(&st.write_avg, &val))  { format_byte_rate(val, wa, 64); } else { format_metric_unavailable(st.write_avg.status, wa, 64); }

    WCHAR text[1024];
    StringCchPrintfW(
        text, 1024,
        L"Process: %s (PID %lu)  |  Started: %s\n"
        L"Path: %s\n"
        L"Recent Read  — Peak: %s, Avg: %s  |  Recent Write — Peak: %s, Avg: %s",
        selected_row->name,
        (unsigned long)selected_row->id.pid,
        start_buf,
        path_buf,
        rp, ra, wp, wa);
    SetWindowTextW(pane->info_hwnd, text);

    WCHAR title[128];
    StringCchPrintfW(title, 128, L"Process %s (PID %lu)", selected_row->name, (unsigned long)selected_row->id.pid);
    chart_set_title(pane->chart_hwnd, title);

    if (snaps == NULL || snap_count == 0) {
        chart_set_empty_text(pane->chart_hwnd, L"No history samples recorded yet.");
        chart_set_points(pane->chart_hwnd, NULL, 0);
        return;
    }

    ChartPoint *pts = (ChartPoint *)calloc(snap_count, sizeof(ChartPoint));
    if (pts == NULL) {
        return;
    }

    size_t first_seen = snap_count;
    size_t last_seen  = snap_count;
    BOOL prev_absent_or_truncated = FALSE;

    for (size_t i = 0; i < snap_count; ++i) {
        const Snapshot *s = snaps[i];
        pts[i].qpc        = s->mono_qpc;
        pts[i].utc        = s->utc_time;
        pts[i].gap_before = s->gap_before || prev_absent_or_truncated;

        const ProcessRow *found = NULL;
        for (size_t j = 0; j < s->processes.count; ++j) {
            if (process_id_equal(s->processes.rows[j].id, selected_row->id)) {
                found = &s->processes.rows[j];
                break;
            }
        }

        if (found != NULL) {
            double rv = 0.0, wv = 0.0;
            pts[i].read_ok   = metric_read(&found->read_bytes_per_sec, &rv);
            pts[i].read_bps  = rv;
            pts[i].write_ok  = metric_read(&found->write_bytes_per_sec, &wv);
            pts[i].write_bps = wv;
            if (first_seen == snap_count) {
                first_seen = i;
            }
            last_seen = i;
            prev_absent_or_truncated = FALSE;
        } else {
            pts[i].read_ok  = FALSE;
            pts[i].write_ok = FALSE;
            /* Truncated samples are treated as gaps, never zero. */
            prev_absent_or_truncated = s->truncated;
        }
    }

    if (first_seen < snap_count && first_seen > 0) {
        pts[first_seen].mark_start = TRUE;
    }
    if (last_seen < snap_count && last_seen + 1 < snap_count) {
        pts[last_seen].mark_exit = TRUE;
    }

    chart_set_empty_text(pane->chart_hwnd, L"No valid samples for this process in history.");
    chart_set_points(pane->chart_hwnd, pts, snap_count);
    free(pts);
}

void details_pane_resize(DetailsPane *pane, int x, int y, int w, int h, UINT dpi)
{
    if (pane == NULL) {
        return;
    }
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    int info_h = MulDiv(54, (int)dpi, USER_DEFAULT_SCREEN_DPI);
    if (info_h > h) {
        info_h = h;
    }
    if (pane->info_hwnd != NULL) {
        MoveWindow(pane->info_hwnd, x, y, w, info_h, TRUE);
    }
    if (pane->chart_hwnd != NULL) {
        MoveWindow(pane->chart_hwnd, x, y + info_h, w, (h > info_h) ? (h - info_h) : 0, TRUE);
    }
}

void details_pane_apply_dpi(DetailsPane *pane, HFONT font, UINT dpi)
{
    if (pane == NULL) {
        return;
    }
    if (font != NULL && pane->info_hwnd != NULL) {
        SendMessageW(pane->info_hwnd, WM_SETFONT, (WPARAM)font, MAKELPARAM(TRUE, 0));
    }
    if (pane->chart_hwnd != NULL) {
        chart_apply_dpi(pane->chart_hwnd, font, dpi);
    }
}
