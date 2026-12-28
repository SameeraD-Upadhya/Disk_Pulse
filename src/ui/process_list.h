#ifndef DISKPULSE_UI_PROCESS_LIST_H
#define DISKPULSE_UI_PROCESS_LIST_H

#include <windows.h>
#include "collect/process.h"

typedef struct ProcessListView {
    HWND               hwnd;
    const ProcessList *data;
} ProcessListView;

BOOL process_list_view_create(ProcessListView *view,
                              HWND parent,
                              HINSTANCE instance,
                              int control_id);
void process_list_view_set_data(ProcessListView *view, const ProcessList *list);
void process_list_view_resize(ProcessListView *view, int x, int y, int w, int h);
void process_list_view_apply_dpi(ProcessListView *view, HFONT font, UINT dpi);
BOOL process_list_view_on_notify(ProcessListView *view, const NMHDR *nmhdr);

#endif
