#include "core/handle.h"

void handle_close(HANDLE *h)
{
    if (h == NULL) {
        return;
    }
    if (*h != NULL && *h != INVALID_HANDLE_VALUE) {
        CloseHandle(*h);
    }
    *h = NULL;
}
