#ifndef DISKPULSE_UI_DISK_PANEL_H
#define DISKPULSE_UI_DISK_PANEL_H

#include <windows.h>
#include "collect/disk.h"

typedef struct DiskPanel {
    HWND            label_hwnd;
    HWND            list_hwnd;
    const DiskList *data;
} DiskPanel;

BOOL disk_panel_create(DiskPanel *panel,
                       HWND parent,
                       HINSTANCE instance,
                       int label_id,
                       int list_id);
void disk_panel_set_data(DiskPanel *panel, const DiskList *list);
void disk_panel_resize(DiskPanel *panel, int x, int y, int w, int h, UINT dpi);
void disk_panel_apply_dpi(DiskPanel *panel, HFONT font, UINT dpi);
BOOL disk_panel_on_notify(DiskPanel *panel, const NMHDR *nmhdr);

#endif
