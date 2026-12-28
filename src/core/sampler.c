#include "core/sampler.h"

#include <process.h>
#include <stdlib.h>
#include <strsafe.h>
#include "collect/disk.h"
#include "collect/process.h"
#include "collect/self_mon.h"
#include "core/clock.h"
#include "core/handle.h"
#include "core/rates.h"
#include "core/ring.h"

struct Sampler {
    HWND           notify_hwnd;
    UINT           notify_msg;

    HANDLE         thread;
    HANDLE         stop_event;
    HANDLE         wake_event;
    HANDLE         timer;

    SRWLOCK        slot_lock;
    Snapshot      *latest_slot;
    ULONGLONG      dropped_display_count;

    SRWLOCK        history_lock;
    RingBuffer    *history;
    AppState       state;
    UINT           interval_sec;
    UINT           retention_min;
    ULONGLONG      sample_count;
    double         last_duration_ms;
    BOOL           need_rebaseline;
    BOOL           gap_next;
    BOOL           overload_paused;
    int            overload_streak;
    BOOL           pdh_available;
    DWORD          pdh_error;
    WCHAR          error_msg[256];

    MonoClock      clock;
    RateTable     *rates;
    DiskCollector *disk_collector;
    SelfMonitor    self_mon;
};

static size_t compute_ring_capacity(UINT retention_min, UINT interval_sec)
{
    if (interval_sec == 0) {
        interval_sec = 2;
    }
    size_t cap = ((size_t)retention_min * 60u) / (size_t)interval_sec;
    return (cap > 0) ? cap : 1;
}

