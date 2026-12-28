cmake_minimum_required(VERSION 3.20)

project(DiskPulse
    VERSION 0.1.0
    LANGUAGES C RC
)

if(NOT WIN32)
    message(FATAL_ERROR "DiskPulse supports Windows only.")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "DiskPulse requires a 64-bit (x64) target toolchain.")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_executable(DiskPulse WIN32
    src/main.c
    src/core/clock.c
    src/core/handle.c
    src/core/rates.c
    src/core/ring.c
    src/core/sampler.c
    src/core/snapshot.c
    src/core/state.c
    src/core/stats.c
    src/core/types.c
    src/collect/disk.c
    src/collect/process.c
    src/collect/self_mon.c
    src/ui/chart.c
    src/ui/details_pane.c
    src/ui/disk_panel.c
    src/ui/format.c
    src/ui/process_list.c
    src/export/csv.c
    src/version.rc
)

target_include_directories(DiskPulse PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(DiskPulse PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
    $<$<CONFIG:Release>:NDEBUG>
)

target_compile_options(DiskPulse PRIVATE
    -std=c17
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -municode
    $<$<CONFIG:Release>:-O2>
)

target_link_libraries(DiskPulse PRIVATE
    comctl32
    gdi32
    pdh
    psapi
    shell32
    ole32
    uuid
)

# Override MinGW's default-manifest.o so the linker merges exactly one RT_MANIFEST.
set(DISKPULSE_MANIFEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/manifest")
set(DISKPULSE_MANIFEST_OBJ "${DISKPULSE_MANIFEST_DIR}/default-manifest.o")
add_custom_command(
    OUTPUT "${DISKPULSE_MANIFEST_OBJ}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${DISKPULSE_MANIFEST_DIR}"
    COMMAND "${CMAKE_RC_COMPILER}" -O coff
            -i "${CMAKE_CURRENT_SOURCE_DIR}/src/app.rc"
            -o "${DISKPULSE_MANIFEST_OBJ}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app.rc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app.manifest"
    VERBATIM
)
add_custom_target(DiskPulseManifest DEPENDS "${DISKPULSE_MANIFEST_OBJ}")
add_dependencies(DiskPulse DiskPulseManifest)

target_link_options(DiskPulse PRIVATE
    "-B${DISKPULSE_MANIFEST_DIR}"
    -municode
    -mwindows
    -static
    -Wl,--dynamicbase,--nxcompat,--high-entropy-va
)
