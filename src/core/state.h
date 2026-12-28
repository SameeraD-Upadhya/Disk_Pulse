#ifndef DISKPULSE_CORE_STATE_H
#define DISKPULSE_CORE_STATE_H

#include <windows.h>

typedef enum AppState {
    STATE_IDLE = 0,
    STATE_MONITORING,
    STATE_PAUSED,
    STATE_STOPPED,
    STATE_ERROR
} AppState;

BOOL         state_can_transition(AppState from, AppState to);
BOOL         state_transition(AppState *state, AppState next);
const WCHAR *state_label(AppState state);

#endif