static void arm_waitable_timer(HANDLE timer, UINT interval_sec)
{
    if (timer == NULL) {
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -((LONGLONG)interval_sec * 10000000LL);
    SetWaitableTimer(timer, &due, (LONG)(interval_sec * 1000u), NULL, NULL, FALSE);
}

static void cancel_waitable_timer(HANDLE timer)
{
    if (timer != NULL) {
        CancelWaitableTimer(timer);
    }
}

static void publish_snapshot(Sampler *s, Snapshot *snap)
{
    BOOL should_post = FALSE;

    AcquireSRWLockExclusive(&s->slot_lock);
    if (s->latest_slot != NULL) {
        snapshot_destroy(s->latest_slot);
        s->dropped_display_count++;
    } else {
        should_post = TRUE;
    }
    snap->dropped_display_count = s->dropped_display_count;
    s->latest_slot = snap;
    ReleaseSRWLockExclusive(&s->slot_lock);

    if (should_post && s->notify_hwnd != NULL) {
        PostMessageW(s->notify_hwnd, s->notify_msg, 0, 0);
    }
}

static void collect_one_sample(Sampler *s, BOOL do_rebaseline, BOOL mark_gap, UINT interval_sec)
{
    if (do_rebaseline) {
        rates_clear(s->rates);
        if (s->disk_collector != NULL) {
            disk_collector_reset(s->disk_collector);
        }
        self_monitor_reset(&s->self_mon);
    }

    LONGLONG start_qpc = clock_now();
    FILETIME utc_now = {0};
    GetSystemTimeAsFileTime(&utc_now);

    Snapshot *snap = snapshot_create();
    if (snap == NULL) {
        AcquireSRWLockExclusive(&s->history_lock);
        state_transition(&s->state, STATE_ERROR);
        StringCchCopyW(s->error_msg, 256, L"Out of memory allocating snapshot.");
        ReleaseSRWLockExclusive(&s->history_lock);
        return;
    }

    snap->utc_time   = utc_now;
    snap->mono_qpc   = start_qpc;
    snap->gap_before = mark_gap;

    DWORD proc_err = ERROR_SUCCESS;
    BOOL proc_ok = collect_processes(&snap->processes, &proc_err);
    if (proc_ok) {
        rates_update(s->rates, snap->processes.rows, snap->processes.count);
        snap->total_process_count = snap->processes.count;
    } else {
        snap->total_process_count = 0;
    }

    if (s->disk_collector != NULL) {
        DWORD disk_err = ERROR_SUCCESS;
        if (disk_collector_collect(s->disk_collector, &snap->disks, &disk_err)) {
            snap->pdh_available = TRUE;
            snap->pdh_error     = ERROR_SUCCESS;
        } else {
            snap->pdh_available = FALSE;
            snap->pdh_error     = disk_err;
        }
    } else {
        snap->pdh_available = FALSE;
        snap->pdh_error     = s->pdh_error;
    }

    LONGLONG end_qpc = clock_now();
    snap->collection_sec = clock_elapsed_seconds(&s->clock, start_qpc, end_qpc);
    snap->elapsed_sec    = (double)interval_sec;
    self_monitor_collect(&s->self_mon, &s->clock, snap->collection_sec, &snap->self);

    Snapshot *compact = snapshot_clone_compact(snap, DP_MAX_HISTORY_PROCESS_ROWS);

    AcquireSRWLockExclusive(&s->history_lock);
    s->sample_count++;
    snap->sample_index   = s->sample_count;
    s->last_duration_ms  = snap->collection_sec * 1000.0;
    s->pdh_available     = snap->pdh_available;
    s->pdh_error         = snap->pdh_error;
    if (compact != NULL) {
        compact->sample_index = s->sample_count;
        ring_push(s->history, compact);
    }

    if (interval_sec > 0 && snap->collection_sec > 0.5 * (double)interval_sec) {
        s->overload_streak++;
        if (s->overload_streak >= 3 && s->state == STATE_MONITORING) {
            state_transition(&s->state, STATE_PAUSED);
            s->overload_paused = TRUE;
            s->need_rebaseline = TRUE;
            s->gap_next        = TRUE;
            StringCchPrintfW(
                s->error_msg,
                256,
                L"Paused automatically: 3 consecutive samples exceeded half of the %u s interval (last: %.1f ms).",
                interval_sec,
                s->last_duration_ms);
        }
    } else {
        s->overload_streak = 0;
    }
    ReleaseSRWLockExclusive(&s->history_lock);

    publish_snapshot(s, snap);
}

static unsigned __stdcall sampler_thread_proc(void *arg)
{
    Sampler *s = (Sampler *)arg;
    HANDLE waits[3] = { s->stop_event, s->wake_event, s->timer };
    BOOL timer_armed = FALSE;
    UINT armed_interval = 0;

    for (;;) {
        AcquireSRWLockShared(&s->history_lock);
        AppState state = s->state;
        UINT interval_sec = s->interval_sec;
        ReleaseSRWLockShared(&s->history_lock);

        if (state == STATE_MONITORING) {
            if (!timer_armed || armed_interval != interval_sec) {
                arm_waitable_timer(s->timer, interval_sec);
                timer_armed    = TRUE;
                armed_interval = interval_sec;
            }
        } else if (timer_armed) {
            cancel_waitable_timer(s->timer);
            timer_armed    = FALSE;
            armed_interval = 0;
        }

        DWORD wait_ms = (state == STATE_MONITORING) ? INFINITE : INFINITE;
        DWORD wr = WaitForMultipleObjects(
            (state == STATE_MONITORING) ? 3u : 2u,
            waits,
            FALSE,
            wait_ms);

        if (wr == WAIT_OBJECT_0) {
            break;
        }

        AcquireSRWLockExclusive(&s->history_lock);
        state = s->state;
        interval_sec = s->interval_sec;
        BOOL do_rebaseline = s->need_rebaseline;
        BOOL mark_gap = s->gap_next;
        if (state == STATE_MONITORING && (wr == WAIT_OBJECT_0 + 2 || do_rebaseline)) {
            s->need_rebaseline = FALSE;
            s->gap_next        = FALSE;
        }
        ReleaseSRWLockExclusive(&s->history_lock);

        if (state == STATE_MONITORING && (wr == WAIT_OBJECT_0 + 2 || do_rebaseline)) {
            collect_one_sample(s, do_rebaseline, mark_gap, interval_sec);
        }
    }

    cancel_waitable_timer(s->timer);
    return 0;
}

Sampler *sampler_create(HWND notify_hwnd, UINT notify_msg)
{
    Sampler *s = (Sampler *)calloc(1, sizeof(Sampler));
    if (s == NULL) {
        return NULL;
    }

    s->notify_hwnd   = notify_hwnd;
    s->notify_msg    = notify_msg;
    s->state         = STATE_IDLE;
    s->interval_sec  = 2;
    s->retention_min = 5;
    InitializeSRWLock(&s->slot_lock);
    InitializeSRWLock(&s->history_lock);

    if (!clock_init(&s->clock)) {
        goto fail;
    }
    self_monitor_init(&s->self_mon);
    s->rates = rates_create(&s->clock);
    if (s->rates == NULL) {
        goto fail;
    }

    DWORD pdh_err = ERROR_SUCCESS;
    s->disk_collector = disk_collector_create(&pdh_err);
    s->pdh_available  = (s->disk_collector != NULL);
    s->pdh_error      = pdh_err;

    s->history = ring_create(compute_ring_capacity(s->retention_min, s->interval_sec));
    if (s->history == NULL) {
        goto fail;
    }

    s->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->timer      = CreateWaitableTimerW(NULL, FALSE, NULL);
    if (s->stop_event == NULL || s->wake_event == NULL || s->timer == NULL) {
        goto fail;
    }

    uintptr_t th = _beginthreadex(NULL, 0, sampler_thread_proc, s, 0, NULL);
    if (th == 0) {
        goto fail;
    }
    s->thread = (HANDLE)th;
    return s;

fail:
    sampler_destroy(s);
    return NULL;
}

void sampler_destroy(Sampler *s)
{
    if (s == NULL) {
        return;
    }

    if (s->stop_event != NULL) {
        SetEvent(s->stop_event);
    }
    if (s->wake_event != NULL) {
        SetEvent(s->wake_event);
    }
    if (s->thread != NULL) {
        WaitForSingleObject(s->thread, 2000);
        handle_close(&s->thread);
    }

    handle_close(&s->timer);
    handle_close(&s->wake_event);
    handle_close(&s->stop_event);

    AcquireSRWLockExclusive(&s->slot_lock);
    snapshot_destroy(s->latest_slot);
    s->latest_slot = NULL;
    ReleaseSRWLockExclusive(&s->slot_lock);

    AcquireSRWLockExclusive(&s->history_lock);
    ring_destroy(s->history);
    s->history = NULL;
    ReleaseSRWLockExclusive(&s->history_lock);

    disk_collector_destroy(s->disk_collector);
    s->disk_collector = NULL;
    rates_destroy(s->rates);
    s->rates = NULL;
    free(s);
}

BOOL sampler_start(Sampler *s, BOOL clear_history)
{
    if (s == NULL) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    if (!state_transition(&s->state, STATE_MONITORING)) {
        ReleaseSRWLockExclusive(&s->history_lock);
        return FALSE;
    }
    if (clear_history) {
        ring_clear(s->history);
        s->sample_count = 0;
        AcquireSRWLockExclusive(&s->slot_lock);
        s->dropped_display_count = 0;
        ReleaseSRWLockExclusive(&s->slot_lock);
    }
    s->need_rebaseline = TRUE;
    s->gap_next        = (s->sample_count > 0);
    s->overload_paused = FALSE;
    s->overload_streak = 0;
    s->error_msg[0]    = L'\0';
    ReleaseSRWLockExclusive(&s->history_lock);

    SetEvent(s->wake_event);
    return TRUE;
}

BOOL sampler_stop(Sampler *s)
{
    if (s == NULL) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    if (!state_transition(&s->state, STATE_STOPPED)) {
        ReleaseSRWLockExclusive(&s->history_lock);
        return FALSE;
    }
    s->overload_streak = 0;
    ReleaseSRWLockExclusive(&s->history_lock);

    SetEvent(s->wake_event);
    return TRUE;
}

BOOL sampler_pause(Sampler *s)
{
    if (s == NULL) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    if (!state_transition(&s->state, STATE_PAUSED)) {
        ReleaseSRWLockExclusive(&s->history_lock);
        return FALSE;
    }
    s->overload_paused = FALSE;
    s->overload_streak = 0;
    ReleaseSRWLockExclusive(&s->history_lock);

    SetEvent(s->wake_event);
    return TRUE;
}

BOOL sampler_resume(Sampler *s)
{
    if (s == NULL) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    if (s->state != STATE_PAUSED || !state_transition(&s->state, STATE_MONITORING)) {
        ReleaseSRWLockExclusive(&s->history_lock);
        return FALSE;
    }
    s->need_rebaseline = TRUE;
    s->gap_next        = TRUE;
    s->overload_paused = FALSE;
    s->overload_streak = 0;
    s->error_msg[0]    = L'\0';
    ReleaseSRWLockExclusive(&s->history_lock);

    SetEvent(s->wake_event);
    return TRUE;
}

BOOL sampler_set_interval(Sampler *s, UINT seconds)
{
    if (s == NULL || (seconds != 1 && seconds != 2 && seconds != 5)) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    s->interval_sec = seconds;
    ring_resize(s->history, compute_ring_capacity(s->retention_min, s->interval_sec));
    ReleaseSRWLockExclusive(&s->history_lock);

    SetEvent(s->wake_event);
    return TRUE;
}

BOOL sampler_set_retention(Sampler *s, UINT minutes)
{
    if (s == NULL || (minutes != 1 && minutes != 5 && minutes != 15)) {
        return FALSE;
    }

    AcquireSRWLockExclusive(&s->history_lock);
    s->retention_min = minutes;
    ring_resize(s->history, compute_ring_capacity(s->retention_min, s->interval_sec));
    ReleaseSRWLockExclusive(&s->history_lock);
    return TRUE;
}

void sampler_request_rebaseline(Sampler *s)
{
    if (s == NULL) {
        return;
    }
    AcquireSRWLockExclusive(&s->history_lock);
    s->need_rebaseline = TRUE;
    s->gap_next        = TRUE;
    ReleaseSRWLockExclusive(&s->history_lock);
    SetEvent(s->wake_event);
}

Snapshot *sampler_take_latest(Sampler *s)
{
    if (s == NULL) {
        return NULL;
    }
    AcquireSRWLockExclusive(&s->slot_lock);
    Snapshot *snap = s->latest_slot;
    s->latest_slot = NULL;
    ReleaseSRWLockExclusive(&s->slot_lock);
    return snap;
}

BOOL sampler_copy_history(Sampler *s, Snapshot ***out_snaps, size_t *out_count)
{
    if (s == NULL) {
        return FALSE;
    }
    AcquireSRWLockShared(&s->history_lock);
    BOOL ok = ring_copy_all(s->history, out_snaps, out_count);
    ReleaseSRWLockShared(&s->history_lock);
    return ok;
}

void sampler_get_status(Sampler *s, SamplerStatus *out_status)
{
    if (out_status == NULL) {
        return;
    }
    ZeroMemory(out_status, sizeof(*out_status));
    if (s == NULL) {
        return;
    }

    AcquireSRWLockShared(&s->slot_lock);
    out_status->dropped_display_count = s->dropped_display_count;
    ReleaseSRWLockShared(&s->slot_lock);

    AcquireSRWLockShared(&s->history_lock);
    out_status->state            = s->state;
    out_status->sample_count     = s->sample_count;
    out_status->last_duration_ms = s->last_duration_ms;
    out_status->interval_sec     = s->interval_sec;
    out_status->retention_min    = s->retention_min;
    out_status->history_count    = ring_count(s->history);
    out_status->history_capacity = ring_capacity(s->history);
    out_status->overload_paused  = s->overload_paused;
    out_status->pdh_available    = s->pdh_available;
    out_status->pdh_error        = s->pdh_error;
    StringCchCopyW(out_status->error_msg, 256, s->error_msg);
    ReleaseSRWLockShared(&s->history_lock);
}
