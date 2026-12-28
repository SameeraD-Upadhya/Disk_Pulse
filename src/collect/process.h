#ifndef DISKPULSE_COLLECT_PROCESS_H
#define DISKPULSE_COLLECT_PROCESS_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

BOOL collect_processes(ProcessList *out_list, DWORD *out_error);

#endif
