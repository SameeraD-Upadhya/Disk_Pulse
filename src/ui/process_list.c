#include "ui/process_list.h"

#include <commctrl.h>
#include <limits.h>
#include <strsafe.h>

enum {
    COL_NAME = 0,
    COL_PID,
    COL_READ_RATE,
    COL_WRITE_RATE,
    COL_TOTAL_RATE,
    COL_READ_OPS,
    COL_WRITE_OPS,
    COL_STATUS,
    COL_IMAGE_PATH,
    COL_COUNT
};

static const int COL_WIDTHS_96DPI[COL_COUNT] = {
    170,
    65,
    100,
    100,
    100,
    85,
    85,
    190,
    320
};

static const WCHAR *const COL_TITLES[COL_COUNT] = {
    L"Process",
    L"PID",
    L"Read Rate",
    L"Write Rate",
    L"Total Rate",
    L"Read Ops/s",
    L"Write Ops/s",
    L"Status",
    L"Image Path"
};

static const int COL_FORMATS[COL_COUNT] = {
    LVCFMT_LEFT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_LEFT,
    LVCFMT_LEFT
};

static void format_metric_status_short(DpStatus status, WCHAR *buf, size_t len)
{
    switch (status) {
    case DP_STATUS_WAITING:
        StringCchCopyW(buf, len, L"Waiting");
        break;
    case DP_STATUS_ACCESS_DENIED:
        StringCchCopyW(buf, len, L"unavailable: access denied");
        break;
    case DP_STATUS_EXITED:
        StringCchCopyW(buf, len, L"unavailable: exited");
        break;
    case DP_STATUS_QUERY_FAILED:
    default:
        StringCchCopyW(buf, len, L"unavailable: query failed");
        break;
    }
}

static void format_byte_rate_metric(const DpMetric *metric, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(metric, &val)) {
        if (val == 0.0) {
            StringCchCopyW(buf, len, L"0 B/s");
        } else {
            StringCchPrintfW(buf, len, L"%.1f B/s", val);
        }
    } else {
        format_metric_status_short(metric->status, buf, len);
    }
}

static void format_op_rate_metric(const DpMetric *metric, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(metric, &val)) {
        StringCchPrintfW(buf, len, L"%.1f", val);
    } else {
        format_metric_status_short(metric->status, buf, len);
    }
}

static void format_total_rate_metric(const DpMetric *read_metric,
                                     const DpMetric *write_metric,
                                     WCHAR *buf,
                                     size_t len)
{
    double r = 0.0;
    double w = 0.0;
    if (metric_read(read_metric, &r) && metric_read(write_metric, &w)) {
        DpMetric total = metric_ok(r + w);
        format_byte_rate_metric(&total, buf, len);
    } else if (read_metric->status != DP_STATUS_OK) {
        format_metric_status_short(read_metric->status, buf, len);
    } else {
        format_metric_status_short(write_metric->status, buf, len);
    }
}

static void format_status(DpStatus status, DWORD error, WCHAR *buf, size_t len)
{
    switch (status) {
    case DP_STATUS_OK:
        StringCchCopyW(buf, len, L"OK");
        break;
    case DP_STATUS_WAITING:
        StringCchCopyW(buf, len, L"Waiting");
        break;
    case DP_STATUS_ACCESS_DENIED:
        StringCchPrintfW(
            buf,
            len,
            L"unavailable: access denied (error %lu)",
            (unsigned long)error);
        break;
    case DP_STATUS_EXITED:
        StringCchPrintfW(
            buf,
            len,
            L"unavailable: exited (error %lu)",
            (unsigned long)error);
        break;
    case DP_STATUS_QUERY_FAILED:
    default:
        StringCchPrintfW(
            buf,
            len,
            L"unavailable: query failed (error %lu)",
            (unsigned long)error);
        break;
    }
}

