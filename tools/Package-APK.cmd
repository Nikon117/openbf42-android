@echo off
setlocal
where.exe python >nul 2>nul
if errorlevel 1 (
    echo Install Python 3.10 or later and enable Add Python to PATH.
    pause
    exit /b 1
)
python -B "%~dp0..\android\build.py" --base-apk
if errorlevel 1 (
    pause
    exit /b 1
)
echo Your personal APK is in the build\android folder.
pause
