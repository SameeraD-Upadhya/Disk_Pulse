#ifndef DISKPULSE_COLLECT_DISK_H
#define DISKPULSE_COLLECT_DISK_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

typedef struct DiskList {
    DiskRow *rows;
    size_t   count;
    size_t   capacity;
} DiskList;

typedef struct DiskCollector DiskCollector;

void           disk_list_init(DiskList *list);
void           disk_list_destroy(DiskList *list);
DiskCollector *disk_collector_create(DWORD *out_error);
void           disk_collector_destroy(DiskCollector *collector);
void           disk_collector_reset(DiskCollector *collector);
BOOL           disk_collector_collect(DiskCollector *collector,
                                      DiskList *out_list,
                                      DWORD *out_error);

#endif
