#ifndef DISKPULSE_CORE_TYPES_H
#define DISKPULSE_CORE_TYPES_H

#include <stddef.h>
#include <windows.h>

typedef enum DpStatus {
    DP_STATUS_OK = 0,
    DP_STATUS_WAITING,
    DP_STATUS_ACCESS_DENIED,
    DP_STATUS_EXITED,
    DP_STATUS_QUERY_FAILED
} DpStatus;

typedef struct DpMetric {
    double   value;
    DpStatus status;
    DWORD    error;
} DpMetric;

typedef struct ProcessId {
    DWORD     pid;
    ULONGLONG creation_time;
} ProcessId;

typedef struct ProcessIoCounters {
    ULONGLONG read_ops;
    ULONGLONG write_ops;
    ULONGLONG other_ops;
    ULONGLONG read_bytes;
    ULONGLONG write_bytes;
    ULONGLONG other_bytes;
    DpStatus  status;
    DWORD     error;
} ProcessIoCounters;

typedef struct ProcessRow {
    ProcessId         id;
    WCHAR             name[MAX_PATH];
    DpStatus          status;
    DWORD             error;
    WCHAR            *image_path;
    DpStatus          image_path_status;
    DWORD             image_path_error;
    ProcessIoCounters io;
    LONGLONG          sample_qpc;
    DpMetric          read_bytes_per_sec;
    DpMetric          write_bytes_per_sec;
    DpMetric          read_ops_per_sec;
    DpMetric          write_ops_per_sec;
} ProcessRow;

typedef struct DiskRow {
    WCHAR    instance_name[128];
    BOOL     has_disk_number;
    DWORD    disk_number;
    WCHAR    drive_letters[64];
    DpMetric read_bytes_per_sec;
    DpMetric write_bytes_per_sec;
    DpMetric read_ops_per_sec;
    DpMetric write_ops_per_sec;
    DpMetric read_latency_sec;
    DpMetric write_latency_sec;
    DpMetric queue_length;
} DiskRow;

typedef struct ProcessList {
    ProcessRow *rows;
    size_t      count;
    size_t      capacity;
} ProcessList;

typedef struct DiskList {
    DiskRow *rows;
    size_t   count;
    size_t   capacity;
} DiskList;

typedef struct SelfMetrics {
    DpMetric cpu_pct;
    DpMetric working_set_bytes;
    DpMetric private_bytes;
    DpMetric io_bytes_per_sec;
    DpMetric sampling_delay_ms;
} SelfMetrics;

DpMetric metric_ok(double value);
DpMetric metric_unavailable(DpStatus status, DWORD error);
BOOL     metric_read(const DpMetric *metric, double *out_value);
BOOL     process_id_equal(ProcessId a, ProcessId b);
void     process_row_destroy(ProcessRow *row);
void     process_list_init(ProcessList *list);
void     process_list_destroy(ProcessList *list);
void     disk_list_init(DiskList *list);
void     disk_list_destroy(DiskList *list);

#endif
