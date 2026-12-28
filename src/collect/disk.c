#include "collect/disk.h"

#include <pdh.h>
#include <pdhmsg.h>
#include <stdlib.h>

struct DiskCollector {
    PDH_HQUERY query;
    BOOL       primed;
};

void disk_list_init(DiskList *list)
{
    if (list == NULL) {
        return;
    }
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

void disk_list_destroy(DiskList *list)
{
    if (list == NULL) {
        return;
    }
    free(list->rows);
    list->rows     = NULL;
    list->count    = 0;
    list->capacity = 0;
}

DiskCollector *disk_collector_create(DWORD *out_error)
{
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }

    DiskCollector *collector = (DiskCollector *)calloc(1, sizeof(DiskCollector));
    if (collector == NULL) {
        if (out_error != NULL) {
            *out_error = ERROR_OUTOFMEMORY;
        }
        return NULL;
    }

    PDH_STATUS st = PdhOpenQueryW(NULL, 0, &collector->query);
    if (st != ERROR_SUCCESS) {
        if (out_error != NULL) {
            *out_error = (DWORD)st;
        }
        disk_collector_destroy(collector);
        return NULL;
    }

    collector->primed = FALSE;
    return collector;
}

void disk_collector_destroy(DiskCollector *collector)
{
    if (collector == NULL) {
        return;
    }
    if (collector->query != NULL) {
        PdhCloseQuery(collector->query);
        collector->query = NULL;
    }
    free(collector);
}

void disk_collector_reset(DiskCollector *collector)
{
    if (collector == NULL) {
        return;
    }
    collector->primed = FALSE;
}

BOOL disk_collector_collect(DiskCollector *collector,
                            DiskList *out_list,
                            DWORD *out_error)
{
    if (out_error != NULL) {
        *out_error = ERROR_SUCCESS;
    }
    if (collector == NULL || collector->query == NULL || out_list == NULL) {
        if (out_error != NULL) {
            *out_error = ERROR_INVALID_PARAMETER;
        }
        return FALSE;
    }

    PDH_STATUS st = PdhCollectQueryData(collector->query);
    if (st != ERROR_SUCCESS) {
        if (out_error != NULL) {
            *out_error = (DWORD)st;
        }
        return FALSE;
    }

    DiskList tmp;
    disk_list_init(&tmp);
    disk_list_destroy(out_list);
    *out_list = tmp;
    collector->primed = TRUE;
    return TRUE;
}
