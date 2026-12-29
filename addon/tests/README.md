# 扩展功能测试

以下命令在仓库根目录的 **x64 Native Tools Command Prompt for VS** 中执行。设置 `OPENCV_DIR` 为 OpenCV 4.9.0 的 `build` 目录；所示命令使用 Release DLL。构建和运行过程中不需要摄像头。

```bat
set "OPENCV_DIR=D:\C\opencv\build"
if not exist test-bin mkdir test-bin
copy /y "%OPENCV_DIR%\x64\vc16\bin\opencv_world490.dll" test-bin\

cl /nologo /utf-8 /EHsc /std:c++17 /MD /I"%OPENCV_DIR%\include" /Fo:test-bin\ /Fe:test-bin\eye_test.exe addon\tests\eye_test.cpp /link /LIBPATH:"%OPENCV_DIR%\x64\vc16\lib" opencv_world490.lib
test-bin\eye_test.exe

cl /nologo /utf-8 /EHsc /std:c++17 /MD /I"%OPENCV_DIR%\include" /Fo:test-bin\ /Fe:test-bin\dashboard_test.exe addon\tests\dashboard_test.cpp /link /LIBPATH:"%OPENCV_DIR%\x64\vc16\lib" opencv_world490.lib
test-bin\dashboard_test.exe

cl /nologo /utf-8 /EHsc /std:c++17 /MD /Fo:test-bin\ /Fe:test-bin\password_test.exe addon\tests\password_test.cpp addon\PasswordGate.cpp
test-bin\password_test.exe
```

- `eye_test` 检查九宫格映射、合成眼部暗区、个人标定分类、短时抖动与丢检下的驻留逻辑。
- `dashboard_test` 检查多种图像尺寸下完整数字盘的几何边界。
- `password_test` 检查 1234 成功、1111 失败、重置和非法输入处理。

这些测试不验证真实摄像头、实时识别准确率或移动端。用户提供的九张旧界面截图进行静态复测的限制见仓库根目录 `九张照片_测试记录.md`。
