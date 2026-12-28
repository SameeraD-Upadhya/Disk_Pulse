#define COBJMACROS
#include "export/csv.h"

#include <locale.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strsafe.h>
#include <wchar.h>
#include "core/handle.h"

typedef struct ByteBuf {
    char  *data;
    size_t len;
    size_t cap;
    BOOL   failed;
} ByteBuf;

static BOOL bb_reserve(ByteBuf *b, size_t extra)
{
    if (b->failed) {
        return FALSE;
    }
    if (extra > SIZE_MAX - b->len) {
        b->failed = TRUE;
        return FALSE;
    }
    size_t needed = b->len + extra;
    if (needed <= b->cap) {
        return TRUE;
    }
    size_t new_cap = (b->cap == 0) ? 4096 : b->cap;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            b->failed = TRUE;
            return FALSE;
        }
        new_cap *= 2;
    }
    char *resized = (char *)realloc(b->data, new_cap);
    if (resized == NULL) {
        b->failed = TRUE;
        return FALSE;
    }
    b->data = resized;
    b->cap  = new_cap;
    return TRUE;
}

static void bb_append_bytes(ByteBuf *b, const void *src, size_t n)
{
    if (n == 0 || !bb_reserve(b, n)) {
        return;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void bb_append_cstr(ByteBuf *b, const char *s)
{
    if (s != NULL) {
        bb_append_bytes(b, s, strlen(s));
    }
}

static void bb_append_csv_utf8(ByteBuf *b, const char *s, BOOL neutralize_formula)
{
    if (s == NULL || s[0] == '\0') {
        return;
    }
    BOOL needs_prefix = neutralize_formula &&
                        (s[0] == '=' || s[0] == '+' || s[0] == '-' || s[0] == '@');
    BOOL needs_quote = needs_prefix;
    for (const char *p = s; *p != '\0'; ++p) {
        if (*p == ',' || *p == '"' || *p == '\r' || *p == '\n') {
            needs_quote = TRUE;
            break;
        }
    }
    if (!needs_quote) {
        bb_append_cstr(b, s);
        return;
    }
    bb_append_bytes(b, "\"", 1);
    if (needs_prefix) {
        bb_append_bytes(b, "'", 1);
    }
    for (const char *p = s; *p != '\0'; ++p) {
        if (*p == '"') {
            bb_append_bytes(b, "\"\"", 2);
        } else {
            bb_append_bytes(b, p, 1);
        }
    }
    bb_append_bytes(b, "\"", 1);
}

static void bb_append_csv_wide(ByteBuf *b, const WCHAR *ws, BOOL neutralize_formula)
{
    if (ws == NULL || ws[0] == L'\0') {
        return;
    }
    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (utf8_len <= 1) {
        return;
    }
    char *tmp = (char *)malloc((size_t)utf8_len);
    if (tmp == NULL) {
        b->failed = TRUE;
        return;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, ws, -1, tmp, utf8_len, NULL, NULL) > 0) {
        bb_append_csv_utf8(b, tmp, neutralize_formula);
    }
    free(tmp);
}

static void bb_append_metric(ByteBuf *b, const DpMetric *m, int decimals)
{
    double val = 0.0;
    if (!metric_read(m, &val)) {
        return; /* Empty string for unavailable metrics, never 0. */
    }
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.*f", decimals, val);
    if (n <= 0) {
        return;
    }
    /* Force '.' decimal separator regardless of CRT locale. */
    for (int i = 0; i < n && buf[i] != '\0'; ++i) {
        if (buf[i] == ',') {
            buf[i] = '.';
        }
    }
    bb_append_bytes(b, buf, (size_t)n);
}

static void format_iso8601_utc(FILETIME ft, char *buf, size_t len)
{
    SYSTEMTIME st = {0};
    if (FileTimeToSystemTime(&ft, &st)) {
        snprintf(
            buf, len,
            "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    } else {
        buf[0] = '\0';
    }
}

static const char *status_text_utf8(DpStatus status)
{
    switch (status) {
    case DP_STATUS_OK:
        return "ok";
    case DP_STATUS_WAITING:
        return "waiting";
    case DP_STATUS_ACCESS_DENIED:
        return "unavailable: access denied";
    case DP_STATUS_EXITED:
        return "unavailable: exited";
    case DP_STATUS_QUERY_FAILED:
    default:
        return "unavailable: query failed";
    }
}

ExportDestKind export_classify_destination(const WCHAR *path,
                                           const DiskList *disks,
                                           WCHAR *out_drive,
                                           size_t out_drive_len)
{
    if (out_drive != NULL && out_drive_len > 0) {
        StringCchCopyW(out_drive, out_drive_len, L"unknown");
    }
    if (path == NULL || path[0] == L'\0') {
        return DEST_UNKNOWN;
    }
    /* UNC or extended network paths */
    if (path[0] == L'\\' && path[1] == L'\\') {
        return DEST_UNKNOWN;
    }

    WCHAR vol_path[MAX_PATH] = {0};
    if (!GetVolumePathNameW(path, vol_path, MAX_PATH)) {
        return DEST_UNKNOWN;
    }

    UINT drive_type = GetDriveTypeW(vol_path);
    if (drive_type == DRIVE_REMOTE || drive_type == DRIVE_UNKNOWN || drive_type == DRIVE_NO_ROOT_DIR) {
        return DEST_UNKNOWN;
    }

    /* Mounted folders (e.g. C:\mnt\disk\) are not reliably mapped by simple drive letter. */
    size_t vlen = wcslen(vol_path);
    if (!(vlen == 3 && vol_path[1] == L':' && vol_path[2] == L'\\' &&
          ((vol_path[0] >= L'A' && vol_path[0] <= L'Z') || (vol_path[0] >= L'a' && vol_path[0] <= L'z')))) {
        return DEST_UNKNOWN;
    }

    WCHAR letter_token[4] = { (WCHAR)towupper(vol_path[0]), L':', L'\0', L'\0' };
    if (out_drive != NULL && out_drive_len > 0) {
        StringCchCopyW(out_drive, out_drive_len, letter_token);
    }

    if (disks != NULL) {
        for (size_t i = 0; i < disks->count; ++i) {
            const DiskRow *d = &disks->rows[i];
            if (d->drive_letters[0] != L'\0') {
                const WCHAR *p = d->drive_letters;
                for (; *p != L'\0'; ++p) {
                    if (_wcsnicmp(p, letter_token, 2) == 0) {
                        return DEST_MONITORED_DISK;
                    }
                }
            }
        }
    }

    return DEST_OTHER_LOCAL_DISK;
}

BOOL export_run_save_dialog(HWND owner, WCHAR *out_path, size_t out_path_len)
{
    if (out_path == NULL || out_path_len == 0) {
        return FALSE;
    }
    out_path[0] = L'\0';

    IFileSaveDialog *dlg = NULL;
    IShellItem *item = NULL;
    PWSTR selected_path = NULL;
    BOOL ok = FALSE;

    HRESULT hr = CoCreateInstance(
        &CLSID_FileSaveDialog,
        NULL,
        CLSCTX_INPROC_SERVER,
        &IID_IFileSaveDialog,
        (void **)&dlg);
    if (FAILED(hr) || dlg == NULL) {
        goto cleanup;
    }

    DWORD opts = 0;
    hr = IFileSaveDialog_GetOptions(dlg, &opts);
    if (SUCCEEDED(hr)) {
        IFileSaveDialog_SetOptions(
            dlg,
            opts | FOS_DONTADDTORECENT | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    }

    COMDLG_FILTERSPEC filter = { L"CSV files (*.csv)", L"*.csv" };
    IFileSaveDialog_SetFileTypes(dlg, 1, &filter);
    IFileSaveDialog_SetDefaultExtension(dlg, L"csv");
    IFileSaveDialog_SetTitle(dlg, L"Export DiskPulse history (CSV)");

    hr = IFileSaveDialog_Show(dlg, owner);
    if (FAILED(hr)) {
        goto cleanup;
    }

    hr = IFileSaveDialog_GetResult(dlg, &item);
    if (FAILED(hr) || item == NULL) {
        goto cleanup;
    }

    hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &selected_path);
    if (FAILED(hr) || selected_path == NULL) {
        goto cleanup;
    }

    if (SUCCEEDED(StringCchCopyW(out_path, out_path_len, selected_path))) {
        ok = TRUE;
    }

cleanup:
    if (selected_path != NULL) {
        CoTaskMemFree(selected_path);
    }
    if (item != NULL) {
        IShellItem_Release(item);
    }
    if (dlg != NULL) {
        IFileSaveDialog_Release(dlg);
    }
    return ok;
}

static BOOL build_csv_buffer(Snapshot *const *snaps, size_t snap_count, ByteBuf *out)
{
    static const unsigned char utf8_bom[3] = { 0xEF, 0xBB, 0xBF };
    bb_append_bytes(out, utf8_bom, 3);
    bb_append_cstr(
        out,
        "timestamp_utc,sample_index,gap_before,truncated,record_type,"
        "name_or_instance,pid,status,read_bytes_per_sec,write_bytes_per_sec,"
        "read_ops_per_sec,write_ops_per_sec,read_latency_sec,write_latency_sec,queue_length\r\n");

    char ts[64];
    char num[64];

    for (size_t i = 0; i < snap_count; ++i) {
        const Snapshot *s = snaps[i];
        if (s == NULL) {
            continue;
        }
        format_iso8601_utc(s->utc_time, ts, sizeof(ts));

        for (size_t d = 0; d < s->disks.count; ++d) {
            const DiskRow *dr = &s->disks.rows[d];
            bb_append_cstr(out, ts);
            snprintf(num, sizeof(num), ",%llu,%d,%d,disk,",
                     (unsigned long long)s->sample_index,
                     s->gap_before ? 1 : 0,
                     s->truncated ? 1 : 0);
            bb_append_cstr(out, num);
            bb_append_csv_wide(out, dr->instance_name, TRUE);
            bb_append_cstr(out, ",,");
            bb_append_csv_utf8(out, status_text_utf8(dr->read_bytes_per_sec.status), FALSE);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->read_bytes_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->write_bytes_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->read_ops_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->write_ops_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->read_latency_sec, 6);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->write_latency_sec, 6);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &dr->queue_length, 2);
            bb_append_bytes(out, "\r\n", 2);
        }

        for (size_t p = 0; p < s->processes.count; ++p) {
            const ProcessRow *pr = &s->processes.rows[p];
            bb_append_cstr(out, ts);
            snprintf(num, sizeof(num), ",%llu,%d,%d,process,",
                     (unsigned long long)s->sample_index,
                     s->gap_before ? 1 : 0,
                     s->truncated ? 1 : 0);
            bb_append_cstr(out, num);
            bb_append_csv_wide(out, pr->name, TRUE);
            snprintf(num, sizeof(num), ",%lu,", (unsigned long)pr->id.pid);
            bb_append_cstr(out, num);
            DpStatus row_st = pr->status;
            if (row_st == DP_STATUS_OK && pr->io.status != DP_STATUS_OK) {
                row_st = pr->io.status;
            } else if (row_st == DP_STATUS_OK) {
                row_st = pr->read_bytes_per_sec.status;
            }
            bb_append_csv_utf8(out, status_text_utf8(row_st), FALSE);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &pr->read_bytes_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &pr->write_bytes_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &pr->read_ops_per_sec, 2);
            bb_append_bytes(out, ",", 1);
            bb_append_metric(out, &pr->write_ops_per_sec, 2);
            bb_append_bytes(out, ",,,\r\n", 5);
        }
    }

    return !out->failed;
}

