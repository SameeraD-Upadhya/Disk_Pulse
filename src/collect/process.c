#include "collect/process.h"

#include <stdint.h>
#include <stdlib.h>
#include <strsafe.h>
#include <tlhelp32.h>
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

BOOL collect_processes(ProcessList *out_list, DWORD *out_error)
{
    BOOL        ok   = FALSE;
    DWORD       err  = ERROR_SUCCESS;
    HANDLE      snap = INVALID_HANDLE_VALUE;
    ProcessList tmp;

    process_list_init(&tmp);
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }
    if (out_list == NULL) {
        err = ERROR_INVALID_PARAMETER;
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
        row.status = DP_STATUS_OK;
        row.error  = ERROR_SUCCESS;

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
    handle_close(&snap);
    process_list_destroy(&tmp);
    if (!ok && out_error != NULL) {
        *out_error = err;
    }
    return ok;
}
