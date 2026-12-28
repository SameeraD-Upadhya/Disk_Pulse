#ifndef DISKPULSE_CORE_SAMPLER_H
#define DISKPULSE_CORE_SAMPLER_H

#include <stddef.h>
#include <windows.h>
#include "core/snapshot.h"
#include "core/state.h"

typedef struct Sampler Sampler;

typedef struct SamplerStatus {
    AppState  state;
    ULONGLONG sample_count;
    ULONGLONG dropped_display_count;
    double    last_duration_ms;
    UINT      interval_sec;
    UINT      retention_min;
    size_t    history_count;
    size_t    history_capacity;
    BOOL      overload_paused;
    BOOL      pdh_available;
    DWORD     pdh_error;
    WCHAR     error_msg[256];
} SamplerStatus;

Sampler  *sampler_create(HWND notify_hwnd, UINT notify_msg);
void      sampler_destroy(Sampler *sampler);

BOOL      sampler_start(Sampler *sampler, BOOL clear_history);
BOOL      sampler_stop(Sampler *sampler);
BOOL      sampler_pause(Sampler *sampler);
BOOL      sampler_resume(Sampler *sampler);
BOOL      sampler_set_interval(Sampler *sampler, UINT seconds);
BOOL      sampler_set_retention(Sampler *sampler, UINT minutes);
void      sampler_request_rebaseline(Sampler *sampler);

Snapshot *sampler_take_latest(Sampler *sampler);
BOOL      sampler_copy_history(Sampler *sampler, Snapshot ***out_snaps, size_t *out_count);
void      sampler_get_status(Sampler *sampler, SamplerStatus *out_status);

#endif
