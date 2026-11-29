@echo off
setlocal
cd /d "%~dp0"

if not exist dungeon.exe (
    echo Building dungeon.exe ...
    gcc -std=c11 -O2 -Wall -Wextra -mwindows -o dungeon.exe src\gui.c src\render.c src\world.c src\level.c src\tex.c src\fb.c -lgdi32 -luser32 -lshell32 -lm
    if errorlevel 1 goto fail
    echo Build OK.
)

start "" dungeon.exe
exit /b 0

:fail
echo.
echo Build failed. Make sure gcc (MinGW / w64devkit) is in your PATH.
pause
exit /b 1