BOOL process_list_view_create(ProcessListView *view,
                              HWND parent,
                              HINSTANCE instance,
                              int control_id)
{
    if (view == NULL || parent == NULL) {
        return FALSE;
    }

    view->hwnd = NULL;
    view->data = NULL;

    HWND hwnd = CreateWindowExW(
        0,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0,
        0,
        0,
        0,
        parent,
        (HMENU)(INT_PTR)control_id,
        instance,
        NULL);
    if (hwnd == NULL) {
        return FALSE;
    }

    ListView_SetExtendedListViewStyle(
        hwnd,
        LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);

    for (int col = 0; col < COL_COUNT; ++col) {
        LVCOLUMNW lvc = {0};
        lvc.mask    = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        lvc.fmt     = COL_FORMATS[col];
        lvc.cx      = COL_WIDTHS_96DPI[col];
        lvc.pszText = (LPWSTR)COL_TITLES[col];
        lvc.iSubItem = col;
        ListView_InsertColumn(hwnd, col, &lvc);
    }

    view->hwnd = hwnd;
    return TRUE;
}

void process_list_view_set_data(ProcessListView *view, const ProcessList *list)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    view->data = list;

    int count = 0;
    if (list != NULL && list->count <= (size_t)INT_MAX) {
        count = (int)list->count;
    }

    ListView_SetItemCountEx(view->hwnd, count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    InvalidateRect(view->hwnd, NULL, FALSE);
}

void process_list_view_resize(ProcessListView *view, int x, int y, int w, int h)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    MoveWindow(view->hwnd, x, y, w, h, TRUE);
}

void process_list_view_apply_dpi(ProcessListView *view, HFONT font, UINT dpi)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    if (font != NULL) {
        SendMessageW(view->hwnd, WM_SETFONT, (WPARAM)font, MAKELPARAM(TRUE, 0));
    }
    for (int col = 0; col < COL_COUNT; ++col) {
        int scaled = MulDiv(COL_WIDTHS_96DPI[col], (int)dpi, USER_DEFAULT_SCREEN_DPI);
        ListView_SetColumnWidth(view->hwnd, col, scaled);
    }
}

BOOL process_list_view_on_notify(ProcessListView *view, const NMHDR *nmhdr)
{
    if (view == NULL || nmhdr == NULL || view->hwnd == NULL) {
        return FALSE;
    }
    if (nmhdr->hwndFrom != view->hwnd || nmhdr->code != LVN_GETDISPINFOW) {
        return FALSE;
    }

    NMLVDISPINFOW *plvdi = (NMLVDISPINFOW *)nmhdr;
    if ((plvdi->item.mask & LVIF_TEXT) == 0 ||
        plvdi->item.pszText == NULL ||
        plvdi->item.cchTextMax <= 0) {
        return TRUE;
    }

    plvdi->item.pszText[0] = L'\0';

    if (view->data == NULL || plvdi->item.iItem < 0 ||
        (size_t)plvdi->item.iItem >= view->data->count) {
        return TRUE;
    }

    const ProcessRow *row = &view->data->rows[(size_t)plvdi->item.iItem];
    WCHAR *text = plvdi->item.pszText;
    size_t max_len = (size_t)plvdi->item.cchTextMax;

    switch (plvdi->item.iSubItem) {
    case COL_NAME:
        StringCchCopyW(text, max_len, row->name);
        break;
    case COL_PID:
        StringCchPrintfW(text, max_len, L"%lu", (unsigned long)row->id.pid);
        break;
    case COL_READ_RATE:
        format_byte_rate_metric(&row->read_bytes_per_sec, text, max_len);
        break;
    case COL_WRITE_RATE:
        format_byte_rate_metric(&row->write_bytes_per_sec, text, max_len);
        break;
    case COL_TOTAL_RATE:
        format_total_rate_metric(&row->read_bytes_per_sec, &row->write_bytes_per_sec, text, max_len);
        break;
    case COL_READ_OPS:
        format_op_rate_metric(&row->read_ops_per_sec, text, max_len);
        break;
    case COL_WRITE_OPS:
        format_op_rate_metric(&row->write_ops_per_sec, text, max_len);
        break;
    case COL_STATUS:
        format_status(row->status, row->error, text, max_len);
        break;
    case COL_IMAGE_PATH:
        if (row->image_path_status == DP_STATUS_OK && row->image_path != NULL) {
            StringCchCopyW(text, max_len, row->image_path);
        } else {
            format_status(row->image_path_status, row->image_path_error, text, max_len);
        }
        break;
    default:
        break;
    }

    return TRUE;
}
