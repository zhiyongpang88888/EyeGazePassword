// ConsoleApplication1.cpp : 此文件包含 "main" 函数。程序执行将在此处开始并结束。
//

// EyeGazePassword - 扩展版主程序
// 扩展项：E4 EMA滤波+眨眼取消、E5 SHA-256加盐+3次锁定+改密、E7 config.ini+CMake
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <ctime>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"
#include "Config.h"
#include "GazeFilter.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

static bool g_menuQuit = false;
static int  g_menuCmd = 0;
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT = 1001,
    IDM_RESET = 1002,
    IDM_MODE = 1003,
    IDM_ABOUT = 1004,
    IDM_CONTROL = 1005,
    IDM_RECENTER = 1006,
    IDM_CALIB = 1007,
    IDM_CLEARCAL = 1008,
    IDM_VOICE = 1009,
    IDM_CHGPWD = 1010,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:     g_menuQuit = true; break;
        case IDM_RESET:    g_menuCmd = 1;    break;
        case IDM_MODE:     g_menuCmd = 2;    break;
        case IDM_CONTROL:  g_menuCmd = 3;    break;
        case IDM_RECENTER: g_menuCmd = 4;    break;
        case IDM_CALIB:    g_menuCmd = 5;    break;
        case IDM_CLEARCAL: g_menuCmd = 6;    break;
        case IDM_VOICE:    g_menuCmd = 7;    break;
        case IDM_CHGPWD:   g_menuCmd = 8;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo（扩展版）\n\n"
                L"· 九宫格凝视约 1 秒选中；眨眼可取消当前凝视进度。\n"
                L"· K 引导标定（眼5点+头5点）；C 重取零位；X 清除标定。\n"
                L"· 默认融合控制，H 切换 融合/眼睛/头部。\n"
                L"· 密码采用 SHA-256 加盐存储，错误 3 次锁定 30 秒。\n"
                L"· N 键或菜单可修改密码；M 切换密码模式。",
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

    HMENU hBar = CreateMenu();
    HMENU hFile = CreatePopupMenu();
    HMENU hMode = CreatePopupMenu();
    HMENU hHelp = CreatePopupMenu();

    AppendMenuW(hFile, MF_STRING, IDM_EXIT, L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE, L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_CONTROL, L"切换控制模式 融合/眼睛/头部(&H)");
    AppendMenuW(hMode, MF_STRING, IDM_RECENTER, L"重置零位/中立位(&C)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIB, L"开始眼/头引导式标定(&K)");
    AppendMenuW(hMode, MF_STRING, IDM_CLEARCAL, L"清除标定(&X)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET, L"重置密码输入(&R)");
    AppendMenuW(hMode, MF_STRING, IDM_CHGPWD, L"修改密码(&N)...");
    AppendMenuW(hHelp, MF_STRING, IDM_VOICE, L"语音指导开关(&V)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT, L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif

static const int kGridN = 3;
struct GridUI {
    cv::Rect cells[3][3];
    cv::Rect area;
    int dwellFrames = 25;
    int progress[3][3] = {};
};

static void layoutGrid(GridUI& g, const cv::Rect& area)
{
    g.area = area;
    int w = area.width / kGridN, h = area.height / kGridN;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            g.cells[r][c] = cv::Rect(area.x + c * w, area.y + r * h, w, h);
}

static void resetGridProgress(GridUI& g)
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) g.progress[r][c] = 0;
}

static bool gazeToCell(const cv::Point2f& gaze, int& r, int& c,
    float dead = 0.35f, float idle = 0.15f)
{
    if (std::fabs(gaze.x) < idle && std::fabs(gaze.y) < idle) return false;
    c = gaze.x < -dead ? 0 : (gaze.x > dead ? 2 : 1);
    r = gaze.y < -dead ? 0 : (gaze.y > dead ? 2 : 1);
    return true;
}

static int drawGrid(cv::Mat& canvas, GridUI& g, int curR, int curC, bool aiming)
{
    static const char* labels[3][3] = { { "1","2","3" },{ "4","5","6" },{ "7","8","9" } };
    int picked = 0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            bool hot = aiming && r == curR && c == curC;
            if (hot) {
                g.progress[r][c]++;
                if (g.progress[r][c] >= g.dwellFrames) {
                    picked = r * 3 + c + 1;
                    resetGridProgress(g);
                }
            }
            else {
                g.progress[r][c] = 0;
            }

            cv::Rect cr = g.cells[r][c];
            cv::Mat roi = canvas(cr);
            cv::Mat lay(roi.size(), CV_8UC3,
                hot ? cv::Scalar(0, 150, 0) : cv::Scalar(50, 50, 50));
            cv::addWeighted(lay, hot ? 0.55 : 0.40, roi, hot ? 0.45 : 0.60, 0, roi);
            cv::rectangle(canvas, cr, hot ? cv::Scalar(0, 220, 0) : cv::Scalar(90, 90, 90), 2);

            if (hot) {
                float p = (float)g.progress[r][c] / g.dwellFrames;
                cv::rectangle(canvas,
                    cv::Rect(cr.x + 2, cr.y + 2, (int)((cr.width - 4) * p), 6),
                    cv::Scalar(0, 255, 255), cv::FILLED);
            }
            int baseline = 0;
            cv::Size ts = cv::getTextSize(labels[r][c], cv::FONT_HERSHEY_SIMPLEX, 1.6, 3, &baseline);
            cv::Point org(cr.x + (cr.width - ts.width) / 2,
                cr.y + (cr.height + ts.height) / 2);
            cv::putText(canvas, labels[r][c], org, cv::FONT_HERSHEY_SIMPLEX, 1.6,
                hot ? cv::Scalar(0, 255, 0) : cv::Scalar(230, 230, 230),
                3, cv::LINE_AA);
        }
    }
    return picked;
}

