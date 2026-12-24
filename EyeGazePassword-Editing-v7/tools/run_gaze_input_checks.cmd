@echo off
setlocal
cd /d "%~dp0.."
where cl >nul 2>nul
if errorlevel 1 (
  echo Run this script in Visual Studio x64 Native Tools Command Prompt.
  exit /b 1
)
if not exist x64\checks mkdir x64\checks
cl /nologo /utf-8 /EHsc /MDd /std:c++14 tools\gaze_input_checks.cpp src\PasswordGate.cpp /Fo:x64\checks\ /Fe:x64\checks\gaze-input-checks.exe /link /DEBUG:NONE /INCREMENTAL:NO
if errorlevel 1 exit /b 1
x64\checks\gaze-input-checks.exe
