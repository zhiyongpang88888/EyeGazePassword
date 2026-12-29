@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo vcvars failed & exit /b 1 )
if not exist "%~dp0probe_build" mkdir "%~dp0probe_build"
cl /nologo /EHsc /utf-8 /MD /O2 /D_CRT_SECURE_NO_WARNINGS ^
   /I"%OPENCV%\include" ^
   "%~dp0probe.cpp" "%~dp0..\src\GazeTracker.cpp" ^
   /Fe:"%~dp0probe.exe" /Fo:"%~dp0probe_build\\" ^
   /link /LIBPATH:"%OPENCV%\x64\vc16\lib" opencv_world490.lib
if errorlevel 1 exit /b 1
copy /y "%OPENCV%\x64\vc16\bin\opencv_world490.dll" "%~dp0" >nul
endlocal
