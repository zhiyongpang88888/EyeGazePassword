@echo off
setlocal
cd /d "%~dp0"
"x64\Editing\EyeGazePasswordEditing.exe"
if errorlevel 1 pause
