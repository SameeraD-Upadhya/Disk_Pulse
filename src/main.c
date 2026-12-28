#include <windows.h>
#include <commctrl.h>
#include <stdlib.h>
#include <strsafe.h>
#include "core/clock.h"
#include "core/ring.h"
#include "core/sampler.h"
#include "core/snapshot.h"
#include "core/stats.h"
#include "export/csv.h"
#include "resource.h"
#include "ui/chart.h"
#include "ui/details_pane.h"
#include "ui/disk_panel.h"
#include "ui/format.h"
#include "ui/process_list.h"
#include "version.h"

#define WIDE_HELPER(s) L##s
#define WIDE(s)        WIDE_HELPER(s)

#define WM_APP_SNAPSHOT (WM_APP + 1)

static const WCHAR MAIN_WINDOW_CLASS[] = L"DiskPulseMainWindow";
static const LONG  MIN_WIDTH_96DPI     = 840;
static const LONG  MIN_HEIGHT_96DPI    = 580;

typedef struct MainWindowState {
    Sampler        *sampler;
    Snapshot       *current_snap;
    MonoClock       clock;
    UINT            range_min;
    HWND            notice_label;
    HWND            btn_start;
    HWND            btn_pause;
    HWND            btn_stop;
    HWND            combo_view;
    HWND            lbl_filter;
    HWND            edit_filter;
    HWND            chk_hide;
    HWND            lbl_hidden;
    HWND            lbl_range;
    HWND            combo_range;
    DiskPanel       disk_panel;
    HWND            disk_chart;
    HWND            process_label;
    ProcessListView list_view;
    DetailsPane     details_pane;
    HWND            overhead_strip;
    HWND            status_bar;
    UINT            dpi;
    HFONT           ui_font;
} MainWindowState;

static LONG scale_for_dpi(LONG px, UINT dpi)
{
    return MulDiv(px, (int)dpi, USER_DEFAULT_SCREEN_DPI);
}

static HFONT create_ui_font_for_dpi(UINT dpi)
{
    NONCLIENTMETRICSW ncm = {0};
    ncm.cbSize = sizeof(ncm);
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
        return NULL;
    }
    return CreateFontIndirectW(&ncm.lfMessageFont);
}

static UINT effective_range_sec(const MainWindowState *state, UINT retention_min)
{
    UINT r = (state->range_min > 0) ? state->range_min : 5;
    if (retention_min > 0 && r > retention_min) {
        r = retention_min;
    }
    return r * 60u;
}

static void update_hidden_count_label(MainWindowState *state)
{
    if (state == NULL || state->lbl_hidden == NULL) {
        return;
    }
    WCHAR buf[64];
    StringCchPrintfW(
        buf, 64, L"Hidden inaccessible: %zu",
        process_list_view_hidden_count(&state->list_view));
    SetWindowTextW(state->lbl_hidden, buf);
}

static const ProcessRow *find_selected_process_row(const MainWindowState *state)
{
    if (state == NULL || state->current_snap == NULL) {
        return NULL;
    }
    ProcessId id = {0};
    if (!process_list_view_get_selected(&state->list_view, &id)) {
        return NULL;
    }
    for (size_t i = 0; i < state->current_snap->processes.count; ++i) {
        if (process_id_equal(state->current_snap->processes.rows[i].id, id)) {
            return &state->current_snap->processes.rows[i];
        }
    }
    return NULL;
}