static const char* ctrlName(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:  return "EYE ONLY";
    case ControlMode::HeadOnly: return "HEAD ONLY";
    default:                    return "FUSED";
    }
}
static ControlMode nextCtrl(ControlMode m)
{
    return (ControlMode)(((int)m + 1) % 3);
}

static int countPupils(const TrackResult& tr)
{
    int n = 0;
    for (const auto& e : tr.eyes) if (e.hasPupil) ++n;
    return n;
}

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
    cv::putText(frame, "eyes=" + std::to_string(tr.eyes.size()) +
        "  pupil=" + std::to_string(pupils),
        cv::Point(10, 58), cv::FONT_HERSHEY_SIMPLEX, 0.6,
        pupils >= 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255), 2);

    cv::Point fc(tr.faceBox.x + tr.faceBox.width / 2,
        tr.faceBox.y + tr.faceBox.height / 2);
    auto arrow = [&](const cv::Point2f& g, const cv::Scalar& c, int thick) {
        cv::Point tip = fc + cv::Point((int)(g.x * 0.45f * tr.faceBox.width),
            (int)(g.y * 0.45f * tr.faceBox.height));
        cv::line(frame, fc, tip, c, thick, cv::LINE_AA);
        cv::circle(frame, tip, 4, c, cv::FILLED);
        };
    arrow(tr.gazeEye, cv::Scalar(0, 255, 0), 2);
    arrow(tr.gazeHead, cv::Scalar(0, 165, 255), 2);
    arrow(tr.gaze, cv::Scalar(255, 0, 255), 1);

    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(tr.gaze.x * 80), (int)(tr.gaze.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

static const char* calibStateName(const GazeTracker& t)
{
    if (t.hasEyeCalibration() && t.hasHeadCalibration()) return "EYE+HEAD";
    if (t.hasEyeCalibration()) return "EYE";
    if (t.hasHeadCalibration()) return "HEAD";
    return "AUTO";
}

static void drawCalibration(cv::Mat& canvas, const GridUI& grid, const GazeTracker& t)
{
    int r = 1, c = 1;
    t.calibTargetCell(r, c);
    cv::Rect cr = grid.cells[r][c];
    cv::Point center(cr.x + cr.width / 2, cr.y + cr.height / 2);

    cv::rectangle(canvas, cr, cv::Scalar(0, 220, 220), 3);
    int radius = 16 + (t.calibPreparing() ? 4 : 0);
    cv::circle(canvas, center, radius, cv::Scalar(0, 255, 255), cv::FILLED, cv::LINE_AA);
    cv::circle(canvas, center, radius + 12, cv::Scalar(0, 200, 200), 2, cv::LINE_AA);

    float p = t.calibProgress();
    if (p > 0.001f) {
        cv::ellipse(canvas, center, cv::Size(radius + 24, radius + 24), 0.0,
            -90.0, -90.0 + 360.0 * p, cv::Scalar(0, 255, 0), 5, cv::LINE_AA);
    }

    std::string msg = std::string("CALIBRATION ") + (t.calibHeadPhase() ? "HEAD " : "EYE ")
        + std::to_string(t.calibStep() + 1) + "/" + std::to_string(t.calibTotal());
    if (t.calibPreparing())      msg += "  -  get ready, look at the dot";
    else if (t.calibHeadPhase()) msg += "  -  turn head toward the dot";
    else                         msg += "  -  keep head still, look at the dot";

    cv::putText(canvas, msg, cv::Point(10, canvas.rows - 40),
        cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 255), 2, cv::LINE_AA);
    cv::putText(canvas, "ESC = cancel calibration", cv::Point(10, canvas.rows - 12),
        cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(220, 220, 220), 1, cv::LINE_AA);
}

