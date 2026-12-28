#ifndef DISKPULSE_COLLECT_DISK_H
#define DISKPULSE_COLLECT_DISK_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

typedef struct DiskCollector DiskCollector;

void           disk_parse_instance_name(const WCHAR *raw,
                                        BOOL *has_disk_number,
                                        DWORD *disk_number,
                                        WCHAR *letters_buf,
                                        size_t letters_len);
DiskCollector *disk_collector_create(DWORD *out_error);
void           disk_collector_destroy(DiskCollector *collector);
void           disk_collector_reset(DiskCollector *collector);
BOOL           disk_collector_collect(DiskCollector *collector,
                                      DiskList *out_list,
                                      DWORD *out_error);

#endif