static void update_history_views(MainWindowState *state)
{
    if (state == NULL || state->sampler == NULL) {
        return;
    }

    SamplerStatus st;
    sampler_get_status(state->sampler, &st);
    UINT range_sec = effective_range_sec(state, st.retention_min);

    Snapshot **snaps = NULL;
    size_t snap_count = 0;
    if (!sampler_copy_history(state->sampler, &snaps, &snap_count)) {
        return;
    }

    const WCHAR *sel_disk = disk_panel_get_selected(&state->disk_panel);

    /* Overlap context */
    if (state->current_snap != NULL && snap_count > 0) {
        SessionMedians medians;
        stats_compute_session_medians(snaps, snap_count, sel_disk, &medians);

        BOOL disk_above = FALSE;
        double mdr = 0.0, mdw = 0.0;
        BOOL have_mdr = metric_read(&medians.disk_read_median, &mdr);
        BOOL have_mdw = metric_read(&medians.disk_write_median, &mdw);
        for (size_t d = 0; d < state->current_snap->disks.count; ++d) {
            const DiskRow *disk = &state->current_snap->disks.rows[d];
            if (sel_disk != NULL && wcscmp(disk->instance_name, sel_disk) != 0) {
                continue;
            }
            double vr = 0.0, vw = 0.0;
            if (have_mdr && metric_read(&disk->read_bytes_per_sec, &vr) && vr > 0.0 && vr > mdr) {
                disk_above = TRUE;
            }
            if (have_mdw && metric_read(&disk->write_bytes_per_sec, &vw) && vw > 0.0 && vw > mdw) {
                disk_above = TRUE;
            }
        }
        process_list_view_set_overlap_context(&state->list_view, TRUE, disk_above, &medians);
    } else {
        process_list_view_set_overlap_context(&state->list_view, FALSE, FALSE, NULL);
    }

    /* Disk timeline chart */
    if (state->disk_chart != NULL) {
        chart_set_range(state->disk_chart, range_sec, state->clock.frequency);
        if (!st.pdh_available) {
            chart_set_title(state->disk_chart, L"Physical-disk activity");
            chart_set_empty_text(state->disk_chart, L"PDH unavailable; process monitoring continues.");
            chart_set_points(state->disk_chart, NULL, 0);
        } else {
            WCHAR title[160];
            if (sel_disk != NULL) {
                StringCchPrintfW(title, 160, L"Physical-disk: %s", sel_disk);
            } else {
                StringCchCopyW(title, 160, L"Physical-disk activity (max across disks)");
            }
            chart_set_title(state->disk_chart, title);
            chart_set_empty_text(
                state->disk_chart,
                (st.state == STATE_IDLE)
                    ? L"Idle. Click Start (F9) to begin monitoring."
                    : L"Waiting for disk samples...");

            if (snap_count > 0) {
                ChartPoint *pts = (ChartPoint *)calloc(snap_count, sizeof(ChartPoint));
                if (pts != NULL) {
                    for (size_t i = 0; i < snap_count; ++i) {
                        const Snapshot *s = snaps[i];
                        pts[i].qpc        = s->mono_qpc;
                        pts[i].utc        = s->utc_time;
                        pts[i].gap_before = s->gap_before;
                        for (size_t d = 0; d < s->disks.count; ++d) {
                            const DiskRow *disk = &s->disks.rows[d];
                            if (sel_disk != NULL && wcscmp(disk->instance_name, sel_disk) != 0) {
                                continue;
                            }
                            double v = 0.0;
                            if (metric_read(&disk->read_bytes_per_sec, &v)) {
                                if (!pts[i].read_ok || v > pts[i].read_bps) {
                                    pts[i].read_bps = v;
                                    pts[i].read_ok  = TRUE;
                                }
                            }
                            if (metric_read(&disk->write_bytes_per_sec, &v)) {
                                if (!pts[i].write_ok || v > pts[i].write_bps) {
                                    pts[i].write_bps = v;
                                    pts[i].write_ok  = TRUE;
                                }
                            }
                        }
                    }
                    chart_set_points(state->disk_chart, pts, snap_count);
                    free(pts);
                }
            } else {
                chart_set_points(state->disk_chart, NULL, 0);
            }
        }
    }

    /* Process details pane */
    const ProcessRow *sel_row = find_selected_process_row(state);
    details_pane_update(
        &state->details_pane,
        sel_row,
        (sel_row != NULL),
        snaps,
        snap_count,
        range_sec,
        state->clock.frequency);

    ring_free_copied(snaps, snap_count);
}

static void update_status_bar_parts(HWND sb, int width, UINT dpi)
{
    if (sb == NULL) {
        return;
    }
    int p0 = (int)scale_for_dpi(170, dpi);
    int p1 = p0 + (int)scale_for_dpi(160, dpi);
    int p2 = p1 + (int)scale_for_dpi(150, dpi);
    int parts[4] = { p0, p1, p2, -1 };
    if (width < p2 + 120) {
        parts[0] = width / 4;
        parts[1] = width / 2;
        parts[2] = (width * 3) / 4;
        parts[3] = -1;
    }
    SendMessageW(sb, SB_SETPARTS, 4, (LPARAM)parts);
}

