#ifndef DISKPULSE_EXPORT_CSV_H
#define DISKPULSE_EXPORT_CSV_H

#include <stddef.h>
#include <windows.h>
#include "core/snapshot.h"

typedef enum ExportDestKind {
    DEST_UNKNOWN = 0,
    DEST_OTHER_LOCAL_DISK,
    DEST_MONITORED_DISK
} ExportDestKind;

ExportDestKind export_classify_destination(const WCHAR *path,
                                           const DiskList *disks,
                                           WCHAR *out_drive,
                                           size_t out_drive_len);

BOOL export_run_save_dialog(HWND owner, WCHAR *out_path, size_t out_path_len);

BOOL export_write_csv_with_prompts(HWND owner,
                                   Snapshot *const *snaps,
                                   size_t snap_count,
                                   const DiskList *current_disks);

#endif
