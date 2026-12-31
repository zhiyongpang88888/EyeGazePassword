cmake_minimum_required(VERSION 3.16)
project(EyeGazePassword CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 本机 OpenCV 为 MinGW 自编译版本，默认安装在 C:/opencv；可用 -DOpenCV_DIR=... 覆盖
if(NOT OpenCV_DIR)
  if(EXISTS "C:/opencv/dnn/x64/mingw/lib/OpenCVConfig.cmake")   # DNN-enabled build (YuNet)
    set(OpenCV_DIR "C:/opencv/dnn/x64/mingw/lib")
  elseif(EXISTS "C:/opencv/x64/mingw/lib/OpenCVConfig.cmake")
    set(OpenCV_DIR "C:/opencv/x64/mingw/lib")
  endif()
endif()
find_package(OpenCV REQUIRED)

add_executable(EyeGazePassword
  src/main.cpp src/GazeTracker.cpp src/Sha256.cpp src/PasswordGate.cpp)
target_include_directories(EyeGazePassword PRIVATE src ${OpenCV_INCLUDE_DIRS})
# OpenCV 4.5.4+ 自带 YuNet（cv::FaceDetectorYN）；本机 DNN-enabled 构建亦满足
# HAVE_OPENCV_DNN 由 OpenCV 自带的 opencv_modules.hpp 定义（构建含 dnn 模块时才有），
# 不在此强制指定，保证无 dnn 的 OpenCV 也能编译并自动退回 Haar 检测。
target_link_libraries(EyeGazePassword PRIVATE ${OpenCV_LIBS})
if(WIN32)
  target_link_libraries(EyeGazePassword PRIVATE bcrypt)
endif()

add_executable(selftest
  tests/selftest.cpp src/Sha256.cpp src/PasswordGate.cpp)
target_include_directories(selftest PRIVATE src ${OpenCV_INCLUDE_DIRS})
target_link_libraries(selftest PRIVATE ${OpenCV_LIBS})
if(WIN32)
  target_link_libraries(selftest PRIVATE bcrypt)
endif()

# Windows 下把 OpenCV 运行时 DLL 复制到可执行文件旁
if(WIN32)
  add_custom_command(TARGET EyeGazePassword selftest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${OpenCV_DIR}/../bin/libopencv_world4100.dll" $<TARGET_FILE_DIR:EyeGazePassword>)
endif()
