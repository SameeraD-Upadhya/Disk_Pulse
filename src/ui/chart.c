#include "ui/chart.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strsafe.h>
#include "ui/format.h"

static const WCHAR CHART_WINDOW_CLASS[] = L"DiskPulseChart";

typedef struct ChartState {
    ChartPoint *points;
    size_t      count;
    LONGLONG    qpc_freq;
    UINT        range_sec;
    WCHAR       title[128];
    WCHAR       empty_text[192];
    HFONT       font;
    UINT        dpi;
    BOOL        hover_active;
    int         hover_x;
    int         hover_y;
    BOOL        tracking_mouse;
} ChartState;

static int scale_px(int px, UINT dpi)
{
    if (dpi == 0) {
        dpi = USER_DEFAULT_SCREEN_DPI;
    }
    return MulDiv(px, (int)dpi, USER_DEFAULT_SCREEN_DPI);
}

static void format_utc_hms(FILETIME ft, WCHAR *buf, size_t len)
{
    SYSTEMTIME st = {0};
    if (FileTimeToSystemTime(&ft, &st)) {
        StringCchPrintfW(buf, len, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
    } else {
        StringCchCopyW(buf, len, L"--:--:--");
    }
}

static double choose_nice_max(double peak)
{
    if (peak <= 1024.0) {
        return 1024.0;
    }
    double scale = 1024.0;
    while (scale * 1024.0 < peak) {
        scale *= 1024.0;
    }
    double norm = peak / scale;
    if (norm <= 1.0) {
        return 1.0 * scale;
    }
    if (norm <= 2.0) {
        return 2.0 * scale;
    }
    if (norm <= 5.0) {
        return 5.0 * scale;
    }
    if (norm <= 10.0) {
        return 10.0 * scale;
    }
    double pow10 = 10.0;
    while (pow10 * scale < peak) {
        pow10 *= 10.0;
    }
    if (pow10 * 0.2 * scale >= peak) {
        return pow10 * 0.2 * scale;
    }
    if (pow10 * 0.5 * scale >= peak) {
        return pow10 * 0.5 * scale;
    }
    return pow10 * scale;
}

static void paint_chart(HWND hwnd, ChartState *cs, HDC target_dc, const RECT *rc)
{
    (void)hwnd;
    int w = rc->right - rc->left;
    int h = rc->bottom - rc->top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC mem_dc = CreateCompatibleDC(target_dc);
    if (mem_dc == NULL) {
        return;
    }
    HBITMAP mem_bmp = CreateCompatibleBitmap(target_dc, w, h);
    if (mem_bmp == NULL) {
        DeleteDC(mem_dc);
        return;
    }
    HBITMAP old_bmp = (HBITMAP)SelectObject(mem_dc, mem_bmp);

    HIGHCONTRASTW hc = {0};
    hc.cbSize = sizeof(hc);
    BOOL high_contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
                         ((hc.dwFlags & HCF_HIGHCONTRASTON) != 0);

    COLORREF bg_color     = GetSysColor(COLOR_WINDOW);
    COLORREF text_color   = GetSysColor(COLOR_WINDOWTEXT);
    COLORREF muted_color  = GetSysColor(COLOR_GRAYTEXT);
    COLORREF read_color   = high_contrast ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0, 102, 204);
    COLORREF write_color  = high_contrast ? text_color : RGB(196, 60, 0);
    COLORREF grid_color   = high_contrast ? muted_color : RGB(225, 225, 225);

    HBRUSH bg_brush = CreateSolidBrush(bg_color);
    FillRect(mem_dc, rc, bg_brush);
    DeleteObject(bg_brush);

    HFONT old_font = NULL;
    if (cs->font != NULL) {
        old_font = (HFONT)SelectObject(mem_dc, cs->font);
    }
    SetBkMode(mem_dc, TRANSPARENT);
    SetTextColor(mem_dc, text_color);

    UINT dpi = (cs->dpi != 0) ? cs->dpi : USER_DEFAULT_SCREEN_DPI;
    int left_m   = scale_px(76, dpi);
    int right_m  = scale_px(14, dpi);
    int top_m    = scale_px(24, dpi);
    int bottom_m = scale_px(22, dpi);

    /* Title and legend */
    RECT title_rc = { scale_px(8, dpi), scale_px(2, dpi), w - right_m, top_m };
    WCHAR header[256];
    StringCchPrintfW(
        header, 256, L"%s   [Read: solid | Write: dashed]",
        (cs->title[0] != L'\0') ? cs->title : L"Timeline");
    DrawTextW(mem_dc, header, -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    RECT plot = { left_m, top_m, w - right_m, h - bottom_m };
    if (plot.right <= plot.left + 20 || plot.bottom <= plot.top + 20) {
        goto blit;
    }

    /* Border */
    HPEN border_pen = CreatePen(PS_SOLID, 1, muted_color);
    HPEN old_pen = (HPEN)SelectObject(mem_dc, border_pen);
    HBRUSH null_brush = (HBRUSH)GetStockObject(NULL_BRUSH);
    HBRUSH old_brush = (HBRUSH)SelectObject(mem_dc, null_brush);
    Rectangle(mem_dc, plot.left, plot.top, plot.right, plot.bottom);
    SelectObject(mem_dc, old_brush);
    SelectObject(mem_dc, old_pen);
    DeleteObject(border_pen);

    if (cs->points == NULL || cs->count == 0 || cs->qpc_freq <= 0) {
        SetTextColor(mem_dc, muted_color);
        DrawTextW(
            mem_dc,
            (cs->empty_text[0] != L'\0') ? cs->empty_text : L"No samples yet. Click Start to begin monitoring.",
            -1,
            &plot,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        goto blit;
    }

    LONGLONG latest_qpc = cs->points[cs->count - 1].qpc;
    double range_sec = (cs->range_sec > 0) ? (double)cs->range_sec : 300.0;
    LONGLONG window_qpc = (LONGLONG)(range_sec * (double)cs->qpc_freq);
    LONGLONG start_qpc = latest_qpc - window_qpc;
    if (window_qpc <= 0) {
        window_qpc = 1;
    }

    double peak = 0.0;
    for (size_t i = 0; i < cs->count; ++i) {
        if (cs->points[i].qpc < start_qpc) {
            continue;
        }
        if (cs->points[i].read_ok && cs->points[i].read_bps > peak) {
            peak = cs->points[i].read_bps;
        }
        if (cs->points[i].write_ok && cs->points[i].write_bps > peak) {
            peak = cs->points[i].write_bps;
        }
    }
    double max_y = choose_nice_max(peak);

    int plot_w = plot.right - plot.left;
    int plot_h = plot.bottom - plot.top;

    /* Horizontal grid + Y labels */
    HPEN grid_pen = CreatePen(PS_SOLID, 1, grid_color);
    old_pen = (HPEN)SelectObject(mem_dc, grid_pen);
    for (int g = 0; g <= 2; ++g) {
        int gy = plot.bottom - (plot_h * g) / 2;
        if (g == 1) {
            MoveToEx(mem_dc, plot.left + 1, gy, NULL);
            LineTo(mem_dc, plot.right - 1, gy);
        }
        WCHAR ylbl[64];
        format_byte_rate(max_y * ((double)g / 2.0), ylbl, 64);
        RECT yrc = { 2, gy - scale_px(8, dpi), plot.left - scale_px(4, dpi), gy + scale_px(8, dpi) };
        SetTextColor(mem_dc, muted_color);
        DrawTextW(mem_dc, ylbl, -1, &yrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(mem_dc, old_pen);
    DeleteObject(grid_pen);

    /* X axis labels */
    WCHAR x_end_lbl[32];
    format_utc_hms(cs->points[cs->count - 1].utc, x_end_lbl, 32);
    WCHAR x_start_lbl[32];
    StringCchPrintfW(x_start_lbl, 32, L"-%u s", (unsigned)range_sec);
    SetTextColor(mem_dc, muted_color);
    RECT xrc_l = { plot.left, plot.bottom + 2, plot.left + scale_px(80, dpi), h };
    RECT xrc_r = { plot.right - scale_px(80, dpi), plot.bottom + 2, plot.right, h };
    DrawTextW(mem_dc, x_start_lbl, -1, &xrc_l, DT_LEFT | DT_TOP | DT_SINGLELINE);
    DrawTextW(mem_dc, x_end_lbl, -1, &xrc_r, DT_RIGHT | DT_TOP | DT_SINGLELINE);

    /* Plot read (solid, 2px) and write (dashed, 1px) with gaps */
    int read_w = scale_px(2, dpi);
    if (read_w < 1) {
        read_w = 1;
    }
    HPEN read_pen = CreatePen(PS_SOLID, read_w, read_color);
    HPEN write_pen = CreatePen(PS_DASH, 1, write_color);

    BOOL prev_read_valid = FALSE;
    BOOL prev_write_valid = FALSE;
    int prev_rx = 0, prev_ry = 0, prev_wx = 0, prev_wy = 0;

    size_t nearest_idx = cs->count;
    int nearest_dx = INT_MAX;

    for (size_t i = 0; i < cs->count; ++i) {
        const ChartPoint *pt = &cs->points[i];
        if (pt->qpc < start_qpc) {
            prev_read_valid = FALSE;
            prev_write_valid = FALSE;
            continue;
        }
        double frac_x = (double)(pt->qpc - start_qpc) / (double)window_qpc;
        if (frac_x < 0.0) frac_x = 0.0;
        if (frac_x > 1.0) frac_x = 1.0;
        int px = plot.left + (int)(frac_x * (double)plot_w);

        if (cs->hover_active && cs->hover_x >= plot.left && cs->hover_x <= plot.right) {
            int dx = abs(px - cs->hover_x);
            if (dx < nearest_dx) {
                nearest_dx = dx;
                nearest_idx = i;
            }
        }

        if (pt->gap_before) {
            prev_read_valid = FALSE;
            prev_write_valid = FALSE;
        }

        if (pt->read_ok) {
            double fy = pt->read_bps / max_y;
            if (fy < 0.0) fy = 0.0;
            if (fy > 1.0) fy = 1.0;
            int py = plot.bottom - (int)(fy * (double)plot_h);
            old_pen = (HPEN)SelectObject(mem_dc, read_pen);
            if (prev_read_valid) {
                MoveToEx(mem_dc, prev_rx, prev_ry, NULL);
                LineTo(mem_dc, px, py);
            } else {
                SetPixel(mem_dc, px, py, read_color);
            }
            SelectObject(mem_dc, old_pen);
            prev_rx = px;
            prev_ry = py;
            prev_read_valid = TRUE;
        } else {
            prev_read_valid = FALSE;
        }

        if (pt->write_ok) {
            double fy = pt->write_bps / max_y;
            if (fy < 0.0) fy = 0.0;
            if (fy > 1.0) fy = 1.0;
            int py = plot.bottom - (int)(fy * (double)plot_h);
            old_pen = (HPEN)SelectObject(mem_dc, write_pen);
            if (prev_write_valid) {
                MoveToEx(mem_dc, prev_wx, prev_wy, NULL);
                LineTo(mem_dc, px, py);
            } else {
                SetPixel(mem_dc, px, py, write_color);
            }
            SelectObject(mem_dc, old_pen);
            prev_wx = px;
            prev_wy = py;
            prev_write_valid = TRUE;
        } else {
            prev_write_valid = FALSE;
        }

        if (pt->mark_start || pt->mark_exit) {
            HPEN mk_pen = CreatePen(PS_DOT, 1, text_color);
            old_pen = (HPEN)SelectObject(mem_dc, mk_pen);
            MoveToEx(mem_dc, px, plot.top + 1, NULL);
            LineTo(mem_dc, px, plot.bottom - 1);
            SelectObject(mem_dc, old_pen);
            DeleteObject(mk_pen);

            RECT mrc = { px + 2, plot.top + 2, px + scale_px(18, dpi), plot.top + scale_px(18, dpi) };
            SetTextColor(mem_dc, text_color);
            DrawTextW(mem_dc, pt->mark_start ? L"S" : L"X", -1, &mrc, DT_LEFT | DT_TOP | DT_SINGLELINE);
        }
    }

    DeleteObject(read_pen);
    DeleteObject(write_pen);

    /* Hover readout for nearest real sample (no interpolation) */
    if (cs->hover_active && nearest_idx < cs->count) {
        const ChartPoint *pt = &cs->points[nearest_idx];
        double frac_x = (double)(pt->qpc - start_qpc) / (double)window_qpc;
        int px = plot.left + (int)(frac_x * (double)plot_w);

        HPEN cross_pen = CreatePen(PS_DOT, 1, muted_color);
        old_pen = (HPEN)SelectObject(mem_dc, cross_pen);
        MoveToEx(mem_dc, px, plot.top + 1, NULL);
        LineTo(mem_dc, px, plot.bottom - 1);
        SelectObject(mem_dc, old_pen);
        DeleteObject(cross_pen);

        WCHAR tbuf[32], rbuf[64], wbuf[64], tip[192];
        format_utc_hms(pt->utc, tbuf, 32);
        if (pt->read_ok) {
            format_byte_rate(pt->read_bps, rbuf, 64);
        } else {
            StringCchCopyW(rbuf, 64, L"unavailable");
        }
        if (pt->write_ok) {
            format_byte_rate(pt->write_bps, wbuf, 64);
        } else {
            StringCchCopyW(wbuf, 64, L"unavailable");
        }
        StringCchPrintfW(tip, 192, L"%s | R: %s | W: %s", tbuf, rbuf, wbuf);

        RECT box = { plot.left + 4, plot.top + 4, plot.right - 4, plot.top + scale_px(22, dpi) };
        HBRUSH tip_bg = CreateSolidBrush(bg_color);
        FillRect(mem_dc, &box, tip_bg);
        DeleteObject(tip_bg);
        SetTextColor(mem_dc, text_color);
        DrawTextW(mem_dc, tip, -1, &box, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

blit:
    if (old_font != NULL) {
        SelectObject(mem_dc, old_font);
    }
    BitBlt(target_dc, 0, 0, w, h, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(mem_bmp);
    DeleteDC(mem_dc);
}

static LRESULT CALLBACK chart_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_CREATE:
        cs = (ChartState *)calloc(1, sizeof(ChartState));
        if (cs == NULL) {
            return -1;
        }
        cs->range_sec = 300;
        cs->dpi       = USER_DEFAULT_SCREEN_DPI;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc = {0};
        GetClientRect(hwnd, &rc);
        if (cs != NULL) {
            paint_chart(hwnd, cs, hdc, &rc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (cs != NULL) {
            cs->hover_active = TRUE;
            cs->hover_x = (short)LOWORD(lp);
            cs->hover_y = (short)HIWORD(lp);
            if (!cs->tracking_mouse) {
                TRACKMOUSEEVENT tme = {0};
                tme.cbSize    = sizeof(tme);
                tme.dwFlags   = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) {
                    cs->tracking_mouse = TRUE;
                }
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (cs != NULL) {
            cs->hover_active   = FALSE;
            cs->tracking_mouse = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SYSCOLORCHANGE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_NCDESTROY:
        if (cs != NULL) {
            free(cs->points);
            free(cs);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

BOOL chart_register_class(HINSTANCE instance)
{
    WNDCLASSEXW wc = {0};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = chart_wnd_proc;
    wc.hInstance     = instance;
    wc.hCursor       = LoadCursorW(NULL, IDC_CROSS);
    wc.hbrBackground = NULL;
    wc.lpszClassName = CHART_WINDOW_CLASS;
    return (RegisterClassExW(&wc) != 0);
}

HWND chart_create(HWND parent, HINSTANCE instance, int control_id)
{
    return CreateWindowExW(
        0,
        CHART_WINDOW_CLASS,
        L"",
        WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0,
        parent,
        (HMENU)(INT_PTR)control_id,
        instance,
        NULL);
}

void chart_set_title(HWND hwnd, const WCHAR *title)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (cs == NULL) {
        return;
    }
    StringCchCopyW(cs->title, 128, (title != NULL) ? title : L"");
    InvalidateRect(hwnd, NULL, FALSE);
}

void chart_set_empty_text(HWND hwnd, const WCHAR *text)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (cs == NULL) {
        return;
    }
    StringCchCopyW(cs->empty_text, 192, (text != NULL) ? text : L"");
    InvalidateRect(hwnd, NULL, FALSE);
}

void chart_set_range(HWND hwnd, UINT range_sec, LONGLONG qpc_freq)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (cs == NULL) {
        return;
    }
    cs->range_sec = range_sec;
    cs->qpc_freq  = qpc_freq;
    InvalidateRect(hwnd, NULL, FALSE);
}

void chart_set_points(HWND hwnd, const ChartPoint *points, size_t count)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (cs == NULL) {
        return;
    }
    free(cs->points);
    cs->points = NULL;
    cs->count  = 0;

    if (points != NULL && count > 0 && count <= SIZE_MAX / sizeof(ChartPoint)) {
        ChartPoint *copy = (ChartPoint *)malloc(count * sizeof(ChartPoint));
        if (copy != NULL) {
            memcpy(copy, points, count * sizeof(ChartPoint));
            cs->points = copy;
            cs->count  = count;
        }
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

void chart_apply_dpi(HWND hwnd, HFONT font, UINT dpi)
{
    ChartState *cs = (ChartState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (cs == NULL) {
        return;
    }
    cs->font = font;
    cs->dpi  = (dpi != 0) ? dpi : USER_DEFAULT_SCREEN_DPI;
    InvalidateRect(hwnd, NULL, FALSE);
}
