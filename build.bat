@echo off
setlocal
if not exist build mkdir build

gcc -std=c11 -Wall -Wextra -O2 -Iinclude ^
    src/main.c ^
    src/engine.c ^
    src/engine_gl.c ^
    src/engine_render.c ^
    src/engine_input.c ^
    src/engine_video.c ^
    src/character_lubu.c ^
    src/scene_fortress.c ^
    src/combat_vfx.c ^
    src/ui_audio.c ^
    -o build/ChixiaPass.exe ^
    -static -static-libgcc -lopengl32 -lgdi32 -luser32 -lwinmm -lmfplat -lmfreadwrite -lmfuuid -lole32 -lm

if %errorlevel% neq 0 (
    echo [ERROR] Build failed.
    exit /b %errorlevel%
)

echo [OK] Built build\ChixiaPass.exe
