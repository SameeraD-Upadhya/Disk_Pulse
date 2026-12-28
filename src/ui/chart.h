#ifndef DISKPULSE_UI_CHART_H
#define DISKPULSE_UI_CHART_H

#include <stddef.h>
#include <windows.h>

typedef struct ChartPoint {
    LONGLONG qpc;
    FILETIME utc;
    double   read_bps;
    BOOL     read_ok;
    double   write_bps;
    BOOL     write_ok;
    BOOL     gap_before;
    BOOL     mark_start;
    BOOL     mark_exit;
} ChartPoint;

BOOL chart_register_class(HINSTANCE instance);
HWND chart_create(HWND parent, HINSTANCE instance, int control_id);
void chart_set_title(HWND hwnd, const WCHAR *title);
void chart_set_empty_text(HWND hwnd, const WCHAR *text);
void chart_set_range(HWND hwnd, UINT range_sec, LONGLONG qpc_freq);
void chart_set_points(HWND hwnd, const ChartPoint *points, size_t count);
void chart_apply_dpi(HWND hwnd, HFONT font, UINT dpi);

#endif
