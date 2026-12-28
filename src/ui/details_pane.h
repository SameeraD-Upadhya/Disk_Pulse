#ifndef DISKPULSE_UI_DETAILS_PANE_H
#define DISKPULSE_UI_DETAILS_PANE_H

#include <windows.h>
#include "core/snapshot.h"
#include "core/stats.h"

typedef struct DetailsPane {
    HWND info_hwnd;
    HWND chart_hwnd;
} DetailsPane;

BOOL details_pane_create(DetailsPane *pane,
                         HWND parent,
                         HINSTANCE instance,
                         int info_id,
                         int chart_id);
void details_pane_update(DetailsPane *pane,
                         const ProcessRow *selected_row,
                         BOOL has_selection,
                         Snapshot *const *snaps,
                         size_t snap_count,
                         UINT range_sec,
                         LONGLONG qpc_freq);
void details_pane_resize(DetailsPane *pane, int x, int y, int w, int h, UINT dpi);
void details_pane_apply_dpi(DetailsPane *pane, HFONT font, UINT dpi);

#endif
