@echo off
setlocal
cd /d "%~dp0\.."

echo === 1. Build Main Game (.exe) ===
call build.bat
if %errorlevel% neq 0 (
    echo [FAIL] Main game build failed.
    exit /b %errorlevel%
)

echo === 2. Build Smoke Test Runner ===
if not exist build mkdir build
gcc -std=c11 -Wall -Wextra -O2 -Iinclude ^
    tests/smoke_test.c ^
    src/engine.c ^
    src/engine_gl.c ^
    src/engine_render.c ^
    src/engine_input.c ^
    src/engine_video.c ^
    src/character_lubu.c ^
    src/scene_fortress.c ^
    src/combat_vfx.c ^
    src/ui_audio.c ^
    -o build/ChixiaPass_smoke_test.exe ^
    -static -static-libgcc -lopengl32 -lgdi32 -luser32 -lwinmm -lmfplat -lmfreadwrite -lmfuuid -lole32 -lm

if %errorlevel% neq 0 (
    echo [FAIL] Smoke test build failed.
    exit /b %errorlevel%
)

echo === 3. Run Smoke Tests ===
build\ChixiaPass_smoke_test.exe
if %errorlevel% neq 0 (
    echo [FAIL] Smoke test execution failed.
    exit /b %errorlevel%
)

echo [OK] Build and smoke tests completed.
