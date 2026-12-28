#include "core/state.h"

BOOL state_can_transition(AppState from, AppState to)
{
    if (to == STATE_ERROR) {
        return TRUE;
    }
    switch (from) {
    case STATE_IDLE:
        return (to == STATE_MONITORING);
    case STATE_MONITORING:
        return (to == STATE_PAUSED || to == STATE_STOPPED);
    case STATE_PAUSED:
        return (to == STATE_MONITORING || to == STATE_STOPPED);
    case STATE_STOPPED:
        return (to == STATE_MONITORING);
    case STATE_ERROR:
        return (to == STATE_IDLE);
    default:
        return FALSE;
    }
}

BOOL state_transition(AppState *state, AppState next)
{
    if (state == NULL || !state_can_transition(*state, next)) {
        return FALSE;
    }
    *state = next;
    return TRUE;
}

const WCHAR *state_label(AppState state)
{
    switch (state) {
    case STATE_IDLE:
        return L"Idle";
    case STATE_MONITORING:
        return L"Monitoring";
    case STATE_PAUSED:
        return L"Paused";
    case STATE_STOPPED:
        return L"Stopped";
    case STATE_ERROR:
        return L"Error";
    default:
        return L"Unknown";
    }
}
