#include "ui/process_list.h"

#include <commctrl.h>
#include <limits.h>
#include <strsafe.h>

enum {
    COL_NAME = 0,
    COL_PID,
    COL_COUNT
};

static const int COL_WIDTHS_96DPI[COL_COUNT] = {
    220,
    80
};

static const WCHAR *const COL_TITLES[COL_COUNT] = {
    L"Process",
    L"PID"
};

static const int COL_FORMATS[COL_COUNT] = {
    LVCFMT_LEFT,
    LVCFMT_RIGHT
};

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
    default:
        break;
    }

    return TRUE;
}
