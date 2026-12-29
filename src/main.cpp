// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 九宫格视线追踪 / 密码输入
// 按键：ESC或Q退出，R重新输入密码，M切换模式(视线演示/密码输入)
// 菜单：文件-退出；模式-切换/重置；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <chrono>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "DwellSelector.h"
#include "GridMapping.h"
#include "NinePointCalibration.h"
#include "Dashboard.h"
#include "RawCapture.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置密码  2=切换模式
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT   = 1001,
    IDM_RESET  = 1002,
    IDM_MODE   = 1003,
    IDM_ABOUT  = 1004,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:  g_menuQuit = true; break;
        case IDM_RESET: g_menuCmd  = 1;    break;
        case IDM_MODE:  g_menuCmd  = 2;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"注视九宫格数字约 1 秒即选中，\n"
                L"K 九点标定，按空格逐点采样；演示密码 1234。",
                L"关于", MB_OK | MB_ICONINFORMATION);
            break;
        }
        return 0;
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

static void installMenu(const std::string& title)
{
    HWND hWnd = FindWindowW(NULL, std::wstring(title.begin(), title.end()).c_str());
    if (!hWnd) return;

    HMENU hBar   = CreateMenu();
    HMENU hFile  = CreatePopupMenu();   // 文件
    HMENU hMode  = CreatePopupMenu();   // 模式
    HMENU hHelp  = CreatePopupMenu();   // 帮助

    AppendMenuW(hFile, MF_STRING, IDM_EXIT,  L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE,  L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码(&R)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    // 子类化：替换窗口过程，接管菜单命令，其余消息仍交回 OpenCV
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif // _WIN32

// 由视线偏移 (-1..1) 推出宫格行列
// 中心也映射到 5；三个区间分界由 dead 控制。
static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c)
{
    const int cell = eyeDirectionCell(gaze.x, gaze.y) - 1;
    r = cell / 3; c = cell % 3;
    return true;
}

// 在摄像头上画检测框和视线十字
static void drawOverlay(cv::Mat& frame, const TrackResult& tr)
{
    if (!tr.faceFound) {
        cv::putText(frame, "No face", cv::Point(10, 30),
                    cv::FONT_HERSHEY_SIMPLEX, 0.8, cv::Scalar(0, 0, 255), 2);
        return;
    }
    cv::rectangle(frame, tr.faceBox, cv::Scalar(0, 255, 255), 2);
    int pupils = 0;
    for (auto& e : tr.eyes) {
        cv::rectangle(frame, e.box, cv::Scalar(255, 0, 0), 1);
        if (e.hasPupil) {
            cv::circle(frame, e.pupil, 3, cv::Scalar(0, 0, 255), cv::FILLED);
            pupils++;
        }
    }
    // 调试信息：期望 eyes=2 pupil=2，不足时说明眼睛没检到/瞳孔没找到
    cv::putText(frame, "eyes=" + std::to_string(tr.eyes.size()) +
                       "  dark=" + std::to_string(pupils) + " C:center",
                cv::Point(10, 58), cv::FONT_HERSHEY_SIMPLEX, 0.6,
                pupils >= 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255), 2);
    // 用一个小十字显示估计的视线方向（画在画面中心附近）
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

// 找级联分类器目录：优先程序目录 data/haarcascades，其次环境变量 OPENCV_DIR
static std::string findCascadeDir()
{
    const char* candidates[] = {
        "data/haarcascades",
        "../data/haarcascades",
        "../../data/haarcascades",
        "EyeGazePassword/data/haarcascades",
    };
    for (auto p : candidates) {
        cv::FileStorage fs(std::string(p) + "/haarcascade_frontalface_alt2.xml", cv::FileStorage::READ);
        if (fs.isOpened()) return p;
    }
    const char* opencvDir = getenv("OPENCV_DIR");
    if (opencvDir)
        return std::string(opencvDir) + "/etc/haarcascades";
    return "";
}

// 没指定 --camera 时，逐个试摄像头，挑第一个"画面不黑"的
// （笔记本 0 号常是红外/虚拟摄像头，取到的帧接近全黑）
static int autoPickCamera()
{
    for (int i = 0; i < 4; i++) {
        cv::VideoCapture c(i);
        if (!c.isOpened()) continue;
        cv::Mat f;
        for (int k = 0; k < 10; k++) c >> f;   // 丢掉前几帧再判断
        if (f.empty()) continue;
        cv::Scalar m = cv::mean(f);
        double avg = (m[0] + m[1] + m[2]) / 3.0;
        std::cout << "[INFO] camera " << i << " mean=" << avg
                  << (avg > 30 ? "  <- use" : "  (dark, skip)") << "\n";
        if (avg > 30) return i;
    }
    std::cout << "[WARN] no bright camera found, fallback to 0\n";
    return 0;
}

int main(int argc, char** argv)
{
    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    for (int i = 1; i < argc - 1; i++) {
        if (std::string(argv[i]) == "--camera") { camIndex = std::atoi(argv[i + 1]); camSpecified = true; }
        if (std::string(argv[i]) == "--video")  videoPath = argv[i + 1];
    }

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    // ---------- 任务1：摄像头采集 ----------
    cv::VideoCapture cap;
    if (!videoPath.empty()) {
        cap.open(videoPath);
    } else {
        if (!camSpecified) camIndex = autoPickCamera();   // 自动挑正常摄像头
        cap.open(camIndex);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] cannot open camera/video. Try: --camera 1  or  --video test.mp4\n";
        return 1;
    }
    std::cout << "[INFO] using " << (videoPath.empty() ? "camera " : "video ")
              << (videoPath.empty() ? std::to_string(camIndex) : videoPath) << "\n";

    const std::string winMain = "EyeGazePassword";
    cv::namedWindow(winMain, cv::WINDOW_NORMAL | cv::WINDOW_KEEPRATIO);
#ifdef _WIN32
    RECT workArea{};
    double windowScale = 1.0;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        windowScale = std::min(1.0, std::min((workArea.right-workArea.left-80.0)/960.0,
                                            (workArea.bottom-workArea.top-100.0)/600.0));
        windowScale = std::max(0.4, windowScale);
    }
    cv::resizeWindow(winMain, int(960*windowScale), int(600*windowScale));
