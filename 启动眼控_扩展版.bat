@echo off
cd /d "%~dp0"
EyeGazePassword_addon.exe
if errorlevel 1 (
  echo Camera failed. Check camera privacy settings or close other camera apps.
  pause
)
