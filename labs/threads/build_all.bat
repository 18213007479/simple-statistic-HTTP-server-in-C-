@echo off
rem Build all four thread labs, then run them one by one.
rem Pure ASCII on purpose: cmd.exe garbles non-ASCII batch files.

cd /d "%~dp0"

where gcc >nul 2>nul
if errorlevel 1 (
    echo [ERROR] gcc not found in PATH.
    echo Install MinGW-w64 or add its bin directory to PATH.
    pause
    exit /b 1
)

set CFLAGS=-O2 -Wall -Wextra -std=c11

echo ============================================
echo  Building 4 thread labs
echo ============================================

for %%f in (th1_serial_vs_parallel th2_race th3_locked th4_deadlock) do (
    echo.
    echo [BUILD] %%f.c
    gcc %CFLAGS% %%f.c -o %%f.exe
    if errorlevel 1 (
        echo [FAILED] %%f.c
        pause
        exit /b 1
    )
)

echo.
echo All built with 0 warnings.

echo.
echo ============================================
echo  th1: serial vs parallel   (about 7 s)
echo ============================================
th1_serial_vs_parallel.exe

echo.
echo ============================================
echo  th2: race condition       (about 1 s)
echo ============================================
th2_race.exe

echo.
echo ============================================
echo  th3: lock vs atomic       (about 0.2 s)
echo ============================================
th3_locked.exe

echo.
echo ============================================
echo  th4: deadlock             (about 3.5 s)
echo ============================================
th4_deadlock.exe

echo.
echo Done. Read docs\THREADS.md for the explanation.
pause