static void speakCalibStep(VoiceGuide& voice, const GazeTracker& t)
{
    int step = t.calibStep() + 1;
    if (!t.calibHeadPhase()) {
        switch (step) {
        case 1: voice.say(L"眼动标定，第一点。请保持头部不动，注视屏幕中央的圆点。",
            L"Eye calibration, point one. Keep your head still and look at the center dot."); break;
        case 2: voice.say(L"第二点，请向左看。", L"Point two, look left."); break;
        case 3: voice.say(L"第三点，请向右看。", L"Point three, look right."); break;
        case 4: voice.say(L"第四点，请向上看。", L"Point four, look up."); break;
        case 5: voice.say(L"第五点，请向下看。", L"Point five, look down."); break;
        default: break;
        }
    }
    else {
        switch (step) {
        case 1: voice.say(L"眼动标定完成。现在做头部标定，请用头部跟随圆点。第一点，回到中央。",
            L"Eye calibration complete. Head calibration: follow the dot with your head. Point one, back to the center."); break;
        case 2: voice.say(L"第二点，头部向左转。", L"Point two, turn your head left."); break;
        case 3: voice.say(L"第三点，头部向右转。", L"Point three, turn your head right."); break;
        case 4: voice.say(L"第四点，头向上抬。", L"Point four, tilt your head up."); break;
        case 5: voice.say(L"第五点，头向下低。", L"Point five, tilt your head down."); break;
        default: break;
        }
    }
}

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
    if (opencvDir) return std::string(opencvDir) + "/etc/haarcascades";
    return "";
}

