@echo off
setlocal
cd /d "%~dp0"
set "EYE_VCVARS=E:\VS\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%EYE_VCVARS%" (
  echo Cannot find Visual C++ at E:\VS. Open a VS x64 developer prompt and compile addon sources manually.
  pause
  exit /b 1
)
if not defined OPENCV_DIR set "OPENCV_DIR=D:\C\opencv\build"
if not exist "%OPENCV_DIR%\x64\vc16\lib\opencv_world490.lib" (
  echo OpenCV 4.9.0 library not found. Set OPENCV_DIR to its build directory.
  pause
  exit /b 1
)
call "%EYE_VCVARS%" >nul
if not exist addon\build mkdir addon\build
cl /nologo /utf-8 /EHsc /std:c++17 /O2 /MD /I"%OPENCV_DIR%\include" /Fo:addon\build\ /Fe:EyeGazePassword_addon.exe addon\main.cpp addon\GazeTracker.cpp addon\PasswordGate.cpp /link /LIBPATH:"%OPENCV_DIR%\x64\vc16\lib" opencv_world490.lib user32.lib
if errorlevel 1 (echo Build failed.& pause & exit /b 1)
copy /y "%OPENCV_DIR%\x64\vc16\bin\opencv_world490.dll" . >nul
if errorlevel 1 (echo DLL copy failed.& pause & exit /b 1)
echo Build complete. Run the extension launcher.
pause