static void update_status_and_menus(HWND hwnd, MainWindowState *state)
{
    if (state == NULL || state->sampler == NULL) {
        return;
    }
    SamplerStatus st;
    sampler_get_status(state->sampler, &st);

    disk_panel_set_pdh_status(&state->disk_panel, st.pdh_available, st.pdh_error);

    if (state->overhead_strip != NULL) {
        if (st.overload_paused && st.error_msg[0] != L'\0') {
            SetWindowTextW(state->overhead_strip, st.error_msg);
        } else if (state->current_snap != NULL) {
            const SelfMetrics *sm = &state->current_snap->self;
            WCHAR cpu[32], ws[48], priv[48], io[48], delay[32], line[256];
            double v = 0.0;
            if (metric_read(&sm->cpu_pct, &v)) { StringCchPrintfW(cpu, 32, L"%.2f%%", v); } else { StringCchCopyW(cpu, 32, L"Waiting"); }
            if (metric_read(&sm->working_set_bytes, &v)) { StringCchPrintfW(ws, 48, L"%.1f MB", v / (1024.0 * 1024.0)); } else { StringCchCopyW(ws, 48, L"unavailable"); }
            if (metric_read(&sm->private_bytes, &v)) { StringCchPrintfW(priv, 48, L"%.1f MB", v / (1024.0 * 1024.0)); } else { StringCchCopyW(priv, 48, L"unavailable"); }
            if (metric_read(&sm->io_bytes_per_sec, &v)) { format_byte_rate(v, io, 48); } else { StringCchCopyW(io, 48, L"Waiting"); }
            if (metric_read(&sm->sampling_delay_ms, &v)) { StringCchPrintfW(delay, 32, L"%.1f ms", v); } else { StringCchCopyW(delay, 32, L"unavailable"); }
            StringCchPrintfW(line, 256, L"Self: CPU %s  |  WS %s  |  Private %s  |  Own I/O %s  |  Sampling delay %s", cpu, ws, priv, io, delay);
            SetWindowTextW(state->overhead_strip, line);
        } else {
            SetWindowTextW(state->overhead_strip, L"Self: CPU --  |  WS --  |  Private --  |  Own I/O --  |  Sampling delay --");
        }
    }

    if (state->process_label != NULL) {
        if (st.state == STATE_IDLE) {
            SetWindowTextW(state->process_label, L"Process-accounted I/O — Idle (press Start / F9 to begin monitoring)");
        } else if (state->current_snap != NULL && state->list_view.visible_count == 0) {
            SetWindowTextW(state->process_label, L"Process-accounted I/O — No processes match the current filter");
        } else {
            SetWindowTextW(state->process_label, L"Process-accounted I/O (includes cached, network, and device I/O; separate from physical-disk activity)");
        }
    }

    if (state->status_bar != NULL) {
        WCHAR buf[256];
        if (st.overload_paused) {
            StringCchCopyW(buf, 256, L"Paused (overload)");
        } else {
            StringCchPrintfW(buf, 256, L"State: %s", state_label(st.state));
        }
        SendMessageW(state->status_bar, SB_SETTEXTW, 0, (LPARAM)buf);

        StringCchPrintfW(buf, 256, L"Duration: %.1f ms", st.last_duration_ms);
        SendMessageW(state->status_bar, SB_SETTEXTW, 1, (LPARAM)buf);

        StringCchPrintfW(buf, 256, L"Samples: %llu", (unsigned long long)st.sample_count);
        SendMessageW(state->status_bar, SB_SETTEXTW, 2, (LPARAM)buf);

        StringCchPrintfW(buf, 256, L"Dropped: %llu", (unsigned long long)st.dropped_display_count);
        SendMessageW(state->status_bar, SB_SETTEXTW, 3, (LPARAM)buf);
    }

    BOOL can_start = (st.state == STATE_IDLE || st.state == STATE_STOPPED);
    BOOL can_pause = (st.state == STATE_MONITORING || st.state == STATE_PAUSED);
    BOOL can_stop  = (st.state == STATE_MONITORING || st.state == STATE_PAUSED);

    if (state->btn_start != NULL) { EnableWindow(state->btn_start, can_start); }
    if (state->btn_pause != NULL) {
        EnableWindow(state->btn_pause, can_pause);
        SetWindowTextW(state->btn_pause, (st.state == STATE_PAUSED) ? L"Resume" : L"Pause");
    }
    if (state->btn_stop != NULL) { EnableWindow(state->btn_stop, can_stop); }

    HMENU menu = GetMenu(hwnd);
    if (menu != NULL) {
        EnableMenuItem(menu, IDM_MON_START, MF_BYCOMMAND | (can_start ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_MON_PAUSE_RESUME, MF_BYCOMMAND | (can_pause ? MF_ENABLED : MF_GRAYED));
        EnableMenuItem(menu, IDM_MON_STOP, MF_BYCOMMAND | (can_stop ? MF_ENABLED : MF_GRAYED));

        CheckMenuItem(menu, IDM_INT_1S, MF_BYCOMMAND | ((st.interval_sec == 1) ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_INT_2S, MF_BYCOMMAND | ((st.interval_sec == 2) ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_INT_5S, MF_BYCOMMAND | ((st.interval_sec == 5) ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_RET_1M, MF_BYCOMMAND | ((st.retention_min == 1) ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_RET_5M, MF_BYCOMMAND | ((st.retention_min == 5) ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(menu, IDM_RET_15M, MF_BYCOMMAND | ((st.retention_min == 15) ? MF_CHECKED : MF_UNCHECKED));
    }
}

static void apply_dpi(MainWindowState *state, UINT dpi)
{
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    HFONT new_font = create_ui_font_for_dpi(dpi);
    HFONT use_font = (new_font != NULL) ? new_font : state->ui_font;

    process_list_view_apply_dpi(&state->list_view, use_font, dpi);
    disk_panel_apply_dpi(&state->disk_panel, use_font, dpi);
    chart_apply_dpi(state->disk_chart, use_font, dpi);
    details_pane_apply_dpi(&state->details_pane, use_font, dpi);

    HWND controls[] = {
        state->notice_label, state->btn_start, state->btn_pause, state->btn_stop,
        state->combo_view, state->lbl_filter, state->edit_filter,
        state->chk_hide, state->lbl_hidden, state->lbl_range, state->combo_range,
        state->process_label, state->overhead_strip
    };
    if (use_font != NULL) {
        for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
            if (controls[i] != NULL) {
                SendMessageW(controls[i], WM_SETFONT, (WPARAM)use_font, MAKELPARAM(TRUE, 0));
            }
        }
    }

    if (new_font != NULL) {
        if (state->ui_font != NULL) {
            DeleteObject(state->ui_font);
        }
        state->ui_font = new_font;
    }
    state->dpi = dpi;
}

static void layout_main_window(MainWindowState *state, int width, int height)
{
    UINT dpi = (state->dpi != 0) ? state->dpi : USER_DEFAULT_SCREEN_DPI;
    int pad = (int)scale_for_dpi(6, dpi);
    int notice_h = (int)scale_for_dpi(20, dpi);
    int bar_h = (int)scale_for_dpi(24, dpi);
    int label_h = (int)scale_for_dpi(20, dpi);

    int sb_h = 0;
    if (state->status_bar != NULL) {
        SendMessageW(state->status_bar, WM_SIZE, 0, 0);
        RECT sb_rc = {0};
        GetWindowRect(state->status_bar, &sb_rc);
        sb_h = sb_rc.bottom - sb_rc.top;
        update_status_bar_parts(state->status_bar, width, dpi);
    }
    int ov_h = (int)scale_for_dpi(20, dpi);
    int bottom_chrome = sb_h + ov_h;
    if (state->overhead_strip != NULL) {
        MoveWindow(
            state->overhead_strip,
            pad,
            (height > bottom_chrome) ? (height - bottom_chrome) : 0,
            (width > pad * 2) ? (width - pad * 2) : 0,
            ov_h,
            TRUE);
    }

    int y = 0;
    if (state->notice_label != NULL) {
        MoveWindow(state->notice_label, pad, y, (width > pad * 2) ? (width - pad * 2) : 0, notice_h, TRUE);
        y += notice_h;
    }

    int x = pad;
    int bw = (int)scale_for_dpi(66, dpi);
    int tb_y = y + (int)scale_for_dpi(3, dpi);
    if (state->btn_start != NULL) { MoveWindow(state->btn_start, x, tb_y, bw, bar_h, TRUE); x += bw + pad; }
    if (state->btn_pause != NULL) { MoveWindow(state->btn_pause, x, tb_y, bw, bar_h, TRUE); x += bw + pad; }
    if (state->btn_stop  != NULL) { MoveWindow(state->btn_stop,  x, tb_y, bw, bar_h, TRUE); x += bw + pad * 2; }
    int cw = (int)scale_for_dpi(110, dpi);
    if (state->combo_view != NULL) { MoveWindow(state->combo_view, x, tb_y, cw, bar_h * 4, TRUE); x += cw + pad; }
    int rw = (int)scale_for_dpi(44, dpi);
    if (state->lbl_range != NULL) { MoveWindow(state->lbl_range, x, tb_y, rw, bar_h, TRUE); x += rw + 2; }
    int rcw = (int)scale_for_dpi(68, dpi);
    if (state->combo_range != NULL) { MoveWindow(state->combo_range, x, tb_y, rcw, bar_h * 4, TRUE); x += rcw + pad; }
    int fw = (int)scale_for_dpi(38, dpi);
    if (state->lbl_filter != NULL) { MoveWindow(state->lbl_filter, x, tb_y, fw, bar_h, TRUE); x += fw + 2; }
    int ew = (int)scale_for_dpi(130, dpi);
    if (state->edit_filter != NULL) { MoveWindow(state->edit_filter, x, tb_y, ew, bar_h, TRUE); x += ew + pad; }
    int chw = (int)scale_for_dpi(125, dpi);
    if (state->chk_hide != NULL) { MoveWindow(state->chk_hide, x, tb_y, chw, bar_h, TRUE); x += chw + pad; }
    if (state->lbl_hidden != NULL) {
        MoveWindow(state->lbl_hidden, x, tb_y, (width > x + pad) ? (width - x - pad) : 0, bar_h, TRUE);
    }
    y += bar_h + (int)scale_for_dpi(7, dpi);

    int usable_h = (height - bottom_chrome > y) ? (height - bottom_chrome - y) : 0;
    int top_h = (usable_h * 34) / 100;
    int min_top = (int)scale_for_dpi(150, dpi);
    if (top_h < min_top) {
        top_h = min_top;
    }
    if (top_h > usable_h / 2) {
        top_h = usable_h / 2;
    }

    int left_w = (width * 56) / 100;
    int right_x = left_w + pad;
    int right_w = (width > right_x) ? (width - right_x) : 0;

    disk_panel_resize(&state->disk_panel, 0, y, left_w, top_h, dpi);
    if (state->disk_chart != NULL) {
        MoveWindow(state->disk_chart, right_x, y, right_w, top_h, TRUE);
    }

    int bot_y = y + top_h + pad;
    int bot_h = (height - bottom_chrome > bot_y) ? (height - bottom_chrome - bot_y) : 0;
    int det_h = (bot_h * 34) / 100;
    int min_det = (int)scale_for_dpi(130, dpi);
    if (det_h < min_det) {
        det_h = min_det;
    }
    if (det_h > bot_h / 2) {
        det_h = bot_h / 2;
    }
    int list_area_h = (bot_h > det_h) ? (bot_h - det_h) : 0;

    if (state->process_label != NULL) {
        int lh = (list_area_h >= label_h) ? label_h : list_area_h;
        MoveWindow(state->process_label, pad, bot_y, (width > pad * 2) ? (width - pad * 2) : 0, lh, TRUE);
        bot_y += lh;
        list_area_h -= lh;
    }
    process_list_view_resize(&state->list_view, 0, bot_y, width, list_area_h);
    details_pane_resize(&state->details_pane, pad, bot_y + list_area_h + 2, (width > pad * 2) ? (width - pad * 2) : 0, (det_h > 2) ? (det_h - 2) : 0, dpi);
}

static void handle_start_command(HWND hwnd, MainWindowState *state)
{
    SamplerStatus st;
    sampler_get_status(state->sampler, &st);

    BOOL clear = FALSE;
    if (st.state == STATE_STOPPED && st.history_count > 0) {
        int answer = MessageBoxW(
            hwnd,
            L"Starting a new session will clear the existing history. Continue?",
            WIDE(DISKPULSE_NAME),
            MB_YESNO | MB_ICONQUESTION);
        if (answer != IDYES) {
            return;
        }
        clear = TRUE;
    }
    sampler_start(state->sampler, clear);
    update_status_and_menus(hwnd, state);
}

static void handle_pause_resume_command(HWND hwnd, MainWindowState *state)
{
    SamplerStatus st;
    sampler_get_status(state->sampler, &st);
    if (st.state == STATE_MONITORING) {
        sampler_pause(state->sampler);
    } else if (st.state == STATE_PAUSED) {
        sampler_resume(state->sampler);
    }
    update_status_and_menus(hwnd, state);
}

static INT_PTR CALLBACK about_dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG:
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, LOWORD(wp));
            return TRUE;
        }
        return FALSE;
    default:
        return FALSE;
    }
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    MainWindowState *state = (MainWindowState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_CREATE: {
        const CREATESTRUCTW *cs = (const CREATESTRUCTW *)lp;
        state = (MainWindowState *)calloc(1, sizeof(MainWindowState));
        if (state == NULL) {
            return -1;
        }
        state->range_min = 5;
        clock_init(&state->clock);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)state);

        state->notice_label = CreateWindowExW(
            0, L"STATIC",
            L"Notice: Process-accounted I/O and physical-disk activity are separate measurements. DiskPulse shows temporal overlap only, never causation.",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_NOTICE_LABEL, cs->hInstance, NULL);

        state->btn_start = CreateWindowExW(
            0, L"BUTTON", L"Start",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_START, cs->hInstance, NULL);
        state->btn_pause = CreateWindowExW(
            0, L"BUTTON", L"Pause",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_PAUSE, cs->hInstance, NULL);
        state->btn_stop = CreateWindowExW(
            0, L"BUTTON", L"Stop",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_BTN_STOP, cs->hInstance, NULL);

        state->combo_view = CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_COMBO_VIEW, cs->hInstance, NULL);
        SendMessageW(state->combo_view, CB_ADDSTRING, 0, (LPARAM)L"All processes");
        SendMessageW(state->combo_view, CB_ADDSTRING, 0, (LPARAM)L"Top writers");
        SendMessageW(state->combo_view, CB_ADDSTRING, 0, (LPARAM)L"Top readers");
        SendMessageW(state->combo_view, CB_SETCURSEL, 0, 0);

        state->lbl_range = CreateWindowExW(
            0, L"STATIC", L"Range:",
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_RANGE, cs->hInstance, NULL);
        state->combo_range = CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_COMBO_RANGE, cs->hInstance, NULL);
        SendMessageW(state->combo_range, CB_ADDSTRING, 0, (LPARAM)L"1 min");
        SendMessageW(state->combo_range, CB_ADDSTRING, 0, (LPARAM)L"5 min");
        SendMessageW(state->combo_range, CB_ADDSTRING, 0, (LPARAM)L"15 min");
        SendMessageW(state->combo_range, CB_SETCURSEL, 1, 0);

        state->lbl_filter = CreateWindowExW(
            0, L"STATIC", L"Filter:",
            WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_FILTER, cs->hInstance, NULL);
        state->edit_filter = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_EDIT_FILTER, cs->hInstance, NULL);

        state->chk_hide = CreateWindowExW(
            0, L"BUTTON", L"Hide inaccessible",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_CHK_HIDE_INACC, cs->hInstance, NULL);
        state->lbl_hidden = CreateWindowExW(
            0, L"STATIC", L"Hidden inaccessible: 0",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_LBL_HIDDEN_COUNT, cs->hInstance, NULL);

        if (!disk_panel_create(&state->disk_panel, hwnd, cs->hInstance, IDC_DISK_LABEL, IDC_DISK_LIST)) {
            return -1;
        }
        state->disk_chart = chart_create(hwnd, cs->hInstance, IDC_DISK_CHART);
        chart_set_title(state->disk_chart, L"Physical-disk activity");

        state->process_label = CreateWindowExW(
            0, L"STATIC",
            L"Process-accounted I/O (includes cached, network, and device I/O; separate from physical-disk activity)",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_PROCESS_LABEL, cs->hInstance, NULL);

        if (!process_list_view_create(&state->list_view, hwnd, cs->hInstance, IDC_PROCESS_LIST)) {
            return -1;
        }

        if (!details_pane_create(&state->details_pane, hwnd, cs->hInstance, IDC_DETAILS_INFO, IDC_DETAILS_CHART)) {
            return -1;
        }

        state->overhead_strip = CreateWindowExW(
            0, L"STATIC",
            L"Self: CPU --  |  WS --  |  Private --  |  Own I/O --  |  Sampling delay --",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_OVERHEAD_STRIP, cs->hInstance, NULL);

        state->status_bar = CreateWindowExW(
            0, STATUSCLASSNAMEW, L"",
            WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDC_STATUS_BAR, cs->hInstance, NULL);

        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi == 0) {
            dpi = USER_DEFAULT_SCREEN_DPI;
        }
        apply_dpi(state, dpi);

        state->sampler = sampler_create(hwnd, WM_APP_SNAPSHOT);
        if (state->sampler == NULL) {
            MessageBoxW(hwnd, L"Failed to initialize sampling engine.", WIDE(DISKPULSE_NAME), MB_OK | MB_ICONERROR);
            return -1;
        }

        RECT rc = {0};
        GetClientRect(hwnd, &rc);
        layout_main_window(state, rc.right - rc.left, rc.bottom - rc.top);
        update_status_and_menus(hwnd, state);
        update_history_views(state);
        return 0;
    }
    case WM_APP_SNAPSHOT:
        if (state != NULL && state->sampler != NULL) {
            Snapshot *snap = sampler_take_latest(state->sampler);
            if (snap != NULL) {
                process_list_view_set_data(&state->list_view, NULL);
                disk_panel_set_data(&state->disk_panel, NULL);
                snapshot_destroy(state->current_snap);
                state->current_snap = snap;
                update_history_views(state);
                process_list_view_set_data(&state->list_view, &snap->processes);
                disk_panel_set_data(&state->disk_panel, &snap->disks);
                update_hidden_count_label(state);
            }
            update_status_and_menus(hwnd, state);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi == 0) {
            dpi = USER_DEFAULT_SCREEN_DPI;
        }
        mmi->ptMinTrackSize.x = scale_for_dpi(MIN_WIDTH_96DPI, dpi);
        mmi->ptMinTrackSize.y = scale_for_dpi(MIN_HEIGHT_96DPI, dpi);
        return 0;
    }
    case WM_SIZE:
        if (state != NULL) {
            layout_main_window(state, LOWORD(lp), HIWORD(lp));
        }
        return 0;
    case WM_DPICHANGED:
        if (state != NULL) {
            UINT new_dpi = HIWORD(wp);
            const RECT *suggested = (const RECT *)lp;
            apply_dpi(state, new_dpi);
            SetWindowPos(
                hwnd, NULL,
                suggested->left, suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_SYSCOLORCHANGE:
        if (state != NULL) {
            if (state->disk_chart != NULL) {
                SendMessageW(state->disk_chart, WM_SYSCOLORCHANGE, wp, lp);
            }
            if (state->details_pane.chart_hwnd != NULL) {
                SendMessageW(state->details_pane.chart_hwnd, WM_SYSCOLORCHANGE, wp, lp);
            }
        }
        return 0;
    case WM_POWERBROADCAST:
        if (state != NULL && state->sampler != NULL &&
            (wp == PBT_APMSUSPEND || wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)) {
            sampler_request_rebaseline(state->sampler);
        }
        return TRUE;
    case WM_NOTIFY:
        if (state != NULL) {
            const NMHDR *nmhdr = (const NMHDR *)lp;
            BOOL disk_sel_changed = FALSE;
            if (disk_panel_on_notify(&state->disk_panel, nmhdr, &disk_sel_changed)) {
                if (disk_sel_changed) {
                    update_history_views(state);
                    InvalidateRect(state->list_view.hwnd, NULL, FALSE);
                }
                return 0;
            }
            BOOL proc_sel_changed = FALSE;
            if (process_list_view_on_notify(&state->list_view, nmhdr, &proc_sel_changed)) {
                if (proc_sel_changed) {
                    update_history_views(state);
                }
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_COMMAND:
        if (state == NULL) {
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        switch (LOWORD(wp)) {
        case IDM_FILE_EXIT:
            DestroyWindow(hwnd);
            return 0;
        case IDM_FILE_EXPORT: {
            Snapshot **snaps = NULL;
            size_t snap_count = 0;
            if (sampler_copy_history(state->sampler, &snaps, &snap_count)) {
                export_write_csv_with_prompts(
                    hwnd,
                    snaps,
                    snap_count,
                    (state->current_snap != NULL) ? &state->current_snap->disks : NULL);
                ring_free_copied(snaps, snap_count);
            } else {
                MessageBoxW(hwnd, L"Unable to copy session history for export.", WIDE(DISKPULSE_NAME), MB_OK | MB_ICONERROR);
            }
            return 0;
        }
        case IDC_BTN_START:
        case IDM_MON_START:
            handle_start_command(hwnd, state);
            return 0;
        case IDC_BTN_PAUSE:
        case IDM_MON_PAUSE_RESUME:
            handle_pause_resume_command(hwnd, state);
            return 0;
        case IDC_BTN_STOP:
        case IDM_MON_STOP:
            sampler_stop(state->sampler);
            update_status_and_menus(hwnd, state);
            return 0;
        case IDC_COMBO_VIEW:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW(state->combo_view, CB_GETCURSEL, 0, 0);
                process_list_view_set_mode(
                    &state->list_view,
                    (sel == 1) ? VIEW_TOP_WRITERS : (sel == 2) ? VIEW_TOP_READERS : VIEW_ALL);
                update_hidden_count_label(state);
            }
            return 0;
        case IDC_COMBO_RANGE:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                int sel = (int)SendMessageW(state->combo_range, CB_GETCURSEL, 0, 0);
                state->range_min = (sel == 0) ? 1u : (sel == 2) ? 15u : 5u;
                update_history_views(state);
            }
            return 0;
        case IDC_EDIT_FILTER:
            if (HIWORD(wp) == EN_CHANGE) {
                WCHAR buf[128] = {0};
                GetWindowTextW(state->edit_filter, buf, 128);
                process_list_view_set_filter(&state->list_view, buf);
                update_hidden_count_label(state);
            }
            return 0;
        case IDC_CHK_HIDE_INACC:
            if (HIWORD(wp) == BN_CLICKED) {
                BOOL hide = (SendMessageW(state->chk_hide, BM_GETCHECK, 0, 0) == BST_CHECKED);
                process_list_view_set_hide_inaccessible(&state->list_view, hide);
                update_hidden_count_label(state);
            }
            return 0;
        case IDM_FOCUS_FILTER:
            if (state->edit_filter != NULL) {
                SetFocus(state->edit_filter);
                SendMessageW(state->edit_filter, EM_SETSEL, 0, -1);
            }
            return 0;
        case IDM_INT_1S:
            sampler_set_interval(state->sampler, 1);
            update_status_and_menus(hwnd, state);
            return 0;
        case IDM_INT_2S:
            sampler_set_interval(state->sampler, 2);
            update_status_and_menus(hwnd, state);
            return 0;
        case IDM_INT_5S:
            sampler_set_interval(state->sampler, 5);
            update_status_and_menus(hwnd, state);
            return 0;
        case IDM_RET_1M:
            sampler_set_retention(state->sampler, 1);
            update_status_and_menus(hwnd, state);
            update_history_views(state);
            return 0;
        case IDM_RET_5M:
            sampler_set_retention(state->sampler, 5);
            update_status_and_menus(hwnd, state);
            update_history_views(state);
            return 0;
        case IDM_RET_15M:
            sampler_set_retention(state->sampler, 15);
            update_status_and_menus(hwnd, state);
            update_history_views(state);
            return 0;
        case IDM_VIEW_REFRESH:
            sampler_request_rebaseline(state->sampler);
            return 0;
        case IDM_HELP_ABOUT:
            DialogBoxW(GetModuleHandleW(NULL),
                       MAKEINTRESOURCEW(IDD_ABOUT),
                       hwnd,
                       about_dlg_proc);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    case WM_DESTROY:
        if (state != NULL && state->sampler != NULL) {
            sampler_destroy(state->sampler);
            state->sampler = NULL;
        }
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (state != NULL) {
            sampler_destroy(state->sampler);
            state->sampler = NULL;
            process_list_view_set_data(&state->list_view, NULL);
            process_list_view_destroy(&state->list_view);
            disk_panel_set_data(&state->disk_panel, NULL);
            snapshot_destroy(state->current_snap);
            state->current_snap = NULL;
            if (state->ui_font != NULL) {
                DeleteObject(state->ui_font);
                state->ui_font = NULL;
            }
            free(state);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI wWinMain(HINSTANCE instance,
                    HINSTANCE prev_instance,
                    PWSTR cmd_line,
                    int show_cmd)
{
    (void)prev_instance;
    (void)cmd_line;

    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BOOL com_init = SUCCEEDED(com_hr);

    INITCOMMONCONTROLSEX icc = {0};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
    if (!InitCommonControlsEx(&icc)) {
        return 1;
    }

    if (!chart_register_class(instance)) {
        return 1;
    }

    WNDCLASSEXW wc = {0};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = main_wnd_proc;
    wc.hInstance     = instance;
    wc.hIcon         = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm       = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszMenuName  = MAKEINTRESOURCEW(IDR_MAIN_MENU);
    wc.lpszClassName = MAIN_WINDOW_CLASS;

    if (RegisterClassExW(&wc) == 0) {
        return 1;
    }

    UINT sys_dpi = GetDpiForSystem();
    if (sys_dpi == 0) {
        sys_dpi = USER_DEFAULT_SCREEN_DPI;
    }

    HWND hwnd = CreateWindowExW(
        0,
        MAIN_WINDOW_CLASS,
        WIDE(DISKPULSE_NAME),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        (int)scale_for_dpi(1280, sys_dpi),
        (int)scale_for_dpi(780, sys_dpi),
        NULL,
        NULL,
        instance,
        NULL);
    if (hwnd == NULL) {
        return 1;
    }

    ShowWindow(hwnd, show_cmd);
    UpdateWindow(hwnd);

    HACCEL accel = LoadAcceleratorsW(instance, MAKEINTRESOURCEW(IDR_MAIN_ACCEL));

    MSG msg;
    BOOL ret;
    while ((ret = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        if ((accel == NULL || !TranslateAcceleratorW(hwnd, accel, &msg)) &&
            !IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    int exit_code = (ret == -1) ? 1 : (int)msg.wParam;
    if (com_init) {
        CoUninitialize();
    }
    return exit_code;
}
