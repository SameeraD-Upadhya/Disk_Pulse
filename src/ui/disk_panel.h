#ifndef DISKPULSE_UI_DISK_PANEL_H
#define DISKPULSE_UI_DISK_PANEL_H

#include <windows.h>
#include "core/types.h"

typedef struct DiskPanel {
    HWND            label_hwnd;
    HWND            list_hwnd;
    HWND            tooltip_hwnd;
    const DiskList *data;
    WCHAR           selected_instance[128];
    BOOL            suppress_sel_notify;
    BOOL            pdh_available;
    DWORD           pdh_error;
} DiskPanel;

BOOL         disk_panel_create(DiskPanel *panel,
                               HWND parent,
                               HINSTANCE instance,
                               int label_id,
                               int list_id);
void         disk_panel_set_data(DiskPanel *panel, const DiskList *list);
void         disk_panel_set_pdh_status(DiskPanel *panel, BOOL available, DWORD error);
const WCHAR *disk_panel_get_selected(const DiskPanel *panel);
void         disk_panel_resize(DiskPanel *panel, int x, int y, int w, int h, UINT dpi);
void         disk_panel_apply_dpi(DiskPanel *panel, HFONT font, UINT dpi);
BOOL         disk_panel_on_notify(DiskPanel *panel,
                                  const NMHDR *nmhdr,
                                  BOOL *out_selection_changed);

#endif
