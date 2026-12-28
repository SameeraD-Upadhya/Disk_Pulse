#include <windows.h>
#include <commctrl.h>
#include <stdlib.h>
#include <strsafe.h>
#include "collect/process.h"
#include "resource.h"
#include "ui/process_list.h"
#include "version.h"

#define WIDE_HELPER(s) L##s
#define WIDE(s)        WIDE_HELPER(s)

static const WCHAR MAIN_WINDOW_CLASS[] = L"DiskPulseMainWindow";
static const LONG  MIN_WIDTH_96DPI     = 640;
static const LONG  MIN_HEIGHT_96DPI    = 420;

typedef struct MainWindowState {
    ProcessList     processes;
    ProcessListView list_view;
} MainWindowState;

static LONG scale_for_dpi(LONG px, UINT dpi)
{
    return MulDiv(px, (int)dpi, USER_DEFAULT_SCREEN_DPI);
}

static void refresh_processes(HWND hwnd, MainWindowState *state)
{
    ProcessList fresh;
    process_list_init(&fresh);

    DWORD err = ERROR_SUCCESS;
    if (collect_processes(&fresh, &err)) {
        process_list_view_set_data(&state->list_view, NULL);
        process_list_destroy(&state->processes);
        state->processes = fresh;
        process_list_view_set_data(&state->list_view, &state->processes);
    } else {
        WCHAR text[128];
        StringCchPrintfW(
            text,
            128,
            L"Unable to enumerate processes (error %lu).",
            (unsigned long)err);
        MessageBoxW(hwnd, text, WIDE(DISKPULSE_NAME), MB_OK | MB_ICONWARNING);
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
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)state);

        if (!process_list_view_create(&state->list_view, hwnd, cs->hInstance, IDC_PROCESS_LIST)) {
            return -1;
        }

        refresh_processes(hwnd, state);

        RECT rc = {0};
        GetClientRect(hwnd, &rc);
        process_list_view_resize(&state->list_view, 0, 0, rc.right - rc.left, rc.bottom - rc.top);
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
            process_list_view_resize(&state->list_view, 0, 0, LOWORD(lp), HIWORD(lp));
        }
        return 0;
    case WM_NOTIFY:
        if (state != NULL && process_list_view_on_notify(&state->list_view, (const NMHDR *)lp)) {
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
                refresh_processes(hwnd, state);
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
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (state != NULL) {
            process_list_destroy(&state->processes);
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

    HWND hwnd = CreateWindowExW(
        0,
        MAIN_WINDOW_CLASS,
        WIDE(DISKPULSE_NAME),
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        960,
        640,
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