#else
    cv::resizeWindow(winMain, 960, 600);
#endif
#ifdef _WIN32
    installMenu(winMain);   // 挂菜单栏：文件/模式/帮助
#endif

    PasswordGate gate;
    DwellSelector dwell;
    NinePointCalibration calibration, pending;
    bool calibrating = false, sampling = false, haveFiltered = false;
    bool captureMode = false;
    RawCapture capture;
    bool waitingForEyes = false, waitingForCenter = false, referenceExpected = false, trackingPaused = false;
    int sensitivity = 2;
    int calDigit = 1, sampleCount = 0;
    double sampleStart = 0, sumX = 0, sumY = 0;
    cv::Point2f filteredRaw;
    std::string calMessage = "K: 9-point calibration";
    bool passwordMode = false;
    cv::Mat frame;
    while (true) {
        cap >> frame;
        if (frame.empty()) break;
        cv::flip(frame, frame, 1); // 镜像，符合照镜子习惯
        cv::Mat cleanFrame = captureMode ? frame.clone() : cv::Mat(); // opt-in only

        TrackResult tr = tracker.process(frame);
        drawOverlay(frame, tr);

        if (referenceExpected && !tracker.eyeReferenceLocked()) {
            referenceExpected = false; trackingPaused = true; calibrating = false; sampling = false;
            waitingForEyes = waitingForCenter = false; calibration = NinePointCalibration{};
            haveFiltered = false; dwell.reset();
            calMessage = "Face lost. Look at 5 and press C, or K to calibrate";
        }

        int curR = -1, curC = -1;
        // 没脸/没眼睛时不选格，避免视线归零后自动"选 5"
        bool validPupil = false;
        for (const auto& eye : tr.eyes) validPupil |= eye.hasPupil;
        cv::Point2f raw;
        const bool rawValid = tracker.rawOffset(raw);
        cv::Point2f bothRaw;
        const bool binocularValid = tracker.rawOffset(bothRaw, true);
        if ((waitingForEyes || waitingForCenter) && binocularValid && tracker.lockEyeReference()) {
            referenceExpected = true; trackingPaused = false;
            if (waitingForCenter) {
                tracker.recenter();
                calMessage = "Center and eye boxes set; K: 9-point calibration";
                waitingForCenter = false;
            } else {
                calMessage = "Look at yellow target, press SPACE";
                waitingForEyes = false;
            }
        }
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (calibrating && sampling) {
            if (binocularValid) { sumX += bothRaw.x; sumY += bothRaw.y; ++sampleCount; }
            if (now - sampleStart >= 1.2) {
                sampling = false;
                if (sampleCount < 4) {
                    calMessage = "Need BOTH eyes. Look at target, SPACE retry";
                } else {
                    pending.set(calDigit, EyeOffset{float(sumX/sampleCount), float(sumY/sampleCount)});
                    ++calDigit;
                    if (calDigit > 9) {
                        calibrating = false;
                        if (pending.usable()) { calibration = pending; sensitivity = 1; calMessage = "Calibration ready. M: password"; }
                        else { calMessage = "Samples too similar. K: retry calibration"; }
                        haveFiltered = false;
                    } else calMessage = "Look at yellow target, press SPACE";
                    sampleCount = 0;
                }
            }
        }
        bool aiming = false;
        if (!captureMode && !trackingPaused && !calibrating && calibration.usable() && rawValid) {
            if (!haveFiltered) { filteredRaw = raw; haveFiltered = true; }
            else filteredRaw = filteredRaw * 0.7f + raw * 0.3f;
            const int digit = calibration.classify(EyeOffset{filteredRaw.x, filteredRaw.y}, static_cast<float>(sensitivity));
            if (digit) { curR = (digit-1)/3; curC = (digit-1)%3; aiming = true; }
        } else if (!captureMode && !trackingPaused && !calibrating && !calibration.usable()) {
            aiming = tr.faceFound && validPupil && gazeToCell(tr.gaze * float(sensitivity), curR, curC);
        } else if (!rawValid) haveFiltered = false;
        int picked = dwell.update(aiming ? curR * 3 + curC + 1 : 0, now);
        DashboardState screen;
        screen.cell = dwell.stableCell();
        screen.progress = dwell.progress(now);
        char dbg[160];
        snprintf(dbg, sizeof(dbg), "%s %s SENS=%dx eyes=%d CELL=%d",
                 calibration.usable() ? "9-CAL" : "FAST", tracker.eyeReferenceLocked() ? "LOCK" : "SEARCH", sensitivity, tracker.validEyeCount(),
                 screen.cell);
        screen.header1 = dbg;
        screen.header2 = "C center | K calibrate | +/- sensitivity | M password | T capture";
        if (rawValid)
            snprintf(dbg, sizeof(dbg), "RAW=(%.4f,%.4f)  NORM=(%.3f,%.3f)", raw.x, raw.y, tr.gaze.x, tr.gaze.y);
        else
            snprintf(dbg, sizeof(dbg), "RAW=WAIT  NORM=(%.3f,%.3f)", tr.gaze.x, tr.gaze.y);
        screen.header3 = dbg;
        if (calibrating) {
            screen.calibrationTarget = calDigit;
            char line[160];
            snprintf(line, sizeof(line), "CAL %d/9  %s  valid=%d", calDigit,
                     sampling ? "HOLD" : calMessage.c_str(), sampleCount);
            screen.header3 = line;
        }

        // ---------- 任务5：密码输入 ----------
        // 宫格数字 1~9 对应密码按键；演示密码为 1234
        if (picked > 0) {
            if (passwordMode) {
                gate.inputDigit((char)('0' + picked));
                std::cout << "[KEY] input length=" << gate.entered().size() << "\n";
            } else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        // 底部状态栏
        std::string status = passwordMode ? "Mode: PASSWORD (demo pw = 1234)" : "Mode: GAZE DEMO";
        if (gate.state() == 1) status += "  >> ACCESS GRANTED";
        if (gate.state() == 2) status += "  >> WRONG PASSWORD";
        screen.footer1 = captureMode ? "CAPTURE MODE: look at digit, press 1-9; T to exit" : status;

        // 已输入的密码用 * 显示
        std::string mask(gate.entered().size(), '*');
        mask += std::string(PasswordGate::kLen - gate.entered().size(), '_');
        screen.footer2 = "PIN: " + mask + (calibrating ? "" : "    " + calMessage);

        cv::Mat canvas = renderDashboard(frame, screen);
        cv::imshow(winMain, canvas);
        int key = cv::waitKey(30);

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 1) { gate.clear(); dwell.reset(); g_menuCmd = 0; }
        if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); dwell.reset(); g_menuCmd = 0; }
