# DiskPulse

DiskPulse is a portable, read-only Windows desktop observer written in C17 (Win32, Common Controls, GDI, PDH). It displays two separate measurements on one timeline:

1. **Process-accounted I/O** — cumulative counters Windows attributes to each process (`IO_COUNTERS`). Includes cached reads, network I/O, and device traffic that may never reach a physical disk.
2. **Physical-disk activity** — per-instance PDH counters (`\PhysicalDisk(*)\...`, excluding `_Total`) reporting read/write bytes/s, ops/s, latency, and instantaneous queue length. These counters do not identify which process caused the activity.

DiskPulse only reports when activity **overlapped in time**. It never sums process rates with disk rates and never claims causation.

## Read-only & Privacy Guarantees

- Standard user only (`asInvoker`, no UAC prompt, no `SeDebugPrivilege`).
- Opens processes with `PROCESS_QUERY_LIMITED_INFORMATION` only.
- No `DeviceIoControl`, raw disk handles, SMART queries, benchmarks, or test writes.
- No logs, database, settings file, cache, registry writes, temp files, or automatic exports.
- No service, startup entry, scheduled task, driver, tray icon, or background mode. Closing the window stops all threads and exits.
- No ETW, no network access, no telemetry.
- CSV export writes nothing until you complete Save As (`FOS_DONTADDTORECENT`) and confirm the destination (with an extra warning for monitored or unknown drives).

## Build

Prerequisites: x64 MinGW-w64 GCC, CMake (≥ 3.20), and Ninja (e.g., from `w64devkit` or MinGW-w64).

### Debug
```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

### Release (static, `-O2`, ASLR/DEP)
```powershell
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

Output executable: `build\DiskPulse.exe` or `build-release\DiskPulse.exe`.

## Units

Byte rates use 1024-based binary units:
- `1 KB/s = 1024 B/s`
- `1 MB/s = 1024 KB/s`
- `1 GB/s = 1024 MB/s`

Latency is stored internally in seconds and displayed in milliseconds (`%.2f ms`). Missing, waiting, or truncated data is shown as unavailable or as a gap — never `0`.

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `F9` | Start monitoring |
| `Ctrl+P` | Pause / Resume |
| `Ctrl+F` | Focus filter box |
| `F5` | Request re-baseline / refresh |
| `Ctrl+E` | Export CSV history |
| `Alt+F4` | Exit |
| `Tab` / `Shift+Tab` | Move between controls |

## Limitations

- Process-accounted I/O and physical-disk activity cannot be attributed to each other; use the `Overlap` column as a temporal hint only.
- Protected or elevated processes cannot be queried by a standard user and show `unavailable: access denied`.
- History keeps nonzero and failed process rows, capped at `256` per sample (`truncated` is recorded; absent rows during truncated samples appear as gaps in process charts).
- Sampling intervals are `1 s`, `2 s` (default), or `5 s` (no sub-second option). Retention is `1`, `5` (default), or `15` minutes.
- If 3 consecutive samples take more than half the sampling interval, DiskPulse pauses automatically and waits for manual resume.
- If PDH is unavailable, disk views display an unavailable message while process monitoring continues.
- Mounted folders, UNC paths, and remote drives are classified as `unknown` during CSV export destination checks.
- Export writes directly to the chosen path (no temp files); if a write fails, DiskPulse warns that the file may be incomplete.
