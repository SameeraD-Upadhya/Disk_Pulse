#include "ui/format.h"

#include <strsafe.h>

void format_byte_rate(double bytes_per_sec, WCHAR *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return;
    }

    const double kb = 1024.0;
    const double mb = 1024.0 * 1024.0;
    const double gb = 1024.0 * 1024.0 * 1024.0;

    if (bytes_per_sec <= 0.0) {
        StringCchCopyW(buf, len, L"0 B/s");
    } else if (bytes_per_sec < kb) {
        StringCchPrintfW(buf, len, L"%.1f B/s", bytes_per_sec);
    } else if (bytes_per_sec < mb) {
        StringCchPrintfW(buf, len, L"%.1f KB/s", bytes_per_sec / kb);
    } else if (bytes_per_sec < gb) {
        StringCchPrintfW(buf, len, L"%.2f MB/s", bytes_per_sec / mb);
    } else {
        StringCchPrintfW(buf, len, L"%.2f GB/s", bytes_per_sec / gb);
    }
}

void format_op_rate(double ops_per_sec, WCHAR *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return;
    }
    if (ops_per_sec <= 0.0) {
        StringCchCopyW(buf, len, L"0.0");
    } else {
        StringCchPrintfW(buf, len, L"%.1f", ops_per_sec);
    }
}

void format_latency_ms(double seconds, WCHAR *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return;
    }
    double ms = (seconds > 0.0) ? (seconds * 1000.0) : 0.0;
    StringCchPrintfW(buf, len, L"%.2f ms", ms);
}

void format_metric_unavailable(DpStatus status, WCHAR *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return;
    }
    switch (status) {
    case DP_STATUS_WAITING:
        StringCchCopyW(buf, len, L"Waiting");
        break;
    case DP_STATUS_ACCESS_DENIED:
        StringCchCopyW(buf, len, L"unavailable: access denied");
        break;
    case DP_STATUS_EXITED:
        StringCchCopyW(buf, len, L"unavailable: exited");
        break;
    case DP_STATUS_QUERY_FAILED:
    default:
        StringCchCopyW(buf, len, L"unavailable: query failed");
        break;
    }
}
