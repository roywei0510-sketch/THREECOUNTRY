cmake_minimum_required(VERSION 3.20)
project(ChixiaPass C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(ChixiaPass
    src/main.c
    src/engine.c
    src/engine_gl.c
    src/engine_render.c
    src/engine_input.c
    src/engine_video.c
    src/character_lubu.c
    src/scene_fortress.c
    src/combat_vfx.c
    src/ui_audio.c
)

target_include_directories(ChixiaPass PRIVATE include)

if(MINGW)
    target_compile_options(ChixiaPass PRIVATE -Wall -Wextra -O2)
    target_link_options(ChixiaPass PRIVATE -static -static-libgcc)
    target_link_libraries(ChixiaPass PRIVATE opengl32 gdi32 user32 winmm mfplat mfreadwrite mfuuid ole32 m)
endif()