static int autoPickCamera()
{
    for (int i = 0; i < 4; i++) {
        cv::VideoCapture c(i);
        if (!c.isOpened()) continue;
        cv::Mat f;
        for (int k = 0; k < 10; k++) c >> f;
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

// 控制台改密：old new
static void promptChangePassword(PasswordGate& gate)
{
    std::string oldPin, newPin;
    std::cout << "\n[SECURITY] 修改密码：请在控制台输入 旧密码 新密码（如 1234 5678）：" << std::flush;
    if (!(std::cin >> oldPin >> newPin)) return;
    if (gate.changePassword(oldPin, newPin)) {
        std::cout << "[SECURITY] password changed OK\n";
    }
    else {
        std::cout << "[SECURITY] password change FAILED (old wrong or format invalid)\n";
    }
}

int main(int argc, char** argv)
{
    // ---------- E7：加载 config.ini ----------
    Config cfg;
    const char* cfgCandidates[] = { "config.ini", "../config.ini", "../../config.ini" };
    std::string cfgPath;
    for (auto p : cfgCandidates) {
        if (cfg.load(p)) { cfgPath = p; break; }
    }
    if (!cfgPath.empty()) std::cout << "[CONFIG] loaded " << cfgPath << "\n";
    else std::cout << "[CONFIG] config.ini not found; using defaults\n";

    int camIndex = cfg.getInt("camera.index", 0);
    bool camSpecified = false;
    bool autoPick = cfg.getBool("camera.auto_pick", true);
    std::string videoPath = cfg.getStr("camera.video_path", "");
    int maxFrames = cfg.getInt("camera.frames", 0);
    bool loopVideo = cfg.getBool("camera.loop", false);
    bool autoCalib = cfg.getBool("calib.autostart", false);

    float deadZone = cfg.getFloat("grid.dead", 0.35f);
    float idleZone = cfg.getFloat("grid.idle", 0.15f);
    int dwellFrames = cfg.getInt("grid.dwell_frames", 25);

    float emaAlpha = cfg.getFloat("filter.alpha", 0.20f);
    bool blinkCancel = cfg.getBool("filter.blink_cancel", true);

    std::string passwdFile = cfg.getStr("security.passwd_file", "data/passwd.cfg");
    int maxAttempts = cfg.getInt("security.max_attempts", 3);
    int lockSeconds = cfg.getInt("security.lock_seconds", 30);

    std::string calibPath = cfg.getStr("calib.path", "data/calibration.yml");

    // 命令行覆盖
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc) { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc) { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate") { autoCalib = true; }
        else if (a == "--loop") { loopVideo = true; }
        else if (a == "--config" && i + 1 < argc) { cfg.load(argv[++i]); }
    }

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades.\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    bool calibLoaded = false;
    {
        std::ifstream f(calibPath);
        if (f.good() && tracker.loadCalibration(calibPath)) {
            calibLoaded = true;
            const CalibData& cd = tracker.calibration();
            std::cout << "[CALIB] loaded " << calibPath
                << " (eye=" << (cd.eyeValid ? "on" : "off")
                << ", head=" << (cd.headValid ? "on" : "off") << ")\n";
        }
        else {
            std::cout << "[CALIB] no calibration.yml; auto-range. Press K to calibrate.\n";
        }
    }

    cv::VideoCapture cap;
    if (!videoPath.empty()) cap.open(videoPath);
    else {
        if (!camSpecified && autoPick) camIndex = autoPickCamera();
        cap.open(camIndex);
    }
    if (!cap.isOpened()) {
        std::cerr << "[ERROR] cannot open camera/video. Try --camera 1 or --video test.mp4\n";
        return 1;
    }
    std::cout << "[INFO] using " << (videoPath.empty() ? "camera " : "video ")
        << (videoPath.empty() ? std::to_string(camIndex) : videoPath) << "\n";

    const std::string winMain = "EyeGazePassword";
    cv::namedWindow(winMain, cv::WINDOW_AUTOSIZE);
#ifdef _WIN32
    installMenu(winMain);
#endif

    VoiceGuide voice;
    bool voiceInited = false;

    if (autoCalib) {
        tracker.startCalibration();
        std::cout << "[CALIB] auto-start via config/--calibrate\n";
    }

    GridUI grid;
    grid.dwellFrames = dwellFrames;

    // ---------- E5：密码安全初始化 ----------
    PasswordGate gate;
    gate.init(passwdFile, maxAttempts, lockSeconds, "1234");

    // ---------- E4：EMA 滤波器 ----------
    EmaFilter2D filterEye(emaAlpha);
    EmaFilter2D filterHead(emaAlpha);
    EmaFilter2D filterFused(emaAlpha);

    bool passwordMode = false;
    int calibCooldown = 0;
    int calibToast = 0;

    cv::Mat frame;
    int frameNo = 0;
    while (true) {
        cap >> frame;
        if (frame.empty()) {
            if (loopVideo && !videoPath.empty()) {
                cap.open(videoPath);
                if (!cap.isOpened()) break;
                continue;
            }
            break;
        }
        if (maxFrames > 0 && frameNo >= maxFrames) break;
        ++frameNo;
        cv::flip(frame, frame, 1);

        TrackResult tr = tracker.process(frame);

        // ---------- E4：EMA 滤波（保留 rawEye/rawHead 用于调试） ----------
        if (tr.faceFound) {
            tr.gazeEye = filterEye.apply(tr.gazeEye);
            tr.gazeHead = filterHead.apply(tr.gazeHead);
            tr.gaze = filterFused.apply(tr.gaze);
        }
        else {
            filterEye.reset();
            filterHead.reset();
            filterFused.reset();
        }

        if (!voiceInited) {
            voiceInited = true;
            bool voiceOk = voice.init();
            if (voiceOk) {
                std::cout << "[VOICE] SAPI ready (" << (voice.chineseVoice() ? "Chinese" : "English fallback")
                    << "); V toggles voice\n" << std::flush;
                if (!autoCalib && voice.enabled())
                    voice.say(L"语音指导已就绪。按 K 开始标定。", L"Voice guide ready. Press K to calibrate.");
            }
            else {
                std::cout << "[VOICE] SAPI unavailable; voice guide disabled\n" << std::flush;
            }
        }

        if (tracker.consumeCalibFinished()) {
            const CalibData& cd = tracker.calibration();
            std::cout << "[CALIB] finished: eye "
                << (tracker.calibLastEyeOk() ? "OK" : "failed/kept")
                << ", head " << (tracker.calibLastHeadOk() ? "OK" : "failed/kept") << "\n";
            if (cd.eyeValid)
                std::cout << "  eye  center=(" << cd.eyeCenter.x << ", " << cd.eyeCenter.y
                << ") scale=(" << cd.eyeScale.x << ", " << cd.eyeScale.y << ")\n";
            if (cd.headValid)
                std::cout << "  head center=(" << cd.headCenter.x << ", " << cd.headCenter.y
                << ") scale=(" << cd.headScale.x << ", " << cd.headScale.y << ")\n";
            if (tracker.calibrationValid()) {
                if (tracker.saveCalibration(calibPath))
                    std::cout << "[CALIB] saved " << calibPath << "\n";
                else
                    std::cout << "[CALIB] WARNING: cannot save " << calibPath << "\n";
            }
            else {
                std::cout << "[CALIB] no valid calibration; still using auto-range\n";
            }
            std::cout.flush();

            if (tracker.calibLastEyeOk() && tracker.calibLastHeadOk())
                voice.say(L"标定完成，眼动和头部标定均成功。请回到正前方。",
                    L"Calibration complete. Eye and head succeeded. Please return to the center.");
            else if (tracker.calibLastEyeOk())
                voice.say(L"标定完成，眼动成功，头部未成功。可以按 K 重做。",
                    L"Calibration complete. Eye succeeded, head failed. Press K to retry.");
            else if (tracker.calibLastHeadOk())
                voice.say(L"标定完成，头部成功，眼动未成功。可以按 K 重做。",
                    L"Calibration complete. Head succeeded, eye failed. Press K to retry.");
            else
                voice.say(L"标定失败，请调整坐姿和光线后按 K 重试。",
                    L"Calibration failed. Adjust your position and lighting, then press K to retry.");

            calibCooldown = 40;
            calibToast = 75;
        }

        static int lastCalibStepKey = -1;
        if (tracker.isCalibrating()) {
            int k = (tracker.calibHeadPhase() ? 100 : 0) + tracker.calibStep();
            if (k != lastCalibStepKey) {
                lastCalibStepKey = k;
                std::cout << "[CALIB] " << (tracker.calibHeadPhase() ? "HEAD " : "EYE ")
                    << (tracker.calibStep() + 1) << "/" << tracker.calibTotal()
                    << (tracker.calibPreparing() ? "  (get ready)" : "") << "\n"
                    << std::flush;
                speakCalibStep(voice, tracker);
            }
        }
        else {
            lastCalibStepKey = -1;
        }

        drawOverlay(frame, tr);

        cv::Mat canvas = frame.clone();
        int barH = 56;
        int gs = std::min(canvas.cols, canvas.rows - barH) * 85 / 100;
        layoutGrid(grid, cv::Rect((canvas.cols - gs) / 2,
            (canvas.rows - barH - gs) / 2, gs, gs));

        if (calibCooldown > 0) --calibCooldown;

        // ---------- E4：眨眼取消当前凝视进度 ----------
        int pupilCount = countPupils(tr);
        bool blinked = tr.faceFound && !tr.eyes.empty() && pupilCount == 0;
        if (blinkCancel && blinked && !tracker.isCalibrating()) {
            resetGridProgress(grid);
        }

        int curR = -1, curC = -1;
        bool aiming = !tracker.isCalibrating() && calibCooldown <= 0
            && tr.faceFound && !gate.isLocked()
            && gazeToCell(tr.gaze, curR, curC, deadZone, idleZone);

        static int lastR = -1, lastC = -1, same = 0;
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 5 && !blinked;

        {
            char dbg[192];
            snprintf(dbg, sizeof(dbg), "eye=(%.2f,%.2f)  head=(%.2f,%.2f)  ctl=(%.2f,%.2f)%s",
                tr.gazeEye.x, tr.gazeEye.y, tr.gazeHead.x, tr.gazeHead.y,
                tr.gaze.x, tr.gaze.y, stable ? "  aiming" : "");
            cv::putText(canvas, dbg, cv::Point(10, 84),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);
            snprintf(dbg, sizeof(dbg), "cell=(%d,%d)  Ctrl:%s  pose:%s  filter:a=%.2f%s",
                curR, curC, ctrlName(tracker.controlMode()),
                tracker.poseEnabled() ? (tr.poseFresh ? "on" : "hold") : "off",
                emaAlpha, blinked ? "  BLINK" : "");
            cv::putText(canvas, dbg, cv::Point(10, 106),
                cv::FONT_HERSHEY_SIMPLEX, 0.55, cv::Scalar(255, 255, 0), 1);

            snprintf(dbg, sizeof(dbg), "rawEye=(%.2f,%.2f) rawHead=(%.2f,%.2f) calib=%s voice=%s%s",
                tr.rawEye.x, tr.rawEye.y, tr.rawHead.x, tr.rawHead.y,
                calibStateName(tracker), voice.enabled() ? "ON" : "OFF",
                tracker.isCalibrating() ? "  CALIBRATING" : "");
            cv::putText(canvas, dbg, cv::Point(10, 128),
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            const CalibData& cd = tracker.calibration();
            if (cd.eyeValid || cd.headValid) {
                snprintf(dbg, sizeof(dbg), "eScale=(%.2f,%.2f)  hScale=(%.2f,%.2f)",
                    cd.eyeScale.x, cd.eyeScale.y, cd.headScale.x, cd.headScale.y);
                cv::putText(canvas, dbg, cv::Point(10, 148),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 220, 220), 1);
            }
        }

        int picked = drawGrid(canvas, grid, curR, curC, stable);
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        if (picked > 0 && !tracker.isCalibrating()) {
            if (passwordMode) {
                if (!gate.isLocked()) {
                    gate.inputDigit((char)('0' + picked));
                    std::cout << "[KEY] " << picked << "  password=" << gate.entered() << "\n";
                }
            }
            else {
                std::cout << "[GAZE] looking at " << picked << "\n";
            }
        }

        if (!tracker.isCalibrating()) {
            if (calibToast > 0) {
                cv::putText(canvas, "CALIBRATION FINISHED - see console",
                    cv::Point(10, frame.rows - 40),
                    cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(0, 255, 0), 2);
                --calibToast;
            }
            else {
                std::string status = passwordMode ? "Mode: PASSWORD (SHA-256 secured)" : "Mode: GAZE DEMO";
                if (gate.state() == 1) status += "  >> ACCESS GRANTED";
                if (gate.state() == 2) status += "  >> WRONG PASSWORD";
                if (gate.isLocked()) {
                    status += "  [LOCKED " + std::to_string(gate.lockRemainSeconds()) + "s]";
                }
                cv::putText(canvas, status, cv::Point(10, frame.rows - 40),
                    cv::FONT_HERSHEY_SIMPLEX, 0.7,
                    gate.isLocked() ? cv::Scalar(0, 0, 255) : cv::Scalar(255, 255, 255), 2);

                std::string mask(gate.entered().size(), '*');
                if ((int)mask.size() < PasswordGate::kLen)
                    mask += std::string(PasswordGate::kLen - mask.size(), '_');
                cv::putText(canvas, "PIN: " + mask + "   fail=" +
                    std::to_string(gate.failCount()) + "/" + std::to_string(gate.maxAttempts()),
                    cv::Point(10, frame.rows - 12),
                    cv::FONT_HERSHEY_SIMPLEX, 0.9, cv::Scalar(0, 255, 255), 2);
            }
        }

        cv::imshow(winMain, canvas);
        int key = cv::waitKey(30);

        auto toggleVoice = [&]() {
            voice.toggle();
            std::cout << "[VOICE] " << (voice.enabled() ? "ON" : "OFF") << "\n";
            if (voice.enabled()) voice.say(L"语音指导已开启。", L"Voice guide on.");
            };

#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 7) { toggleVoice(); g_menuCmd = 0; }
        if (g_menuCmd == 8) { promptChangePassword(gate); g_menuCmd = 0; }
        if (g_menuCmd == 5) {
            if (!tracker.isCalibrating()) {
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
            }
            g_menuCmd = 0;
        }
        if (g_menuCmd == 6) {
            tracker.clearCalibration();
            std::remove(calibPath.c_str());
            std::cout << "[CALIB] cleared; using auto-range\n";
            voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            g_menuCmd = 0;
        }
        if (!tracker.isCalibrating()) {
            if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 3) {
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
                g_menuCmd = 0;
            }
            if (g_menuCmd == 4) {
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                g_menuCmd = 0;
            }
        }
        else {
            g_menuCmd = 0;
        }
#endif

        if (tracker.isCalibrating()) {
            if (key == 27) {
                tracker.cancelCalibration();
                std::cout << "[CALIB] cancelled\n";
                voice.say(L"已取消标定。", L"Calibration cancelled.");
            }
            if (key == 'v' || key == 'V') toggleVoice();
        }
        else {
            if (key == 27 || key == 'q' || key == 'Q') break;

            if (key == 'k' || key == 'K') {
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
            }
            if (key == 'x' || key == 'X') {
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                std::cout << "[CALIB] cleared; using auto-range\n";
                voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            }
            if (key == 'v' || key == 'V') toggleVoice();
            if (key == 'r' || key == 'R') gate.clear();
            if (key == 'n' || key == 'N') promptChangePassword(gate);   // E5 改密
            if (key == 'm' || key == 'M') {
                passwordMode = !passwordMode;
                gate.clear();
            }
            if (key == 'h' || key == 'H') {
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
            }
            if (key == 'c' || key == 'C') {
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
            }
            if (key == 'p' || key == 'P') {
                tracker.setPoseEnabled(!tracker.poseEnabled());
                std::cout << "[HEAD] pose term " << (tracker.poseEnabled() ? "ON" : "OFF") << "\n";
            }
            if (passwordMode && key >= '1' && key <= '9') {
                if (!gate.isLocked()) {
                    gate.inputDigit((char)key);
                    std::cout << "[KEY-kbd] " << (char)key
                        << "  password=" << gate.entered() << "\n";
                }
            }
        }
    }
    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}

// 运行程序: Ctrl + F5 或调试 >“开始执行(不调试)”菜单
// 调试程序: F5 或调试 >“开始调试”菜单

// 入门使用技巧: 
//   1. 使用解决方案资源管理器窗口添加/管理文件
//   2. 使用团队资源管理器窗口连接到源代码管理
//   3. 使用输出窗口查看生成输出和其他消息
//   4. 使用错误列表窗口查看错误
//   5. 转到“项目”>“添加新项”以创建新的代码文件，或转到“项目”>“添加现有项”以将现有代码文件添加到项目
//   6. 将来，若要再次打开此项目，请转到“文件”>“打开”>“项目”并选择 .sln 文件
