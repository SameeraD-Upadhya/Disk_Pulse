#include "ui/disk_panel.h"

#include <commctrl.h>
#include <limits.h>
#include <strsafe.h>
#include <wchar.h>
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
    165,
    92,
    92,
    76,
    76,
    94,
    94,
    62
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

static const WCHAR *const DISK_COL_TOOLTIPS[DISK_COL_COUNT] = {
    L"Physical disk instance (excluding _Total); click to filter disk views only",
    L"Physical-disk read throughput from PDH (separate from process I/O)",
    L"Physical-disk write throughput from PDH (separate from process I/O)",
    L"Physical-disk read operations per second",
    L"Physical-disk write operations per second",
    L"Average time per read transfer in milliseconds",
    L"Average time per write transfer in milliseconds",
    L"Instantaneous number of pending requests (Current Disk Queue Length)"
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

static void update_label(const DiskPanel *panel)
{
    if (panel == NULL || panel->label_hwnd == NULL) {
        return;
    }
    WCHAR buf[256];
    if (!panel->pdh_available) {
        StringCchPrintfW(
            buf, 256,
            L"Physical-disk activity unavailable (PDH error 0x%08lX); process monitoring continues.",
            (unsigned long)panel->pdh_error);
    } else if (panel->selected_instance[0] != L'\0') {
        StringCchPrintfW(
            buf, 256,
            L"Physical-disk activity — Selected disk (affects disk views only): %s",
            panel->selected_instance);
    } else {
        StringCchCopyW(
            buf, 256,
            L"Physical-disk activity — Selected disk (affects disk views only): All disks");
    }
    SetWindowTextW(panel->label_hwnd, buf);
}

static void setup_tooltips(DiskPanel *panel, HINSTANCE instance)
{
    HWND header = ListView_GetHeader(panel->list_hwnd);
    if (header == NULL) {
        return;
    }
    HWND tt = CreateWindowExW(
        WS_EX_TOPMOST,
        TOOLTIPS_CLASSW,
        NULL,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        panel->list_hwnd,
        NULL,
        instance,
        NULL);
    if (tt == NULL) {
        return;
    }
    SetWindowPos(tt, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    panel->tooltip_hwnd = tt;

    for (int col = 0; col < DISK_COL_COUNT; ++col) {
        RECT rc = {0};
        Header_GetItemRect(header, col, &rc);
        TTTOOLINFOW ti = {0};
        ti.cbSize   = sizeof(ti);
        ti.uFlags   = TTF_SUBCLASS;
        ti.hwnd     = header;
        ti.uId      = (UINT_PTR)col;
        ti.rect     = rc;
        ti.lpszText = (LPWSTR)DISK_COL_TOOLTIPS[col];
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

static void refresh_tooltip_rects(const DiskPanel *panel)
{
    if (panel == NULL || panel->tooltip_hwnd == NULL || panel->list_hwnd == NULL) {
        return;
    }
    HWND header = ListView_GetHeader(panel->list_hwnd);
    if (header == NULL) {
        return;
    }
    for (int col = 0; col < DISK_COL_COUNT; ++col) {
        RECT rc = {0};
        Header_GetItemRect(header, col, &rc);
        TTTOOLINFOW ti = {0};
        ti.cbSize = sizeof(ti);
        ti.hwnd   = header;
        ti.uId    = (UINT_PTR)col;
        ti.rect   = rc;
        SendMessageW(panel->tooltip_hwnd, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }
}

BOOL disk_panel_create(DiskPanel *panel,
                       HWND parent,
                       HINSTANCE instance,
                       int label_id,
                       int list_id)
{
    if (panel == NULL || parent == NULL) {
        return FALSE;
    }
    ZeroMemory(panel, sizeof(*panel));
    panel->pdh_available = TRUE;

    HWND label = CreateWindowExW(
        0,
        L"STATIC",
        L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS,
        0, 0, 0, 0,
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
        0, 0, 0, 0,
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
    setup_tooltips(panel, instance);
    update_label(panel);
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

    panel->suppress_sel_notify = TRUE;
    ListView_SetItemCountEx(panel->list_hwnd, count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    ListView_SetItemState(panel->list_hwnd, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (panel->selected_instance[0] != L'\0' && list != NULL) {
        for (size_t i = 0; i < list->count; ++i) {
            if (wcscmp(list->rows[i].instance_name, panel->selected_instance) == 0) {
                ListView_SetItemState(
                    panel->list_hwnd, (int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                break;
            }
        }
    }
    panel->suppress_sel_notify = FALSE;
    InvalidateRect(panel->list_hwnd, NULL, FALSE);
}

void disk_panel_set_pdh_status(DiskPanel *panel, BOOL available, DWORD error)
{
    if (panel == NULL) {
        return;
    }
    panel->pdh_available = available;
    panel->pdh_error     = error;
    update_label(panel);
}

const WCHAR *disk_panel_get_selected(const DiskPanel *panel)
{
    if (panel == NULL || panel->selected_instance[0] == L'\0') {
        return NULL;
    }
    return panel->selected_instance;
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
    refresh_tooltip_rects(panel);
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
    refresh_tooltip_rects(panel);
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

static void format_disk_metric_latency_ms(const DpMetric *m, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(m, &val)) {
        format_latency_ms(val, buf, len);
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

BOOL disk_panel_on_notify(DiskPanel *panel,
                          const NMHDR *nmhdr,
                          BOOL *out_selection_changed)
{
    if (out_selection_changed != NULL) {
        *out_selection_changed = FALSE;
    }
    if (panel == NULL || nmhdr == NULL || panel->list_hwnd == NULL) {
        return FALSE;
    }

    HWND header = ListView_GetHeader(panel->list_hwnd);
    if (header != NULL && nmhdr->hwndFrom == header && nmhdr->code == HDN_ENDTRACKW) {
        refresh_tooltip_rects(panel);
        return FALSE;
    }

    if (nmhdr->hwndFrom != panel->list_hwnd) {
        return FALSE;
    }

    if (nmhdr->code == LVN_ITEMCHANGED) {
        if (panel->suppress_sel_notify) {
            return TRUE;
        }
        const NMLISTVIEW *nmlv = (const NMLISTVIEW *)nmhdr;
        if ((nmlv->uChanged & LVIF_STATE) != 0) {
            BOOL is_sel  = (nmlv->uNewState & LVIS_SELECTED) != 0;
            BOOL was_sel = (nmlv->uOldState & LVIS_SELECTED) != 0;
            if (is_sel && !was_sel &&
                nmlv->iItem >= 0 && panel->data != NULL &&
                (size_t)nmlv->iItem < panel->data->count) {
                StringCchCopyW(
                    panel->selected_instance, 128,
                    panel->data->rows[(size_t)nmlv->iItem].instance_name);
                update_label(panel);
                if (out_selection_changed != NULL) {
                    *out_selection_changed = TRUE;
                }
            } else if (!is_sel && was_sel && ListView_GetSelectedCount(panel->list_hwnd) == 0) {
                panel->selected_instance[0] = L'\0';
                update_label(panel);
                if (out_selection_changed != NULL) {
                    *out_selection_changed = TRUE;
                }
            }
        }
        return TRUE;
    }

    if (nmhdr->code == LVN_GETDISPINFOW) {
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
            format_disk_metric_latency_ms(&row->read_latency_sec, text, max_len);
            break;
        case DISK_COL_WRITE_LATENCY:
            format_disk_metric_latency_ms(&row->write_latency_sec, text, max_len);
            break;
        case DISK_COL_QUEUE:
            format_disk_metric_queue(&row->queue_length, text, max_len);
            break;
        default:
            break;
        }
        return TRUE;
    }

    return FALSE;
}
