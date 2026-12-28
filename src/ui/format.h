#ifndef DISKPULSE_UI_FORMAT_H
#define DISKPULSE_UI_FORMAT_H

#include <stddef.h>
#include <windows.h>
#include "core/types.h"

void format_byte_rate(double bytes_per_sec, WCHAR *buf, size_t len);
void format_op_rate(double ops_per_sec, WCHAR *buf, size_t len);
void format_latency_ms(double seconds, WCHAR *buf, size_t len);
void format_metric_unavailable(DpStatus status, WCHAR *buf, size_t len);

#endif
