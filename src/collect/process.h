#ifndef DISKPULSE_COLLECT_PROCESS_H
#define DISKPULSE_COLLECT_PROCESS_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

typedef struct ProcessList {
    ProcessRow *rows;
    size_t      count;
    size_t      capacity;
} ProcessList;

void process_list_init(ProcessList *list);
void process_list_destroy(ProcessList *list);
BOOL collect_processes(ProcessList *out_list, DWORD *out_error);

#endif
