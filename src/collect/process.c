#include "collect/process.h"

#include <stdint.h>
#include <stdlib.h>
#include <strsafe.h>
#include <tlhelp32.h>
#include "core/clock.h"
#include "core/handle.h"

void process_list_init(ProcessList *list)
{
    if (list == NULL) {
        return;
    }
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

void process_list_destroy(ProcessList *list)
{
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        process_row_destroy(&list->rows[i]);
    }
    free(list->rows);
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

static BOOL process_list_reserve(ProcessList *list, size_t needed)
{
    if (needed <= list->capacity) {
        return TRUE;
    }
    size_t new_cap = (list->capacity == 0) ? 256 : list->capacity;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            return FALSE;
        }
        new_cap *= 2;
    }
    if (new_cap > SIZE_MAX / sizeof(ProcessRow)) {
        return FALSE;
    }
    ProcessRow *resized = (ProcessRow *)realloc(list->rows, new_cap * sizeof(ProcessRow));
    if (resized == NULL) {
        return FALSE;
    }
    list->rows     = resized;
    list->capacity = new_cap;
    return TRUE;
}

static DpStatus map_process_error(DWORD pid, DWORD err)
{
    if (err == ERROR_ACCESS_DENIED) {
        return DP_STATUS_ACCESS_DENIED;
    }
    if (err == ERROR_INVALID_PARAMETER) {
        /* PID 0 (System Idle Process) cannot be opened from user mode. */
        return (pid == 0) ? DP_STATUS_ACCESS_DENIED : DP_STATUS_EXITED;
    }
    return DP_STATUS_QUERY_FAILED;
}

static BOOL query_image_path(HANDLE proc,
                             DWORD pid,
                             WCHAR **path_buf,
                             size_t *path_cap,
                             ProcessRow *row,
                             DWORD *out_oom_err)
{
    const size_t max_cap = 32768;

    for (;;) {
        DWORD len = (DWORD)(*path_cap);
        if (QueryFullProcessImageNameW(proc, 0, *path_buf, &len)) {
            size_t alloc_chars = (size_t)len + 1;
            if (alloc_chars == 0 || alloc_chars > SIZE_MAX / sizeof(WCHAR)) {
                *out_oom_err = ERROR_OUTOFMEMORY;
                return FALSE;
            }
            WCHAR *copy = (WCHAR *)malloc(alloc_chars * sizeof(WCHAR));
            if (copy == NULL) {
                *out_oom_err = ERROR_OUTOFMEMORY;
                return FALSE;
            }
            StringCchCopyW(copy, alloc_chars, *path_buf);
            row->image_path        = copy;
            row->image_path_status = DP_STATUS_OK;
            row->image_path_error  = ERROR_SUCCESS;
            return TRUE;
        }

        DWORD qerr = GetLastError();
        if (qerr == ERROR_INSUFFICIENT_BUFFER && *path_cap < max_cap) {
            size_t next_cap = (*path_cap <= max_cap / 2) ? (*path_cap * 2) : max_cap;
            if (next_cap > SIZE_MAX / sizeof(WCHAR)) {
                *out_oom_err = ERROR_OUTOFMEMORY;
                return FALSE;
            }
            WCHAR *resized = (WCHAR *)realloc(*path_buf, next_cap * sizeof(WCHAR));
            if (resized == NULL) {
                *out_oom_err = ERROR_OUTOFMEMORY;
                return FALSE;
            }
            *path_buf = resized;
            *path_cap = next_cap;
            continue;
        }

        row->image_path        = NULL;
        row->image_path_status = map_process_error(pid, qerr);
        row->image_path_error  = qerr;
        return TRUE;
    }
}

