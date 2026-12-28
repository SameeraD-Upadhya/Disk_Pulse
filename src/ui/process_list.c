#include "ui/process_list.h"

#include <commctrl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <strsafe.h>
#include <wchar.h>
#include "ui/format.h"

enum {
    COL_NAME = 0,
    COL_PID,
    COL_READ_RATE,
    COL_WRITE_RATE,
    COL_TOTAL_RATE,
    COL_READ_OPS,
    COL_WRITE_OPS,
    COL_OVERLAP,
    COL_STATUS,
    COL_IMAGE_PATH,
    COL_COUNT
};

static const int COL_WIDTHS_96DPI[COL_COUNT] = {
    160,
    60,
    92,
    92,
    92,
    78,
    78,
    125,
    180,
    290
};

static const WCHAR *const COL_TITLES[COL_COUNT] = {
    L"Process",
    L"PID",
    L"Read Rate",
    L"Write Rate",
    L"Total Rate",
    L"Read Ops/s",
    L"Write Ops/s",
    L"Overlap",
    L"Status",
    L"Image Path"
};

static const WCHAR *const COL_TOOLTIPS[COL_COUNT] = {
    L"Executable name reported by Windows",
    L"Process identifier (paired with creation time internally)",
    L"Process-accounted read transfer rate (includes cached/network/device I/O)",
    L"Process-accounted write transfer rate (includes cached/network/device I/O)",
    L"Sum of process-accounted read and write rates when both are valid",
    L"Process-accounted read operations per second",
    L"Process-accounted write operations per second",
    L"Shown when both disk and process rates exceed their session medians; does not imply causation",
    L"Collection status and error code when unavailable",
    L"Full executable path from QueryFullProcessImageNameW"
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
    LVCFMT_LEFT,
    LVCFMT_LEFT
};

