#include "ui/disk_panel.h"

#include <commctrl.h>
#include <limits.h>
#include <strsafe.h>
#include "ui/format.h"

enum {
    DISK_COL_NAME = 0,
    DISK_COL_READ_RATE,
    DISK_COL_WRITE_RATE,
    DISK_COL_READ_OPS,
    DISK_COL_WRITE_OPS,
    DISK_COL_READ_LATENCY,
    DISK_COL_WRITE_LATENCY,
    DISK_COL_QUEUE,
    DISK_COL_COUNT
};

static const int DISK_COL_WIDTHS_96DPI[DISK_COL_COUNT] = {
    170,
    100,
    100,
    85,
    85,
    100,
    100,
    70
};

static const WCHAR *const DISK_COL_TITLES[DISK_COL_COUNT] = {
    L"Disk",
    L"Read Rate",
    L"Write Rate",
    L"Reads/s",
    L"Writes/s",
    L"Read Latency",
    L"Write Latency",
    L"Queue"
};

static const int DISK_COL_FORMATS[DISK_COL_COUNT] = {
    LVCFMT_LEFT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT,
    LVCFMT_RIGHT
};

static const int LABEL_HEIGHT_96DPI = 22;

BOOL disk_panel_create(DiskPanel *panel,
                       HWND parent,
                       HINSTANCE instance,
                       int label_id,
                       int list_id)
{
    if (panel == NULL || parent == NULL) {
        return FALSE;
    }

    panel->label_hwnd = NULL;
    panel->list_hwnd  = NULL;
    panel->data       = NULL;

    HWND label = CreateWindowExW(
        0,
        L"STATIC",
        L"Physical-disk activity (separate from process-accounted I/O)",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        0,
        0,
        0,
        0,
        parent,
        (HMENU)(INT_PTR)label_id,
        instance,
        NULL);
    if (label == NULL) {
        return FALSE;
    }

    HWND list = CreateWindowExW(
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
        (HMENU)(INT_PTR)list_id,
        instance,
        NULL);
    if (list == NULL) {
        DestroyWindow(label);
        return FALSE;
    }

    ListView_SetExtendedListViewStyle(
        list,
        LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);

    for (int col = 0; col < DISK_COL_COUNT; ++col) {
        LVCOLUMNW lvc = {0};
        lvc.mask     = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        lvc.fmt      = DISK_COL_FORMATS[col];
        lvc.cx       = DISK_COL_WIDTHS_96DPI[col];
        lvc.pszText  = (LPWSTR)DISK_COL_TITLES[col];
        lvc.iSubItem = col;
        ListView_InsertColumn(list, col, &lvc);
    }

    panel->label_hwnd = label;
    panel->list_hwnd  = list;
    return TRUE;
}

void disk_panel_set_data(DiskPanel *panel, const DiskList *list)
{
    if (panel == NULL || panel->list_hwnd == NULL) {
        return;
    }
    panel->data = list;

    int count = 0;
    if (list != NULL && list->count <= (size_t)INT_MAX) {
        count = (int)list->count;
    }

    ListView_SetItemCountEx(panel->list_hwnd, count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    InvalidateRect(panel->list_hwnd, NULL, FALSE);
}

void disk_panel_resize(DiskPanel *panel, int x, int y, int w, int h, UINT dpi)
{
    if (panel == NULL || panel->list_hwnd == NULL) {
        return;
    }
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    int label_h = MulDiv(LABEL_HEIGHT_96DPI, (int)dpi, USER_DEFAULT_SCREEN_DPI);
    if (label_h > h) {
        label_h = h;
    }
    if (panel->label_hwnd != NULL) {
        MoveWindow(panel->label_hwnd, x, y, w, label_h, TRUE);
    }
    MoveWindow(panel->list_hwnd, x, y + label_h, w, (h > label_h) ? (h - label_h) : 0, TRUE);
}

void disk_panel_apply_dpi(DiskPanel *panel, HFONT font, UINT dpi)
{
    if (panel == NULL || panel->list_hwnd == NULL) {
        return;
    }
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    if (font != NULL) {
        if (panel->label_hwnd != NULL) {
            SendMessageW(panel->label_hwnd, WM_SETFONT, (WPARAM)font, MAKELPARAM(TRUE, 0));
        }
        SendMessageW(panel->list_hwnd, WM_SETFONT, (WPARAM)font, MAKELPARAM(TRUE, 0));
    }
    for (int col = 0; col < DISK_COL_COUNT; ++col) {
        int scaled = MulDiv(DISK_COL_WIDTHS_96DPI[col], (int)dpi, USER_DEFAULT_SCREEN_DPI);
        ListView_SetColumnWidth(panel->list_hwnd, col, scaled);
    }
}

static void format_disk_name(const DiskRow *row, WCHAR *buf, size_t len)
{
    if (row->has_disk_number) {
        if (row->drive_letters[0] != L'\0') {
            StringCchPrintfW(
                buf, len, L"Disk %lu (%s)", (unsigned long)row->disk_number, row->drive_letters);
        } else {
            StringCchPrintfW(
                buf, len, L"Disk %lu (no drive letters)", (unsigned long)row->disk_number);
        }
    } else {
        StringCchCopyW(buf, len, row->instance_name);
    }
}

static void format_disk_metric_byte_rate(const DpMetric *m, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(m, &val)) {
        format_byte_rate(val, buf, len);
    } else {
        format_metric_unavailable(m->status, buf, len);
    }
}

