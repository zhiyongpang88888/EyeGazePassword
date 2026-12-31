@echo off
setlocal
cd /d "%~dp0"
set "GAZE_PYTHON=python"
if exist ".venv\Scripts\python.exe" set "GAZE_PYTHON=.venv\Scripts\python.exe"
"%GAZE_PYTHON%" -B app.py %*
if errorlevel 1 (
    echo Could not start Eye Password. Check that Python 3.11 is installed.
    pause
    exit /b 1
)