BOOL export_write_csv_with_prompts(HWND owner,
                                   Snapshot *const *snaps,
                                   size_t snap_count,
                                   const DiskList *current_disks)
{
    WCHAR path[MAX_PATH * 2] = {0};
    if (!export_run_save_dialog(owner, path, MAX_PATH * 2)) {
        return FALSE;
    }

    WCHAR drive_lbl[64] = {0};
    ExportDestKind kind = export_classify_destination(path, current_disks, drive_lbl, 64);

    WCHAR msg[1024];
    StringCchPrintfW(
        msg, 1024,
        L"Export %zu sample(s) to:\n%s\n\nFormat: CSV (UTF-8 with BOM)\nDestination drive: %s\n\nProceed?",
        snap_count,
        path,
        drive_lbl);
    if (MessageBoxW(owner, msg, L"Confirm CSV Export", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        return FALSE;
    }

    if (kind == DEST_MONITORED_DISK || kind == DEST_UNKNOWN) {
        const WCHAR *reason = (kind == DEST_MONITORED_DISK)
                                  ? L"This destination is on a currently monitored disk. Writing here adds I/O to the disk being observed."
                                  : L"The destination drive could not be mapped reliably (network, mounted folder, or unknown). Writing here may add I/O to a monitored disk.";
        StringCchPrintfW(msg, 1024, L"%s\n\nWrite to:\n%s ?", reason, path);
        if (MessageBoxW(owner, msg, L"Destination Disk Warning", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
            return FALSE;
        }
    }

    ByteBuf buf = {0};
    if (!build_csv_buffer(snaps, snap_count, &buf)) {
        free(buf.data);
        MessageBoxW(owner, L"Out of memory serialising CSV export.", L"Export Failed", MB_OK | MB_ICONERROR);
        return FALSE;
    }

    HANDLE hf = CreateFileW(
        path,
        GENERIC_WRITE,
        0,
        NULL,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        free(buf.data);
        StringCchPrintfW(msg, 1024, L"Unable to create export file (error %lu).", (unsigned long)err);
        MessageBoxW(owner, msg, L"Export Failed", MB_OK | MB_ICONERROR);
        return FALSE;
    }

    BOOL ok = TRUE;
    DWORD write_err = ERROR_SUCCESS;
    size_t offset = 0;
    while (offset < buf.len) {
        size_t remain = buf.len - offset;
        DWORD chunk = (remain > 1048576u) ? 1048576u : (DWORD)remain;
        DWORD written = 0;
        if (!WriteFile(hf, buf.data + offset, chunk, &written, NULL) || written != chunk) {
            write_err = GetLastError();
            ok = FALSE;
            break;
        }
        offset += written;
    }
    if (ok && !FlushFileBuffers(hf)) {
        write_err = GetLastError();
        ok = FALSE;
    }

    handle_close(&hf);
    free(buf.data);

    if (!ok) {
        StringCchPrintfW(
            msg, 1024,
            L"Write failed (error %lu).\nThe file may be incomplete:\n%s",
            (unsigned long)write_err,
            path);
        MessageBoxW(owner, msg, L"Export Incomplete", MB_OK | MB_ICONERROR);
        return FALSE;
    }

    StringCchPrintfW(msg, 1024, L"Export complete (%zu samples):\n%s", snap_count, path);
    MessageBoxW(owner, msg, L"Export Complete", MB_OK | MB_ICONINFORMATION);
    return TRUE;
}
