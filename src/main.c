#include <windows.h>
#include <commctrl.h>
#include <stdlib.h>
#include <strsafe.h>
#include "collect/disk.h"
#include "collect/process.h"
#include "core/clock.h"
#include "core/rates.h"
#include "resource.h"
#include "ui/disk_panel.h"
#include "ui/process_list.h"
#include "version.h"

#define WIDE_HELPER(s) L##s
#define WIDE(s)        WIDE_HELPER(s)

static const WCHAR    MAIN_WINDOW_CLASS[] = L"DiskPulseMainWindow";
static const LONG     MIN_WIDTH_96DPI     = 640;
static const LONG     MIN_HEIGHT_96DPI    = 420;
static const UINT_PTR IDT_REFRESH_TIMER   = 1;
static const UINT     REFRESH_INTERVAL_MS = 2000;

typedef struct MainWindowState {
    ProcessList     processes;
    ProcessListView list_view;
    HWND            process_label;
    DiskCollector  *disk_collector;
    DiskList        disks;
    DiskPanel       disk_panel;
    MonoClock       clock;
    RateTable      *rates;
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
    int disk_min_h = (int)scale_for_dpi(140, dpi);
    int disk_h = (height * 28) / 100;
    if (disk_h < disk_min_h) {
        disk_h = disk_min_h;
    }
    if (disk_h > height / 2) {
        disk_h = height / 2;
    }

    int label_h = (int)scale_for_dpi(22, dpi);
    disk_panel_resize(&state->disk_panel, 0, 0, width, disk_h, dpi);

    int proc_y = disk_h;
    if (state->process_label != NULL) {
        int lh = (proc_y + label_h <= height) ? label_h : (height - proc_y);
        MoveWindow(state->process_label, 0, proc_y, width, (lh > 0) ? lh : 0, TRUE);
        proc_y += (lh > 0) ? lh : 0;
    }
    process_list_view_resize(
        &state->list_view,
        0,
        proc_y,
        width,
        (height > proc_y) ? (height - proc_y) : 0);
}

static void refresh_all(HWND hwnd, MainWindowState *state, BOOL show_errors)
{
    ProcessList fresh_procs;
    process_list_init(&fresh_procs);

    DWORD err = ERROR_SUCCESS;
    if (collect_processes(&fresh_procs, &err)) {
        rates_update(state->rates, fresh_procs.rows, fresh_procs.count);
        process_list_view_set_data(&state->list_view, NULL);
        process_list_destroy(&state->processes);
        state->processes = fresh_procs;
        process_list_view_set_data(&state->list_view, &state->processes);
    } else if (show_errors) {
        WCHAR text[128];
        StringCchPrintfW(
            text,
            128,
            L"Unable to enumerate processes (error %lu).",
            (unsigned long)err);
        MessageBoxW(hwnd, text, WIDE(DISKPULSE_NAME), MB_OK | MB_ICONWARNING);
    }

    if (state->disk_collector != NULL) {
        DiskList fresh_disks;
        disk_list_init(&fresh_disks);
        DWORD disk_err = ERROR_SUCCESS;
        if (disk_collector_collect(state->disk_collector, &fresh_disks, &disk_err)) {
            disk_panel_set_data(&state->disk_panel, NULL);
            disk_list_destroy(&state->disks);
            state->disks = fresh_disks;
            disk_panel_set_data(&state->disk_panel, &state->disks);
        }
    }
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
        process_list_init(&state->processes);
        disk_list_init(&state->disks);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)state);

        if (!clock_init(&state->clock)) {
            return -1;
        }
        state->rates = rates_create(&state->clock);
        if (state->rates == NULL) {
            return -1;
        }

        DWORD pdh_err = ERROR_SUCCESS;
        state->disk_collector = disk_collector_create(&pdh_err);

        if (!disk_panel_create(&state->disk_panel, hwnd, cs->hInstance, IDC_DISK_LABEL, IDC_DISK_LIST)) {
            return -1;
        }

        state->process_label = CreateWindowExW(
            0,
            L"STATIC",
            L"Process-accounted I/O (separate from physical-disk activity)",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            0,
            0,
            0,
            0,
            hwnd,
            (HMENU)(INT_PTR)IDC_PROCESS_LABEL,
            cs->hInstance,
            NULL);

        if (!process_list_view_create(&state->list_view, hwnd, cs->hInstance, IDC_PROCESS_LIST)) {
            return -1;
        }

        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi == 0) {
            dpi = USER_DEFAULT_SCREEN_DPI;
        }
        apply_dpi(state, dpi);

        refresh_all(hwnd, state, TRUE);
        SetTimer(hwnd, IDT_REFRESH_TIMER, REFRESH_INTERVAL_MS, NULL);

        RECT rc = {0};
        GetClientRect(hwnd, &rc);
        layout_main_window(state, rc.right - rc.left, rc.bottom - rc.top);
        return 0;
    }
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
    case WM_TIMER:
        if (wp == IDT_REFRESH_TIMER && state != NULL) {
            refresh_all(hwnd, state, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_FILE_EXIT:
            DestroyWindow(hwnd);
            return 0;
        case IDM_VIEW_REFRESH:
            if (state != NULL) {
                refresh_all(hwnd, state, TRUE);
            }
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
        KillTimer(hwnd, IDT_REFRESH_TIMER);
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (state != NULL) {
            disk_collector_destroy(state->disk_collector);
            state->disk_collector = NULL;
            disk_list_destroy(&state->disks);
            rates_destroy(state->rates);
            state->rates = NULL;
            process_list_destroy(&state->processes);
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
    icc.dwICC  = ICC_LISTVIEW_CLASSES;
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
        (int)scale_for_dpi(1120, sys_dpi),
        (int)scale_for_dpi(640, sys_dpi),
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
