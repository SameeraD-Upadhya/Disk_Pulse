#include "ui/process_list.h"

#include <commctrl.h>
#include <limits.h>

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

    return TRUE;
}