BOOL collect_processes(ProcessList *out_list, DWORD *out_error)
{
    BOOL        ok       = FALSE;
    DWORD       err      = ERROR_SUCCESS;
    HANDLE      snap     = INVALID_HANDLE_VALUE;
    HANDLE      proc     = NULL;
    WCHAR      *path_buf = NULL;
    size_t      path_cap = 1024;
    ProcessList tmp;

    process_list_init(&tmp);
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }
    if (out_list == NULL) {
        err = ERROR_INVALID_PARAMETER;
        goto cleanup;
    }

    path_buf = (WCHAR *)malloc(path_cap * sizeof(WCHAR));
    if (path_buf == NULL) {
        err = ERROR_OUTOFMEMORY;
        goto cleanup;
    }

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        err = GetLastError();
        goto cleanup;
    }

    PROCESSENTRY32W pe = {0};
    pe.dwSize = sizeof(pe);

    if (!Process32FirstW(snap, &pe)) {
        err = GetLastError();
        goto cleanup;
    }

    do {
        if (tmp.count == SIZE_MAX || !process_list_reserve(&tmp, tmp.count + 1)) {
            err = ERROR_OUTOFMEMORY;
            goto cleanup;
        }

        ProcessRow row = {0};
        row.id.pid           = pe.th32ProcessID;
        row.id.creation_time = 0;
        StringCchCopyW(row.name, MAX_PATH, pe.szExeFile);
        row.status              = DP_STATUS_OK;
        row.error               = ERROR_SUCCESS;
        row.read_bytes_per_sec  = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
        row.write_bytes_per_sec = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
        row.read_ops_per_sec    = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);
        row.write_ops_per_sec   = metric_unavailable(DP_STATUS_WAITING, ERROR_SUCCESS);

        proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (proc == NULL) {
            DWORD open_err = GetLastError();
            row.status              = map_process_error(pe.th32ProcessID, open_err);
            row.error               = open_err;
            row.image_path          = NULL;
            row.image_path_status   = row.status;
            row.image_path_error    = row.error;
            row.io.status           = row.status;
            row.io.error            = row.error;
            row.read_bytes_per_sec  = metric_unavailable(row.status, row.error);
            row.write_bytes_per_sec = metric_unavailable(row.status, row.error);
            row.read_ops_per_sec    = metric_unavailable(row.status, row.error);
            row.write_ops_per_sec   = metric_unavailable(row.status, row.error);
        } else {
            FILETIME ft_create = {0};
            FILETIME ft_exit   = {0};
            FILETIME ft_kernel = {0};
            FILETIME ft_user   = {0};
            if (GetProcessTimes(proc, &ft_create, &ft_exit, &ft_kernel, &ft_user)) {
                row.id.creation_time = ((ULONGLONG)ft_create.dwHighDateTime << 32) |
                                       (ULONGLONG)ft_create.dwLowDateTime;
            } else {
                DWORD times_err = GetLastError();
                row.status              = map_process_error(pe.th32ProcessID, times_err);
                row.error               = times_err;
                row.read_bytes_per_sec  = metric_unavailable(row.status, row.error);
                row.write_bytes_per_sec = metric_unavailable(row.status, row.error);
                row.read_ops_per_sec    = metric_unavailable(row.status, row.error);
                row.write_ops_per_sec   = metric_unavailable(row.status, row.error);
            }
            IO_COUNTERS ioc = {0};
            if (GetProcessIoCounters(proc, &ioc)) {
                row.io.read_ops    = ioc.ReadOperationCount;
                row.io.write_ops   = ioc.WriteOperationCount;
                row.io.other_ops   = ioc.OtherOperationCount;
                row.io.read_bytes  = ioc.ReadTransferCount;
                row.io.write_bytes = ioc.WriteTransferCount;
                row.io.other_bytes = ioc.OtherTransferCount;
                row.io.status      = DP_STATUS_OK;
                row.io.error       = ERROR_SUCCESS;
                row.sample_qpc     = clock_now();
            } else {
                DWORD io_err = GetLastError();
                row.io.status           = map_process_error(pe.th32ProcessID, io_err);
                row.io.error            = io_err;
                row.read_bytes_per_sec  = metric_unavailable(row.io.status, row.io.error);
                row.write_bytes_per_sec = metric_unavailable(row.io.status, row.io.error);
                row.read_ops_per_sec    = metric_unavailable(row.io.status, row.io.error);
                row.write_ops_per_sec   = metric_unavailable(row.io.status, row.io.error);
            }
            DWORD oom_err = ERROR_SUCCESS;
            if (!query_image_path(proc, pe.th32ProcessID, &path_buf, &path_cap, &row, &oom_err)) {
                err = oom_err;
                goto cleanup;
            }
            handle_close(&proc);
        }

        tmp.rows[tmp.count++] = row;
    } while (Process32NextW(snap, &pe));

    DWORD next_err = GetLastError();
    if (next_err != ERROR_NO_MORE_FILES) {
        err = next_err;
        goto cleanup;
    }

    process_list_destroy(out_list);
    *out_list = tmp;
    process_list_init(&tmp);
    ok = TRUE;

cleanup:
    free(path_buf);
    handle_close(&proc);
    handle_close(&snap);
    process_list_destroy(&tmp);
    if (!ok && out_error != NULL) {
        *out_error = err;
    }
    return ok;
}