static BOOL wcs_contains_icase(const WCHAR *haystack, const WCHAR *needle)
{
    if (needle == NULL || needle[0] == L'\0') {
        return TRUE;
    }
    if (haystack == NULL) {
        return FALSE;
    }
    size_t nlen = wcslen(needle);
    for (const WCHAR *h = haystack; *h != L'\0'; ++h) {
        if (_wcsnicmp(h, needle, nlen) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL row_matches_filter(const ProcessRow *row, const WCHAR *filter)
{
    if (filter == NULL || filter[0] == L'\0') {
        return TRUE;
    }
    if (wcs_contains_icase(row->name, filter)) {
        return TRUE;
    }
    WCHAR pid_buf[32];
    StringCchPrintfW(pid_buf, 32, L"%lu", (unsigned long)row->id.pid);
    return wcs_contains_icase(pid_buf, filter);
}

static BOOL row_overlaps_in_time(const ProcessListView *view, const ProcessRow *row)
{
    if (!view->has_medians || !view->disk_above_median) {
        return FALSE;
    }
    double r = 0.0, w = 0.0, mr = 0.0, mw = 0.0;
    BOOL r_hi = metric_read(&row->read_bytes_per_sec, &r) &&
                metric_read(&view->medians.proc_read_median, &mr) &&
                r > 0.0 && r > mr;
    BOOL w_hi = metric_read(&row->write_bytes_per_sec, &w) &&
                metric_read(&view->medians.proc_write_median, &mw) &&
                w > 0.0 && w > mw;
    return (r_hi || w_hi);
}

typedef struct SortCtx {
    const ProcessListView *view;
} SortCtx;

static int compare_metric(const DpMetric *ma, const DpMetric *mb, BOOL asc)
{
    double va = 0.0, vb = 0.0;
    BOOL oka = metric_read(ma, &va);
    BOOL okb = metric_read(mb, &vb);
    if (oka != okb) {
        return oka ? -1 : 1;
    }
    if (!oka) {
        return 0;
    }
    if (va < vb) {
        return asc ? -1 : 1;
    }
    if (va > vb) {
        return asc ? 1 : -1;
    }
    return 0;
}

static int compare_total_metric(const ProcessRow *a, const ProcessRow *b, BOOL asc)
{
    double ra = 0.0, wa = 0.0, rb = 0.0, wb = 0.0;
    BOOL oka = metric_read(&a->read_bytes_per_sec, &ra) && metric_read(&a->write_bytes_per_sec, &wa);
    BOOL okb = metric_read(&b->read_bytes_per_sec, &rb) && metric_read(&b->write_bytes_per_sec, &wb);
    if (oka != okb) {
        return oka ? -1 : 1;
    }
    if (!oka) {
        return 0;
    }
    double ta = ra + wa;
    double tb = rb + wb;
    if (ta < tb) {
        return asc ? -1 : 1;
    }
    if (ta > tb) {
        return asc ? 1 : -1;
    }
    return 0;
}

/* GNU/POSIX qsort_r isn't guaranteed on MinGW; use a thread-local context for strict C17. */
static _Thread_local const ProcessListView *g_sort_view = NULL;

static int compare_indices(const void *pa, const void *pb)
{
    const ProcessListView *v = g_sort_view;
    size_t ia = *(const size_t *)pa;
    size_t ib = *(const size_t *)pb;
    const ProcessRow *a = &v->data->rows[ia];
    const ProcessRow *b = &v->data->rows[ib];

    int cmp = 0;
    int col = v->sort_col;
    BOOL asc = v->sort_asc;

    if (v->mode == VIEW_TOP_WRITERS) {
        col = COL_WRITE_RATE;
        asc = FALSE;
    } else if (v->mode == VIEW_TOP_READERS) {
        col = COL_READ_RATE;
        asc = FALSE;
    }

    switch (col) {
    case COL_NAME:
        cmp = _wcsicmp(a->name, b->name);
        if (!asc) {
            cmp = -cmp;
        }
        break;
    case COL_PID:
        if (a->id.pid < b->id.pid) {
            cmp = asc ? -1 : 1;
        } else if (a->id.pid > b->id.pid) {
            cmp = asc ? 1 : -1;
        }
        break;
    case COL_READ_RATE:
        cmp = compare_metric(&a->read_bytes_per_sec, &b->read_bytes_per_sec, asc);
        break;
    case COL_WRITE_RATE:
        cmp = compare_metric(&a->write_bytes_per_sec, &b->write_bytes_per_sec, asc);
        break;
    case COL_TOTAL_RATE:
        cmp = compare_total_metric(a, b, asc);
        break;
    case COL_READ_OPS:
        cmp = compare_metric(&a->read_ops_per_sec, &b->read_ops_per_sec, asc);
        break;
    case COL_WRITE_OPS:
        cmp = compare_metric(&a->write_ops_per_sec, &b->write_ops_per_sec, asc);
        break;
    case COL_OVERLAP: {
        BOOL oa = row_overlaps_in_time(v, a);
        BOOL ob = row_overlaps_in_time(v, b);
        if (oa != ob) {
            cmp = oa ? (asc ? -1 : 1) : (asc ? 1 : -1);
        }
        break;
    }
    case COL_STATUS:
        if (a->status != b->status) {
            cmp = (a->status < b->status) ? (asc ? -1 : 1) : (asc ? 1 : -1);
        }
        break;
    case COL_IMAGE_PATH: {
        BOOL oka = (a->image_path_status == DP_STATUS_OK && a->image_path != NULL);
        BOOL okb = (b->image_path_status == DP_STATUS_OK && b->image_path != NULL);
        if (oka != okb) {
            cmp = oka ? -1 : 1;
        } else if (oka) {
            cmp = _wcsicmp(a->image_path, b->image_path);
            if (!asc) {
                cmp = -cmp;
            }
        }
        break;
    }
    default:
        break;
    }

    if (cmp != 0) {
        return cmp;
    }
    /* Stable tie-break by ProcessId (PID, then creation time). */
    if (a->id.pid < b->id.pid) {
        return -1;
    }
    if (a->id.pid > b->id.pid) {
        return 1;
    }
    if (a->id.creation_time < b->id.creation_time) {
        return -1;
    }
    if (a->id.creation_time > b->id.creation_time) {
        return 1;
    }
    return 0;
}

static void update_header_sort_arrows(const ProcessListView *view)
{
    HWND header = ListView_GetHeader(view->hwnd);
    if (header == NULL) {
        return;
    }
    int active_col = view->sort_col;
    BOOL asc = view->sort_asc;
    if (view->mode == VIEW_TOP_WRITERS) {
        active_col = COL_WRITE_RATE;
        asc = FALSE;
    } else if (view->mode == VIEW_TOP_READERS) {
        active_col = COL_READ_RATE;
        asc = FALSE;
    }
    for (int col = 0; col < COL_COUNT; ++col) {
        HDITEMW hdi = {0};
        hdi.mask = HDI_FORMAT;
        if (Header_GetItem(header, col, &hdi)) {
            hdi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (col == active_col) {
                hdi.fmt |= asc ? HDF_SORTUP : HDF_SORTDOWN;
            }
            Header_SetItem(header, col, &hdi);
        }
    }
}

static void rebuild_view(ProcessListView *view)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    view->visible_count = 0;
    view->hidden_inaccessible_count = 0;

    if (view->data != NULL && view->data->count > 0) {
        if (view->data->count > view->visible_capacity) {
            if (view->data->count <= SIZE_MAX / sizeof(size_t)) {
                size_t *resized = (size_t *)realloc(
                    view->visible_indices,
                    view->data->count * sizeof(size_t));
                if (resized != NULL) {
                    view->visible_indices  = resized;
                    view->visible_capacity = view->data->count;
                }
            }
        }

        if (view->visible_indices != NULL) {
            for (size_t i = 0; i < view->data->count; ++i) {
                const ProcessRow *row = &view->data->rows[i];
                if (view->hide_inaccessible && row->status != DP_STATUS_OK) {
                    view->hidden_inaccessible_count++;
                    continue;
                }
                if (!row_matches_filter(row, view->filter_text)) {
                    continue;
                }
                if (view->visible_count < view->visible_capacity) {
                    view->visible_indices[view->visible_count++] = i;
                }
            }

            if (view->visible_count > 1) {
                g_sort_view = view;
                qsort(view->visible_indices, view->visible_count, sizeof(size_t), compare_indices);
                g_sort_view = NULL;
            }
        }
    }

    int count = (view->visible_count <= (size_t)INT_MAX) ? (int)view->visible_count : 0;

    view->suppress_sel_notify = TRUE;
    ListView_SetItemCountEx(view->hwnd, count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    ListView_SetItemState(view->hwnd, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);

    if (view->has_selection && view->data != NULL) {
        for (size_t i = 0; i < view->visible_count; ++i) {
            const ProcessRow *row = &view->data->rows[view->visible_indices[i]];
            if (process_id_equal(row->id, view->selected_id)) {
                ListView_SetItemState(view->hwnd, (int)i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                break;
            }
        }
    }
    view->suppress_sel_notify = FALSE;

    update_header_sort_arrows(view);
    InvalidateRect(view->hwnd, NULL, FALSE);
}

static void setup_column_tooltips(ProcessListView *view, HINSTANCE instance)
{
    HWND header = ListView_GetHeader(view->hwnd);
    if (header == NULL) {
        return;
    }
    HWND tt = CreateWindowExW(
        WS_EX_TOPMOST,
        TOOLTIPS_CLASSW,
        NULL,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        view->hwnd,
        NULL,
        instance,
        NULL);
    if (tt == NULL) {
        return;
    }
    SetWindowPos(tt, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    view->tooltip_hwnd = tt;

    for (int col = 0; col < COL_COUNT; ++col) {
        RECT rc = {0};
        Header_GetItemRect(header, col, &rc);
        TTTOOLINFOW ti = {0};
        ti.cbSize   = sizeof(ti);
        ti.uFlags   = TTF_SUBCLASS;
        ti.hwnd     = header;
        ti.uId      = (UINT_PTR)col;
        ti.rect     = rc;
        ti.lpszText = (LPWSTR)COL_TOOLTIPS[col];
        SendMessageW(tt, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

static void refresh_tooltip_rects(const ProcessListView *view)
{
    if (view == NULL || view->tooltip_hwnd == NULL || view->hwnd == NULL) {
        return;
    }
    HWND header = ListView_GetHeader(view->hwnd);
    if (header == NULL) {
        return;
    }
    for (int col = 0; col < COL_COUNT; ++col) {
        RECT rc = {0};
        Header_GetItemRect(header, col, &rc);
        TTTOOLINFOW ti = {0};
        ti.cbSize = sizeof(ti);
        ti.hwnd   = header;
        ti.uId    = (UINT_PTR)col;
        ti.rect   = rc;
        SendMessageW(view->tooltip_hwnd, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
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
        StringCchPrintfW(buf, len, L"unavailable: access denied (error %lu)", (unsigned long)error);
        break;
    case DP_STATUS_EXITED:
        StringCchPrintfW(buf, len, L"unavailable: exited (error %lu)", (unsigned long)error);
        break;
    case DP_STATUS_QUERY_FAILED:
    default:
        StringCchPrintfW(buf, len, L"unavailable: query failed (error %lu)", (unsigned long)error);
        break;
    }
}

static void format_byte_rate_metric(const DpMetric *metric, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(metric, &val)) {
        format_byte_rate(val, buf, len);
    } else {
        format_metric_unavailable(metric->status, buf, len);
    }
}

static void format_op_rate_metric(const DpMetric *metric, WCHAR *buf, size_t len)
{
    double val = 0.0;
    if (metric_read(metric, &val)) {
        format_op_rate(val, buf, len);
    } else {
        format_metric_unavailable(metric->status, buf, len);
    }
}

static void format_total_rate_metric(const DpMetric *read_metric,
                                     const DpMetric *write_metric,
                                     WCHAR *buf,
                                     size_t len)
{
    double r = 0.0, w = 0.0;
    if (metric_read(read_metric, &r) && metric_read(write_metric, &w)) {
        format_byte_rate(r + w, buf, len);
    } else if (read_metric->status != DP_STATUS_OK) {
        format_metric_unavailable(read_metric->status, buf, len);
    } else {
        format_metric_unavailable(write_metric->status, buf, len);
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
    ZeroMemory(view, sizeof(*view));
    view->sort_col = COL_WRITE_RATE;
    view->sort_asc = FALSE;
    view->mode     = VIEW_ALL;

    HWND hwnd = CreateWindowExW(
        0,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 0, 0,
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
        lvc.mask     = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        lvc.fmt      = COL_FORMATS[col];
        lvc.cx       = COL_WIDTHS_96DPI[col];
        lvc.pszText  = (LPWSTR)COL_TITLES[col];
        lvc.iSubItem = col;
        ListView_InsertColumn(hwnd, col, &lvc);
    }

    view->hwnd = hwnd;
    setup_column_tooltips(view, instance);
    update_header_sort_arrows(view);
    return TRUE;
}

void process_list_view_destroy(ProcessListView *view)
{
    if (view == NULL) {
        return;
    }
    free(view->visible_indices);
    view->visible_indices  = NULL;
    view->visible_count    = 0;
    view->visible_capacity = 0;
    view->data             = NULL;
}

void process_list_view_set_data(ProcessListView *view, const ProcessList *list)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    view->data = list;
    rebuild_view(view);
}

void process_list_view_set_overlap_context(ProcessListView *view,
                                           BOOL has_medians,
                                           BOOL disk_above_median,
                                           const SessionMedians *medians)
{
    if (view == NULL) {
        return;
    }
    view->has_medians       = has_medians;
    view->disk_above_median = disk_above_median;
    if (medians != NULL) {
        view->medians = *medians;
    }
}

void process_list_view_set_filter(ProcessListView *view, const WCHAR *text)
{
    if (view == NULL) {
        return;
    }
    StringCchCopyW(view->filter_text, 128, (text != NULL) ? text : L"");
    rebuild_view(view);
}

void process_list_view_set_mode(ProcessListView *view, ProcessViewMode mode)
{
    if (view == NULL) {
        return;
    }
    view->mode = mode;
    rebuild_view(view);
}

void process_list_view_set_hide_inaccessible(ProcessListView *view, BOOL hide)
{
    if (view == NULL) {
        return;
    }
    view->hide_inaccessible = hide;
    rebuild_view(view);
}

size_t process_list_view_hidden_count(const ProcessListView *view)
{
    return (view != NULL) ? view->hidden_inaccessible_count : 0;
}

BOOL process_list_view_get_selected(const ProcessListView *view, ProcessId *out_id)
{
    if (view == NULL || !view->has_selection) {
        return FALSE;
    }
    if (out_id != NULL) {
        *out_id = view->selected_id;
    }
    return TRUE;
}

void process_list_view_resize(ProcessListView *view, int x, int y, int w, int h)
{
    if (view == NULL || view->hwnd == NULL) {
        return;
    }
    MoveWindow(view->hwnd, x, y, w, h, TRUE);
    refresh_tooltip_rects(view);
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
    refresh_tooltip_rects(view);
}

BOOL process_list_view_on_notify(ProcessListView *view,
                                 const NMHDR *nmhdr,
                                 BOOL *out_selection_changed)
{
    if (out_selection_changed != NULL) {
        *out_selection_changed = FALSE;
    }
    if (view == NULL || nmhdr == NULL || view->hwnd == NULL) {
        return FALSE;
    }

    HWND header = ListView_GetHeader(view->hwnd);
    if (header != NULL && nmhdr->hwndFrom == header && nmhdr->code == HDN_ENDTRACKW) {
        refresh_tooltip_rects(view);
        return FALSE;
    }

    if (nmhdr->hwndFrom != view->hwnd) {
        return FALSE;
    }

    if (nmhdr->code == LVN_COLUMNCLICK) {
        const NMLISTVIEW *nmlv = (const NMLISTVIEW *)nmhdr;
        if (view->mode != VIEW_ALL) {
            view->mode = VIEW_ALL;
        }
        if (view->sort_col == nmlv->iSubItem) {
            view->sort_asc = !view->sort_asc;
        } else {
            view->sort_col = nmlv->iSubItem;
            view->sort_asc = (nmlv->iSubItem == COL_NAME ||
                              nmlv->iSubItem == COL_PID ||
                              nmlv->iSubItem == COL_STATUS ||
                              nmlv->iSubItem == COL_IMAGE_PATH);
        }
        rebuild_view(view);
        return TRUE;
    }

    if (nmhdr->code == LVN_ITEMCHANGED) {
        if (view->suppress_sel_notify) {
            return TRUE;
        }
        const NMLISTVIEW *nmlv = (const NMLISTVIEW *)nmhdr;
        if ((nmlv->uChanged & LVIF_STATE) != 0) {
            BOOL is_sel  = (nmlv->uNewState & LVIS_SELECTED) != 0;
            BOOL was_sel = (nmlv->uOldState & LVIS_SELECTED) != 0;
            if (is_sel && !was_sel &&
                nmlv->iItem >= 0 && (size_t)nmlv->iItem < view->visible_count &&
                view->data != NULL) {
                view->has_selection = TRUE;
                view->selected_id   = view->data->rows[view->visible_indices[(size_t)nmlv->iItem]].id;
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

        if (view->data == NULL || plvdi->item.iItem < 0 ||
            (size_t)plvdi->item.iItem >= view->visible_count) {
            return TRUE;
        }

        const ProcessRow *row = &view->data->rows[view->visible_indices[(size_t)plvdi->item.iItem]];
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
        case COL_OVERLAP:
            StringCchCopyW(text, max_len, row_overlaps_in_time(view, row) ? L"overlapped in time" : L"");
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

    return FALSE;
}
