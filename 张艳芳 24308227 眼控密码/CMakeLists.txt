cmake_minimum_required(VERSION 3.10)
project(EyeGazePassword LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 让 CMake 找到 OpenCV：Windows 上必须能定位 OpenCVConfig.cmake
# 若报 "Could NOT find OpenCV"，见下面第 6 节
find_package(OpenCV REQUIRED)
message(STATUS "OpenCV ${OpenCV_VERSION} at ${OpenCV_DIR}")

add_executable(EyeGazePassword
    main.cpp
    PasswordGate.h
    VoiceGuide.h
    Config.h
    Sha256.h
    GazeFilter.h
)

target_include_directories(EyeGazePassword PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(EyeGazePassword PRIVATE ${OpenCV_LIBS})

if(WIN32)
    # VoiceGuide 若用 SAPI，取消下面注释
    # target_link_libraries(EyeGazePassword PRIVATE sapi)
endif()

# 把 data/ 目录拷到构建目录旁边，方便直接运行
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/data"
         DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
endif()