#endif

        if (key == 27 || key == 'q' || key == 'Q') break;      // ESC/Q 退出
        if (!calibrating && (key == 't' || key == 'T')) {
            captureMode = !captureMode; passwordMode = false; gate.clear(); dwell.reset();
            calMessage = captureMode ? "CAPTURE: look at target, press 1-9" : "Capture off";
        }
        if (captureMode && key >= '1' && key <= '9') {
            try {
                const std::string path = capture.save(cleanFrame, key-'0');
                calMessage = "Saved raw photo " + std::string(1, char(key)) + " in captures/";
                std::cout << "[CAPTURE] " << path << "\n";
            } catch (const std::exception& e) {
                calMessage = "Capture failed; see console";
                std::cerr << "[CAPTURE] " << e.what() << "\n";
            }
        }
        if (!calibrating && (key == '+' || key == '=')) { sensitivity = std::min(8, sensitivity+1); dwell.reset(); }
        if (!calibrating && (key == '-' || key == '_')) { sensitivity = std::max(1, sensitivity-1); dwell.reset(); }
        if (key == 'r' || key == 'R') { gate.clear(); dwell.reset(); }
        if (!calibrating && (key == 'c' || key == 'C')) {
            tracker.releaseEyeReference(); referenceExpected = false; trackingPaused = true;
            waitingForCenter = true; waitingForEyes = false; calibration = NinePointCalibration{}; haveFiltered = false;
            calMessage = "Look at 5; waiting for BOTH eyes";
            dwell.reset();
        }
        if (!captureMode && (key == 'k' || key == 'K')) {
            tracker.releaseEyeReference(); referenceExpected = false; trackingPaused = true;
            waitingForEyes = true; waitingForCenter = false; calibration = NinePointCalibration{};
            pending = NinePointCalibration{}; calibrating = true; sampling = false;
            calDigit = 1; sampleCount = 0; haveFiltered = false; dwell.reset();
            passwordMode = false; gate.clear();
            calMessage = "Look at 5; waiting for BOTH eyes";
        }
        if (calibrating && !waitingForEyes && key == ' ' && !sampling) {
            sampling = true; sampleStart = now; sumX = sumY = 0; sampleCount = 0; dwell.reset();
        }
        if (!captureMode && (key == 'm' || key == 'M')) {       // 切换模式
            passwordMode = !passwordMode;
            gate.clear();
            dwell.reset();
        }
        // 键盘数字路：与眼控同一入口，方便对比测试（仅密码模式）
        if (!captureMode && !calibrating && passwordMode && key >= '1' && key <= '9') {
            gate.inputDigit((char)key);
            std::cout << "[KEY-kbd] input length=" << gate.entered().size() << "\n";
        }
    }
    return 0;
}
