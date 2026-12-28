#ifndef DISKPULSE_UI_PROCESS_LIST_H
#define DISKPULSE_UI_PROCESS_LIST_H

#include <windows.h>
#include "core/stats.h"
#include "core/types.h"

typedef enum ProcessViewMode {
    VIEW_ALL = 0,
    VIEW_TOP_WRITERS,
    VIEW_TOP_READERS
} ProcessViewMode;

typedef struct ProcessListView {
    HWND               hwnd;
    HWND               tooltip_hwnd;
    const ProcessList *data;
    size_t            *visible_indices;
    size_t             visible_count;
    size_t             visible_capacity;
    size_t             hidden_inaccessible_count;
    int                sort_col;
    BOOL               sort_asc;
    ProcessViewMode    mode;
    BOOL               hide_inaccessible;
    WCHAR              filter_text[128];
    BOOL               has_selection;
    ProcessId          selected_id;
    BOOL               suppress_sel_notify;
    BOOL               disk_above_median;
    BOOL               has_medians;
    SessionMedians     medians;
} ProcessListView;

BOOL   process_list_view_create(ProcessListView *view,
                                HWND parent,
                                HINSTANCE instance,
                                int control_id);
void   process_list_view_destroy(ProcessListView *view);
void   process_list_view_set_data(ProcessListView *view, const ProcessList *list);
void   process_list_view_set_overlap_context(ProcessListView *view,
                                             BOOL has_medians,
                                             BOOL disk_above_median,
                                             const SessionMedians *medians);
void   process_list_view_set_filter(ProcessListView *view, const WCHAR *text);
void   process_list_view_set_mode(ProcessListView *view, ProcessViewMode mode);
void   process_list_view_set_hide_inaccessible(ProcessListView *view, BOOL hide);
size_t process_list_view_hidden_count(const ProcessListView *view);
BOOL   process_list_view_get_selected(const ProcessListView *view, ProcessId *out_id);
void   process_list_view_resize(ProcessListView *view, int x, int y, int w, int h);
void   process_list_view_apply_dpi(ProcessListView *view, HFONT font, UINT dpi);
BOOL   process_list_view_on_notify(ProcessListView *view,
                                   const NMHDR *nmhdr,
                                   BOOL *out_selection_changed);

#endif
