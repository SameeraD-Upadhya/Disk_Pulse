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
)

target_compile_definitions(DiskPulse PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
)

target_compile_options(DiskPulse PRIVATE
    -std=c17
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -municode
)

target_link_options(DiskPulse PRIVATE
    -municode
    -mwindows
    -static
    -Wl,--dynamicbase,--nxcompat,--high-entropy-va
)
