# PR 提交说明（草稿）—— 提交前把【】里的内容确认/替换

## PR 标题

```
25308125 罗云媛 眼控密码系统 V2（头动融合 + 两步选择键盘）
```

## 项目子目录

```
EyeGazePassword-25308125-罗云媛/
```
（把仓库根目录的 src/、tests/、docs/、data/、 EyeGazePassword.sln、EyeGazePassword.vcxproj、
build.bat、CMakeLists.txt、README.md、config.ini 复制进去；不动老师根目录的任何文件）

## PR 描述正文

### 项目简介

在教师 Demo（V1：Haar 检测 + 固定阈值九宫格 + 明文密码）基础上完成 V2 重构与多项扩展：

**教师扩展项**
- E1 视线标定：引导式九点标定 + 马氏距离最近邻分类器，附留一法正确率/相邻格可分度两项质量指标
- E4 交互防抖：指数平滑、迟滞进入、防重复触发、可选眨眼确认
- E5 密码安全：SHA-256 加盐存储、连错 5 次锁定 30 秒、防肩窥乱序键盘
- E7 工程化：config.ini 配置、CSV 会话日志、84 项离线自测

**自主创新点**
1. 两步选择键盘：9 选 1 拆成"3 横条→3 竖条"两个 3 选 1 + 最近 9 帧多数投票（应对左右方向不可分）
2. 头动融合：YuNet 鼻尖关键点作为头动信号，与瞳孔 x 在列方向做 Fisher 判别比加权融合，权重由条带标定自动学习
3. YuNet 替换 Haar：人脸检出率从不可用提升至 90/90 帧，且直接输出 5 个面部关键点
4. 显示放大：窗口自动铺满屏幕，从物理层面增大眼动信号

### 编译运行（两种方式均可）

**Visual Studio 2022（推荐）**：双击 `EyeGazePassword.sln`，选 Release | x64，F5 编译运行。
OpenCV 路径自动探测（`D:\opencv\build` 4.9.0 或 `D:\software\opencv\build` 4.10.0，或环境变量
`OPENCV_DIR`），490/4100 库名自动匹配，无需改工程文件。

**MinGW g++**：运行 `build.bat`（自动优先使用带 dnn 模块的 OpenCV 构建）。

注意：
- YuNet 模型与 Haar 级联文件已随仓库提供（`data/` 下），无需额外下载；
- OpenCV 未编译 dnn 模块时自动退回 Haar + 几何兜底，编译不会失败；
- 演示密码 `1234`，`--set-pin 5678` 可修改；
- `selftest.exe` 为 84 项离线自测，无需摄像头。

### 测试

- 84 项离线自测全部通过（`selftest.exe`），覆盖 SHA-256 标准测试向量、密码门控、
  两种映射器、两步键盘、投票、头动融合（含 v1/v2 标定文件兼容）；
- 两步 vs 九宫格蒙特卡洛仿真（2 万次/档）见报告与 `docs/devlog.md`；
- 真人实测数据与迭代过程（含失败分析）见 `docs/devlog.md` 与课程设计报告。

### Git 记录

本地仓库 20+ 次提交，完整记录"码主提出想法 → AI 实现 → 实测反馈 → 再改进"的协作过程，
摘要见 `docs/devlog.md`。

## 提交步骤备忘

1. GitHub 上 Fork 教师仓库 zhiyongpang88888/EyeGazePassword
2. 本地 `git remote add fork https://github.com/<你的用户名>/EyeGazePassword.git`
3. 新建分支 `git checkout -b 25308125-luoyunyuan`
4. 把项目复制进子目录后 commit + push 到 fork
5. 在教师仓库发起 Pull Request，标题/描述如上
6. 提交前检查：子目录里不含 `*.exe`、`*.dll`、`logs/`、`calib.txt`、`bandcalib.txt`、`passwd.txt`（.gitignore 已覆盖）
