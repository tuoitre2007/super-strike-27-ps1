@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

echo ====================================================================
echo   TAI VA DAY GAME PS1/PSP QUA ADB LEN ANDROID BOX (Windows)
echo ====================================================================
echo.

where py >nul 2>nul
if %errorlevel%==0 (
    set "PY_CMD=py -3"
) else (
    where python >nul 2>nul
    if %errorlevel%==0 (
        set "PY_CMD=python"
    ) else (
        echo [LOI] Khong tim thay Python 3. Hay cai Python 3 (tick Add Python to PATH).
        pause
        exit /b 1
    )
)

%PY_CMD% adb_game_sync.py %*
set "EXIT_CODE=%errorlevel%"
echo.
pause
exit /b %EXIT_CODE%