static void format_disk_metric_op_rate(const DpMetric *m, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(m, &val)) {
        format_op_rate(val, buf, len);
    } else {
        format_metric_unavailable(m->status, buf, len);
    }
}

static void format_disk_metric_latency_sec(const DpMetric *m, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(m, &val)) {
        StringCchPrintfW(buf, len, L"%.5f s", val);
    } else {
        format_metric_unavailable(m->status, buf, len);
    }
}

static void format_disk_metric_queue(const DpMetric *m, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(m, &val)) {
        StringCchPrintfW(buf, len, L"%.0f", val);
    } else {
        format_metric_unavailable(m->status, buf, len);
    }
}

BOOL disk_panel_on_notify(DiskPanel *panel, const NMHDR *nmhdr)
{
    if (panel == NULL || nmhdr == NULL || panel->list_hwnd == NULL) {
        return FALSE;
    }
    if (nmhdr->hwndFrom != panel->list_hwnd || nmhdr->code != LVN_GETDISPINFOW) {
        return FALSE;
    }

    NMLVDISPINFOW *plvdi = (NMLVDISPINFOW *)nmhdr;
    if ((plvdi->item.mask & LVIF_TEXT) == 0 ||
        plvdi->item.pszText == NULL ||
        plvdi->item.cchTextMax <= 0) {
        return TRUE;
    }

    plvdi->item.pszText[0] = L'\0';

    if (panel->data == NULL || plvdi->item.iItem < 0 ||
        (size_t)plvdi->item.iItem >= panel->data->count) {
        return TRUE;
    }

    const DiskRow *row = &panel->data->rows[(size_t)plvdi->item.iItem];
    WCHAR *text = plvdi->item.pszText;
    size_t max_len = (size_t)plvdi->item.cchTextMax;

    switch (plvdi->item.iSubItem) {
    case DISK_COL_NAME:
        format_disk_name(row, text, max_len);
        break;
    case DISK_COL_READ_RATE:
        format_disk_metric_byte_rate(&row->read_bytes_per_sec, text, max_len);
        break;
    case DISK_COL_WRITE_RATE:
        format_disk_metric_byte_rate(&row->write_bytes_per_sec, text, max_len);
        break;
    case DISK_COL_READ_OPS:
        format_disk_metric_op_rate(&row->read_ops_per_sec, text, max_len);
        break;
    case DISK_COL_WRITE_OPS:
        format_disk_metric_op_rate(&row->write_ops_per_sec, text, max_len);
        break;
    case DISK_COL_READ_LATENCY:
        format_disk_metric_latency_sec(&row->read_latency_sec, text, max_len);
        break;
    case DISK_COL_WRITE_LATENCY:
        format_disk_metric_latency_sec(&row->write_latency_sec, text, max_len);
        break;
    case DISK_COL_QUEUE:
        format_disk_metric_queue(&row->queue_length, text, max_len);
        break;
    default:
        break;
    }

    return TRUE;
}
