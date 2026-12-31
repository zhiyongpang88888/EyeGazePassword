@echo off
rem Build EyeGazePassword (and selftest) with MinGW-w64 g++ and the local OpenCV (MinGW build).
rem Usage: build.bat [OPENCV_DIR]   (default C:\opencv)
setlocal
set OPENCV_DIR=%1
if not "%OPENCV_DIR%"=="" goto have_cv
rem prefer the DNN-enabled OpenCV build (required by YuNet), same logic as CMakeLists.txt
if exist "C:\opencv\dnn\x64\mingw\lib\OpenCVConfig.cmake" set OPENCV_DIR=C:\opencv\dnn
if "%OPENCV_DIR%"=="" set OPENCV_DIR=C:\opencv
:have_cv
set CXX=g++
set CXXFLAGS=-std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8
set INC=-I%OPENCV_DIR%\include -Isrc
set LIBDIR=%OPENCV_DIR%\x64\mingw\lib
set LIBS=-lopencv_world4100 -lbcrypt
del /q EyeGazePassword.exe selftest.exe 2>nul
echo [1/2] main
%CXX% %CXXFLAGS% %INC% src\*.cpp -L%LIBDIR% %LIBS% -o EyeGazePassword.exe
if errorlevel 1 ( echo BUILD FAILED & exit /b 1 )
echo [2/2] selftest
%CXX% %CXXFLAGS% %INC% tests\selftest.cpp src\Sha256.cpp src\PasswordGate.cpp -L%LIBDIR% %LIBS% -o selftest.exe
if errorlevel 1 ( echo BUILD FAILED & exit /b 1 )
copy /y %OPENCV_DIR%\x64\mingw\bin\*.dll . >nul
rem MinGW runtime DLLs must match the compiler; copy them next to the exe
echo BUILD OK: EyeGazePassword.exe  selftest.exe
endlocal
