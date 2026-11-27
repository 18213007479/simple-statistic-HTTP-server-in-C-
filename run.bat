@echo off
setlocal
cd /d "%~dp0"

rem ---- optional port: run.bat 8081 ----
set "PORT=8080"
if not "%~1"=="" set "PORT=%~1"

if not exist "httpserver.exe" (
    echo [*] httpserver.exe not found, building first...
    call build.bat
    if errorlevel 1 exit /b 1
)

if not exist "www\index.html" (
    echo [ERROR] www\index.html not found.
    pause
    exit /b 1
)

echo.
echo Starting MiniHttpd on port %PORT% ...
echo Open http://127.0.0.1:%PORT%/ in your browser.
echo Press Ctrl+C to stop.
echo.

httpserver.exe -p %PORT% -r www -l access.log

echo.
echo Server stopped.
pause
