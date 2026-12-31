@echo off
setlocal
cd /d "%~dp0"
if exist ".venv\Scripts\python.exe" goto install
python -m venv .venv
if errorlevel 1 goto failed

:install
".venv\Scripts\python.exe" -m pip install -r requirements.txt
if errorlevel 1 goto failed
".venv\Scripts\python.exe" -B camera.py
if errorlevel 1 goto failed
".venv\Scripts\python.exe" -B gesture_camera.py
if errorlevel 1 goto failed
echo Setup complete. Open run.bat to start.
pause
exit /b 0

:failed
echo Setup failed. Check the messages above and try again.
pause
exit /b 1
