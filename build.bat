@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"

echo ==================================================
echo   MiniHttpd - build
echo ==================================================
echo.

rem ---- locate gcc: PATH first, then WinGet package folder ----
set "GCCDIR="
where gcc >nul 2>nul
if errorlevel 1 (
    echo [*] gcc not found in PATH, scanning WinGet packages...
    for /d %%D in ("!LOCALAPPDATA!\Microsoft\WinGet\Packages\*") do (
        if exist "%%D\mingw64\bin\gcc.exe" set "GCCDIR=%%D\mingw64\bin"
    )
)
if defined GCCDIR set "PATH=!GCCDIR!;!PATH!"

where gcc >nul 2>nul
if errorlevel 1 (
    echo.
    echo [ERROR] gcc still not found.
    echo         Install MinGW-W64 and add its bin folder to PATH.
    echo.
    pause
    exit /b 1
)
echo [OK] compiler:
gcc --version | findstr /r "gcc.exe"
echo.

if not exist "src\main.c" (
    echo [ERROR] src\main.c not found. Run this bat in the repo root.
    pause
    exit /b 1
)

echo [1/1] compiling 6 source files ...
gcc -O2 -Wall -Wextra -std=c11 src\common.c src\net.c src\http.c src\serve.c src\logger.c src\main.c -o httpserver.exe -lws2_32
if errorlevel 1 (
    echo.
    echo [FAIL] build failed, read the messages above.
    echo.
    pause
    exit /b 1
)

echo.
echo [OK] httpserver.exe generated.
echo.
echo Next: double click run.bat to start the server.
echo.
pause
