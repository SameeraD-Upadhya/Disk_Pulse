#include <windows.h>
#include <commctrl.h>
#include <stdlib.h>
#include <strsafe.h>
#include "core/sampler.h"
#include "core/snapshot.h"
#include "resource.h"
#include "ui/disk_panel.h"
#include "ui/process_list.h"
#include "version.h"

#define WIDE_HELPER(s) L##s
#define WIDE(s)        WIDE_HELPER(s)

#define WM_APP_SNAPSHOT (WM_APP + 1)

static const WCHAR MAIN_WINDOW_CLASS[] = L"DiskPulseMainWindow";
static const LONG  MIN_WIDTH_96DPI     = 720;
static const LONG  MIN_HEIGHT_96DPI    = 480;

typedef struct MainWindowState {
    Sampler        *sampler;
    Snapshot       *current_snap;
    ProcessListView list_view;
    HWND            process_label;
    DiskPanel       disk_panel;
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

static void update_status_bar_parts(HWND sb, int width, UINT dpi)
{
    if (sb == NULL) {
        return;
    }
    int p0 = (int)scale_for_dpi(160, dpi);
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

    if (state->status_bar != NULL) {
        WCHAR buf[128];
        if (st.overload_paused) {
            StringCchCopyW(buf, 128, L"Paused (overload)");
        } else {
            StringCchPrintfW(buf, 128, L"State: %s", state_label(st.state));
        }
        SendMessageW(state->status_bar, SB_SETTEXTW, 0, (LPARAM)buf);

        StringCchPrintfW(buf, 128, L"Duration: %.1f ms", st.last_duration_ms);
        SendMessageW(state->status_bar, SB_SETTEXTW, 1, (LPARAM)buf);

        StringCchPrintfW(buf, 128, L"Samples: %llu", (unsigned long long)st.sample_count);
        SendMessageW(state->status_bar, SB_SETTEXTW, 2, (LPARAM)buf);

        StringCchPrintfW(buf, 128, L"Dropped: %llu", (unsigned long long)st.dropped_display_count);
        SendMessageW(state->status_bar, SB_SETTEXTW, 3, (LPARAM)buf);
    }

    HMENU menu = GetMenu(hwnd);
    if (menu != NULL) {
        BOOL can_start = (st.state == STATE_IDLE || st.state == STATE_STOPPED);
        BOOL can_pause = (st.state == STATE_MONITORING || st.state == STATE_PAUSED);
        BOOL can_stop  = (st.state == STATE_MONITORING || st.state == STATE_PAUSED);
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
    if (use_font != NULL && state->process_label != NULL) {
        SendMessageW(state->process_label, WM_SETFONT, (WPARAM)use_font, MAKELPARAM(TRUE, 0));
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

    int sb_h = 0;
    if (state->status_bar != NULL) {
        SendMessageW(state->status_bar, WM_SIZE, 0, 0);
        RECT sb_rc = {0};
        GetWindowRect(state->status_bar, &sb_rc);
        sb_h = sb_rc.bottom - sb_rc.top;
        update_status_bar_parts(state->status_bar, width, dpi);
    }

    int usable_h = (height > sb_h) ? (height - sb_h) : 0;
    int disk_min_h = (int)scale_for_dpi(140, dpi);
    int disk_h = (usable_h * 28) / 100;
    if (disk_h < disk_min_h) {
        disk_h = disk_min_h;
    }
    if (disk_h > usable_h / 2) {
        disk_h = usable_h / 2;
    }

    int label_h = (int)scale_for_dpi(22, dpi);
    disk_panel_resize(&state->disk_panel, 0, 0, width, disk_h, dpi);

    int proc_y = disk_h;
    if (state->process_label != NULL) {
        int lh = (proc_y + label_h <= usable_h) ? label_h : (usable_h - proc_y);
        MoveWindow(state->process_label, 0, proc_y, width, (lh > 0) ? lh : 0, TRUE);
        proc_y += (lh > 0) ? lh : 0;
    }
    process_list_view_resize(
        &state->list_view,
        0,
        proc_y,
        width,
        (usable_h > proc_y) ? (usable_h - proc_y) : 0);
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
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)state);

        if (!disk_panel_create(&state->disk_panel, hwnd, cs->hInstance, IDC_DISK_LABEL, IDC_DISK_LIST)) {
            return -1;
        }

        state->process_label = CreateWindowExW(
            0,
            L"STATIC",
            L"Process-accounted I/O (separate from physical-disk activity)",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            0, 0, 0, 0,
            hwnd,
            (HMENU)(INT_PTR)IDC_PROCESS_LABEL,
            cs->hInstance,
            NULL);

        if (!process_list_view_create(&state->list_view, hwnd, cs->hInstance, IDC_PROCESS_LIST)) {
            return -1;
        }

        state->status_bar = CreateWindowExW(
            0,
            STATUSCLASSNAMEW,
            L"",
            WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
            0, 0, 0, 0,
            hwnd,
            (HMENU)(INT_PTR)IDC_STATUS_BAR,
            cs->hInstance,
            NULL);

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
                process_list_view_set_data(&state->list_view, &snap->processes);
                disk_panel_set_data(&state->disk_panel, &snap->disks);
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
                hwnd,
                NULL,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_NOTIFY:
        if (state != NULL) {
            const NMHDR *nmhdr = (const NMHDR *)lp;
            if (disk_panel_on_notify(&state->disk_panel, nmhdr) ||
                process_list_view_on_notify(&state->list_view, nmhdr)) {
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
        case IDM_MON_START:
            handle_start_command(hwnd, state);
            return 0;
        case IDM_MON_PAUSE_RESUME:
            handle_pause_resume_command(hwnd, state);
            return 0;
        case IDM_MON_STOP:
            sampler_stop(state->sampler);
            update_status_and_menus(hwnd, state);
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
            return 0;
        case IDM_RET_5M:
            sampler_set_retention(state->sampler, 5);
            update_status_and_menus(hwnd, state);
            return 0;
        case IDM_RET_15M:
            sampler_set_retention(state->sampler, 15);
            update_status_and_menus(hwnd, state);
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

    INITCOMMONCONTROLSEX icc = {0};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
    if (!InitCommonControlsEx(&icc)) {
        return 1;
    }

    WNDCLASSEXW wc = {0};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = main_wnd_proc;
    wc.hInstance     = instance;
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
        (int)scale_for_dpi(1160, sys_dpi),
        (int)scale_for_dpi(700, sys_dpi),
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
        if (accel == NULL || !TranslateAcceleratorW(hwnd, accel, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (ret == -1) ? 1 : (int)msg.wParam;
}
