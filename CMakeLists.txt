cmake_minimum_required(VERSION 3.20)

project(DiskPulse
    VERSION 0.1.0
    LANGUAGES C RC
)

add_executable(DiskPulse WIN32
    src/main.c
)

target_compile_definitions(DiskPulse PRIVATE
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
)

target_link_options(DiskPulse PRIVATE
    -municode
    -mwindows
)
