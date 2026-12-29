// EyeGazePassword - 课设 demo 主程序
// 功能：摄像头采集 / 人脸检测 / 人眼检测 / 视线追踪 / 头+眼融合控制 / 密码输入
// 键盘：3 列 x 4 行（1~9 + 退格 / 0 / 确定），注视约 0.7 秒选中
// 按键：ESC或Q退出，R重新输入密码，M切换模式，H切换控制模式(融合/眼睛/头部)，
//       C重置零位，K引导式标定，X清除标定，V语音开关，D显示/隐藏调试信息，
//       Enter=确定，Backspace=退格，P开关头部转角项
// 菜单：文件-退出；模式-切换/重置/控制模式；帮助-关于
#include <opencv2/opencv.hpp>
#include <iostream>
#include <string>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>
#include "GazeTracker.h"
#include "PasswordGate.h"
#include "VoiceGuide.h"
#include "UiTheme.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 的 min/max 宏吃掉 std::min/std::max
#endif
#include <windows.h>

// ---------------- Win32 菜单（给 OpenCV 窗口挂真正的菜单栏） ----------------
// OpenCV 自带窗口过程不认识菜单命令，所以子类化它：收到 WM_COMMAND 时
// 记下命令码，主循环每帧读取执行（同一 UI 线程，安全）。
static bool g_menuQuit = false;
static int  g_menuCmd = 0;   // 1=重置密码  2=切换密码模式  3=切换控制模式  4=重置头部中立位
static WNDPROC g_origWndProc = nullptr;

enum MenuId {
    IDM_EXIT     = 1001,
    IDM_RESET    = 1002,
    IDM_MODE     = 1003,
    IDM_ABOUT    = 1004,
    IDM_CONTROL  = 1005,
    IDM_RECENTER = 1006,
    IDM_CALIB    = 1007,
    IDM_CLEARCAL = 1008,
    IDM_VOICE    = 1009,
};

static LRESULT CALLBACK MenuWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDM_EXIT:     g_menuQuit = true; break;
        case IDM_RESET:    g_menuCmd  = 1;    break;
        case IDM_MODE:     g_menuCmd  = 2;    break;
        case IDM_CONTROL:  g_menuCmd  = 3;    break;
        case IDM_RECENTER: g_menuCmd  = 4;    break;
        case IDM_CALIB:    g_menuCmd  = 5;    break;
        case IDM_CLEARCAL: g_menuCmd  = 6;    break;
        case IDM_VOICE:    g_menuCmd  = 7;    break;
        case IDM_ABOUT:
            MessageBoxW(hWnd,
                L"EyeGazePassword 课设 Demo\n\n"
                L"键盘 3x4：上三排是数字 1~9，最后一排是 退格 / 0 / 确定。\n"
                L"注视某个键约 0.7 秒即选中（键上会显示进度条）。\n"
                L"K 键开始引导式标定：先眼 5 点，再头 5 点；全程有语音提示，结果自动保存。\n"
                L"C 键重取零位，X 键清除标定回到自动量程，V 键开关语音指导，D 键显示调试信息。\n"
                L"默认是「头+眼融合」控制：转头/移头和转眼都能选键；\n"
                L"H 键切换 融合 / 只用眼睛 / 只用头部。\n"
                L"键盘：Enter 确定、Backspace 退格、0~9 直接输入。\n"
                L"演示密码 1234，输满后看「确定」键提交（M 键或菜单切换密码模式）。",
                L"关于", MB_OK | MB_ICONINFORMATION);
            break;
        }
        return 0;
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

// 真正无边框全屏：去掉标题栏和菜单栏，窗口铺满整个屏幕。
// OpenCV 的 WND_PROP_FULLSCREEN 在 Win32 下仍会保留外挂的菜单栏，会让画面被挤掉一条，
// 所以这里直接改窗口样式；键盘快捷键和界面上的按钮不受影响。
static void enterBorderlessFullscreen(const std::string& title, int w, int h)
{
    HWND hWnd = FindWindowW(NULL, std::wstring(title.begin(), title.end()).c_str());
    if (!hWnd) return;
    SetMenu(hWnd, NULL);
    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    style &= ~(LONG_PTR)WS_OVERLAPPEDWINDOW;
    style |= (LONG_PTR)(WS_POPUP | WS_VISIBLE);
    SetWindowLongPtrW(hWnd, GWL_STYLE, style);
    SetWindowPos(hWnd, HWND_TOPMOST, 0, 0, w, h,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    SetForegroundWindow(hWnd);
}

static void installMenu(const std::string& title)
{
    HWND hWnd = FindWindowW(NULL, std::wstring(title.begin(), title.end()).c_str());
    if (!hWnd) return;

    HMENU hBar   = CreateMenu();
    HMENU hFile  = CreatePopupMenu();   // 文件
    HMENU hMode  = CreatePopupMenu();   // 模式
    HMENU hHelp  = CreatePopupMenu();   // 帮助

    AppendMenuW(hFile, MF_STRING, IDM_EXIT,     L"退出(&X)\tAlt+F4");
    AppendMenuW(hMode, MF_STRING, IDM_MODE,     L"切换 视线/密码 模式(&M)");
    AppendMenuW(hMode, MF_STRING, IDM_CONTROL,  L"切换控制模式 融合/眼睛/头部(&H)");
    AppendMenuW(hMode, MF_STRING, IDM_RECENTER, L"重置零位/中立位(&C)");
    AppendMenuW(hMode, MF_STRING, IDM_CALIB,    L"开始眼/头引导式标定(&K)");
    AppendMenuW(hMode, MF_STRING, IDM_CLEARCAL, L"清除标定，回到自动量程(&X)");
    AppendMenuW(hMode, MF_STRING, IDM_RESET,    L"重置密码(&R)");
    AppendMenuW(hHelp, MF_STRING, IDM_VOICE,    L"语音指导开关(&V)");
    AppendMenuW(hHelp, MF_STRING, IDM_ABOUT,    L"关于(&A)...");

    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hFile, L"文件(&F)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hMode, L"模式(&M)");
    AppendMenuW(hBar, MF_POPUP, (UINT_PTR)hHelp, L"帮助(&H)");

    SetMenu(hWnd, hBar);
    // 子类化：替换窗口过程，接管菜单命令，其余消息仍交回 OpenCV
    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    DrawMenuBar(hWnd);
}
#endif // _WIN32

// ---------------- 键盘布局（3 列 x 4 行） ----------------
//   1 2 3
//   4 5 6
//   7 8 9
//   ⌫ 0 ✓       最后一排：退格 / 数字 0 / 确定
// 方向与屏幕位置一致（所见即所得）：看左上 = 1，看正前 = 5
static const int kGridRows = 4;
static const int kGridCols = 3;

// 画布按屏幕实际分辨率创建（全屏显示）；界面以 768 像素高为基准等比缩放，
// 这样 1366x768、1440x960、1920x1080 等屏幕上的键都能同步变大。
static int   g_canvasW = 1024;
static int   g_canvasH = 768;
static float g_ui = 1.0f;
static inline int ui(int v) { return (int)std::lround(v * g_ui); }

enum KeyKind { KeyDigit = 0, KeyBackspace = 1, KeyConfirm = 2 };

struct GazeKey {
    const char* label;
    int kind;
    char digit;
};

    static const GazeKey kKeys[kGridRows][kGridCols] = {
    { {"1", KeyDigit, '1'}, {"2", KeyDigit, '2'}, {"3", KeyDigit, '3'} },
    { {"4", KeyDigit, '4'}, {"5", KeyDigit, '5'}, {"6", KeyDigit, '6'} },
    { {"7", KeyDigit, '7'}, {"8", KeyDigit, '8'}, {"9", KeyDigit, '9'} },
    { {"退格", KeyBackspace, 0}, {"0", KeyDigit, '0'}, {"确定", KeyConfirm, 0} },
};

struct GridUI {
    cv::Rect cells[kGridRows][kGridCols];
    cv::Rect area;                                  // 整个键盘区域
    float dwellMs = 700.f;                          // 凝视多久算"选中"（毫秒，不依赖帧率）
    float progress[kGridRows][kGridCols] = {};      // 每键已凝视毫秒数
    float anim[kGridRows][kGridCols] = {};          // 高亮淡入淡出
    float flash[kGridRows][kGridCols] = {};         // 选中瞬间的闪光
};

static void layoutGrid(GridUI& g, const cv::Rect& area, int pad = 16, int gap = 12)
{
    g.area = area;
    int cw = (area.width  - 2 * pad - (kGridCols - 1) * gap) / kGridCols;
    int ch = (area.height - 2 * pad - (kGridRows - 1) * gap) / kGridRows;
    for (int r = 0; r < kGridRows; r++)
        for (int c = 0; c < kGridCols; c++)
            g.cells[r][c] = cv::Rect(area.x + pad + c * (cw + gap),
                                     area.y + pad + r * (ch + gap), cw, ch);
}

// 视线 -> 行列。
// 标定后的坐标（keyCoords=true）直接是 3 列 x 4 行键盘的归一化坐标：
//   列中心 -2/3, 0, +2/3（分界 ±1/3），行中心 -3/4, -1/4, +1/4, +3/4（分界 -1/2, 0, +1/2）。
// 未标定时仍沿用旧的自动量程分界（纵向乘 kRowScale）。
// 另外加入"回差"：已经落在某个键上后，要离开它必须多跨过边界 eps，
// 避免视线在边界附近抖动导致凝视进度被反复清零。
static const float kDeadX    = 0.30f;   // 旧模式的左右分界
static const float kRowScale = 1.25f;   // 旧模式的纵向放大系数
static const float kRowEdge[3] = { -0.45f, 0.20f, 0.62f };

static bool gazeToCell(const cv::Point2f& gaze, bool keyCoords,
                       int prevR, int prevC, int& r, int& c)
{
    float bx[2], by[3];
    float x = gaze.x, y = gaze.y;
    const float eps = 0.04f;
    if (keyCoords) {
        bx[0] = -1.f / 3.f; bx[1] = 1.f / 3.f;
        by[0] = -0.5f; by[1] = 0.0f; by[2] = 0.5f;
    } else {
        y = gaze.y * kRowScale;
        bx[0] = -kDeadX; bx[1] = kDeadX;
        by[0] = kRowEdge[0]; by[1] = kRowEdge[1]; by[2] = kRowEdge[2];
    }
    if (prevR >= 0 && prevC >= 0) {
        // 把当前格向四周外扩 eps：只有明确跨过边界才换格
        for (int i = 0; i < 2; ++i)
            bx[i] += (prevC <= i) ? eps : -eps;
        for (int i = 0; i < 3; ++i)
            by[i] += (prevR <= i) ? eps : -eps;
    }
    c = x < bx[0] ? 0 : (x > bx[1] ? 2 : 1);
    r = y < by[0] ? 0 : (y < by[1] ? 1 : (y < by[2] ? 2 : 3));
    return true;
}

// 画一个键：圆角底 + 淡入高亮 + 图标/数字 + 凝视进度条。
// 键的尺寸随全屏面积变化，内部字号/图标/圆角都按格子高度等比缩放。
static void drawKey(cv::Mat& img, const GridUI& g, int r, int c)
{
    const uitheme::Palette& P = uitheme::palette();
    const GazeKey& k = kKeys[r][c];
    cv::Rect cr = g.cells[r][c];
    const float a = g.anim[r][c];
    const float f = g.flash[r][c];
    const float kf = std::max(0.75f, cr.height / 95.0f);  // 原设计格子高约 95px
    const int rr = std::max(4, cvRound(16 * kf));

    // 特殊键用不同色相：退格=琥珀，确定=绿，数字=青绿
    cv::Scalar acc = (k.kind == KeyBackspace) ? P.amber
                   : (k.kind == KeyConfirm)   ? P.green : P.accent;

    cv::Scalar fill = uitheme::mix(P.key, uitheme::mix(P.accentDim, acc, 0.20), a);
    uitheme::fillRound(img, cr, rr, fill, cv::FILLED);
    if (f > 0.01f) uitheme::blendRound(img, cr, rr, acc, 0.45 * f);

    cv::Scalar edge = uitheme::mix(P.keyEdge, acc, 0.25 + 0.75 * a);
    uitheme::fillRound(img, cr, rr, edge,
                       a > 0.35f ? std::max(2, cvRound(3 * kf)) : std::max(1, cvRound(2 * kf)));

    cv::Point ctr(cr.x + cr.width / 2, cr.y + cr.height / 2);
    if (k.kind == KeyDigit) {
        const double numScale = 1.45 * kf;
        const int numThick = std::max(2, cvRound(3 * kf));
        int base = 0;
        cv::Size ts = cv::getTextSize(k.label, cv::FONT_HERSHEY_DUPLEX, numScale,
                                      numThick, &base);
        uitheme::text(img, k.label, cv::Point(ctr.x, ctr.y + ts.height / 2), numScale,
                      uitheme::mix(P.text, acc, 0.55 * a), numThick, 1);
    } else {
        const int iconScale = std::max(8, cvRound(13 * kf));
        const int iconThick = std::max(2, cvRound(3 * kf));
        const int labelPx = std::max(12, cvRound(14 * kf));
        const int labelBaseY = cr.y + cr.height - std::max(8, cvRound(16 * kf));
        if (k.kind == KeyBackspace) {
            cv::Point tip(ctr.x - iconScale, ctr.y - cvRound(iconScale * 0.62));
            cv::Point tail(ctr.x + iconScale, ctr.y - cvRound(iconScale * 0.62));
            cv::line(img, tail, tip, acc, iconThick, cv::LINE_AA);
            cv::line(img, cv::Point(tip.x + cvRound(iconScale * 0.62), tip.y - cvRound(iconScale * 0.62)),
                     tip, acc, iconThick, cv::LINE_AA);
            cv::line(img, cv::Point(tip.x + cvRound(iconScale * 0.62), tip.y + cvRound(iconScale * 0.62)),
                     tip, acc, iconThick, cv::LINE_AA);
            uitheme::textCN(img, "退格", cv::Point(ctr.x, labelBaseY), labelPx,
                            uitheme::mix(P.textDim, acc, a), 1);
        } else {
            const int checkThick = std::max(2, cvRound(5 * kf));
            cv::line(img, cv::Point(ctr.x - iconScale, ctr.y - cvRound(iconScale * 0.54)),
                     cv::Point(ctr.x - cvRound(iconScale * 0.31), ctr.y + cvRound(iconScale * 0.15)),
                     acc, checkThick, cv::LINE_AA);
            cv::line(img, cv::Point(ctr.x - cvRound(iconScale * 0.31), ctr.y + cvRound(iconScale * 0.15)),
                     cv::Point(ctr.x + cvRound(iconScale * 1.08), ctr.y - cvRound(iconScale * 1.46)),
                     acc, checkThick, cv::LINE_AA);
            uitheme::textCN(img, "确定", cv::Point(ctr.x, labelBaseY), labelPx,
                            uitheme::mix(P.textDim, acc, a), 1);
        }
    }

    // 凝视进度条（键内底部）
    if (g.progress[r][c] > 0.f) {
        float p = std::min(1.f, g.progress[r][c] / g.dwellMs);
        const int margin = std::max(8, cvRound(16 * kf));
        const int bh = std::max(4, cvRound(6 * kf));
        const int by = cr.y + cr.height - std::max(6, cvRound(12 * kf));
        int bw = (int)((cr.width - 2 * margin) * p);
        if (bw > bh)
            uitheme::fillRound(img, cv::Rect(cr.x + margin, by, bw, bh),
                               std::max(2, bh / 2), acc, cv::FILLED);
    }
}

// 画整个键盘；返回本帧是否"选中"了某个键（hitR/hitC）
static bool drawKeypad(cv::Mat& img, GridUI& g, int curR, int curC, bool aiming,
                       float dtMs, int& hitR, int& hitC)
{
    bool picked = false;
    for (int r = 0; r < kGridRows; r++) {
        for (int c = 0; c < kGridCols; c++) {
            bool hot = aiming && r == curR && c == curC;
            g.anim[r][c] += ((hot ? 1.f : 0.f) - g.anim[r][c]) * 0.22f;
            g.flash[r][c] *= 0.90f;

            if (hot) {
                g.progress[r][c] += dtMs;
                if (g.progress[r][c] >= g.dwellMs) {
                    picked = true;
                    hitR = r;
                    hitC = c;
                    g.flash[r][c] = 1.f;
                    for (int i = 0; i < kGridRows; i++)
                        for (int j = 0; j < kGridCols; j++) g.progress[i][j] = 0.f;
                }
            } else {
                g.progress[r][c] = 0.f;
            }
            drawKey(img, g, r, c);
        }
    }
    return picked;
}

// 视线光标：平时跟着视线走，锁到某个键上时吸附到键中心，外圈是凝视进度环
static void drawGazeCursor(cv::Mat& img, const cv::Point2f& pos)
{
    const uitheme::Palette& P = uitheme::palette();
    cv::Point p(cvRound(pos.x), cvRound(pos.y));
    const float s = g_ui;
    uitheme::glow(img, p, cvRound(32 * s), P.accent, 0.45);
    cv::circle(img, p, std::max(6, cvRound(14 * s)), P.accent, 1, cv::LINE_AA);
    cv::circle(img, p, std::max(2, cvRound(4 * s)), P.accent, cv::FILLED, cv::LINE_AA);
}

// 已锁定到某个键：不要遮住键上的数字，只在键外围画一圈流光环
static void drawLockHalo(cv::Mat& img, const cv::Rect& cell)
{
    const uitheme::Palette& P = uitheme::palette();
    const int m = std::max(2, cvRound(5 * g_ui));
    cv::Rect h(cell.x - m, cell.y - m, cell.width + 2 * m, cell.height + 2 * m);
    uitheme::fillRound(img, h, std::max(8, cvRound(21 * g_ui)), P.accent,
                       std::max(2, cvRound(2 * g_ui)));
}

// PIN 面板：4 个数字框 + 状态/提示（以 204 设计高度等比缩放）
static void drawPinPanel(cv::Mat& img, const cv::Rect& r, const PasswordGate& gate,
                         bool passwordMode, const std::string& toast)
{
    const uitheme::Palette& P = uitheme::palette();
    const float ps = std::max(0.5f, r.height / 204.0f);
    uitheme::textCN(img, passwordMode ? "密码" : "视线演示",
                    cv::Point(r.x + cvRound(24 * ps), r.y + cvRound(36 * ps)),
                    std::max(12, cvRound(16 * ps)), P.textDim);

    const int bw = std::max(24, cvRound(78 * ps));
    const int bh = std::max(24, cvRound(80 * ps));
    const int gap = std::max(4, cvRound(12 * ps));
    const int total = PasswordGate::kLen * bw + (PasswordGate::kLen - 1) * gap;
    int x0 = r.x + (r.width - total) / 2;
    int y0 = r.y + cvRound(50 * ps);
    const std::string& e = gate.entered();
    const int rad = std::max(4, cvRound(14 * ps));

    for (int i = 0; i < PasswordGate::kLen; i++) {
        cv::Rect b(x0 + i * (bw + gap), y0, bw, bh);
        bool filled = i < (int)e.size();
        uitheme::fillRound(img, b, rad, filled ? P.accentDim : cv::Scalar(66, 50, 42), cv::FILLED);
        uitheme::fillRound(img, b, rad, filled ? P.accent : P.keyEdge,
                           filled ? std::max(2, cvRound(2 * ps)) : 1);
        if (filled) {
            const double fs = 1.30 * ps;
            const int th = std::max(2, cvRound(2 * ps));
            int base = 0;
            cv::Size ts = cv::getTextSize(std::string(1, e[i]), cv::FONT_HERSHEY_DUPLEX,
                                          fs, th, &base);
            uitheme::text(img, std::string(1, e[i]),
                          cv::Point(b.x + b.width / 2, b.y + bh / 2 + ts.height / 2),
                          fs, P.text, th, 1);
        } else {
            cv::circle(img, cv::Point(b.x + b.width / 2, b.y + bh / 2),
                       std::max(2, cvRound(5 * ps)), P.textDim, cv::FILLED, cv::LINE_AA);
        }
    }

    int sy = y0 + bh + cvRound(50 * ps);
    int cx = r.x + r.width / 2;
    if (gate.state() == 1)
        uitheme::textCN(img, "密码正确，解锁成功", cv::Point(cx, sy),
                        std::max(15, cvRound(21 * ps)), P.green, 1);
    else if (gate.state() == 2)
        uitheme::textCN(img, "密码错误", cv::Point(cx, sy),
                        std::max(15, cvRound(21 * ps)), P.red, 1);
    else if (!toast.empty())
        uitheme::textCN(img, toast, cv::Point(cx, sy),
                        std::max(12, cvRound(16 * ps)), P.accent, 1);
    else
        uitheme::textCN(img, passwordMode ? "盯住按键约 0.7 秒即可输入" : "盯住任意按键试试",
                        cv::Point(cx, sy), std::max(11, cvRound(14 * ps)), P.textDim, 1);

    if (gate.state() != 0)
        uitheme::textCN(img, "再盯一次「确定」清空重输", cv::Point(cx, sy + cvRound(20 * ps)),
                        std::max(10, cvRound(12 * ps)), P.textDim, 1);
}

// 摄像头预览（圆角贴图，cover 裁剪不拉伸变形）
static void drawCameraPip(cv::Mat& img, const cv::Mat& frame, const cv::Rect& panel,
                          bool debug, const std::string& d1, const std::string& d2,
                          const std::string& d3)
{
    const uitheme::Palette& P = uitheme::palette();
    const float cs = std::max(0.5f, panel.height / 232.0f);
    cv::Rect vp(panel.x + cvRound(10 * cs), panel.y + cvRound(34 * cs),
                panel.width - cvRound(20 * cs), panel.height - cvRound(44 * cs));
    if (frame.empty() || vp.width < 8 || vp.height < 8) return;

    uitheme::text(img, "CAMERA", cv::Point(panel.x + cvRound(22 * cs), panel.y + cvRound(28 * cs)),
                  0.46 * cs, P.textDim, 1);
    uitheme::textCN(img, "绿=眼  橙=头  品红=融合（从两眼中点出发）",
                    cv::Point(panel.x + panel.width - cvRound(14 * cs), panel.y + cvRound(28 * cs)),
                    std::max(9, cvRound(11 * cs)), P.textDim, 2);

    double s = std::max((double)vp.width / frame.cols, (double)vp.height / frame.rows);
    cv::Mat sc;
    cv::resize(frame, sc, cv::Size(), s, s, cv::INTER_LINEAR);
    int ox = std::max(0, (sc.cols - vp.width) / 2);
    int oy = std::max(0, (sc.rows - vp.height) / 2);
    cv::Rect src(ox, oy, std::min(vp.width, sc.cols - ox), std::min(vp.height, sc.rows - oy));

    cv::Mat mask = cv::Mat::zeros(vp.size(), CV_8U);
    uitheme::fillRound(mask, cv::Rect(0, 0, vp.width, vp.height),
                       std::max(6, cvRound(14 * cs)), cv::Scalar(255), cv::FILLED);
    sc(src).copyTo(img(cv::Rect(vp.x, vp.y, src.width, src.height)),
                   mask(cv::Rect(0, 0, src.width, src.height)));
    uitheme::fillRound(img, vp, std::max(6, cvRound(14 * cs)), P.panelEdge, 1);

    if (debug) {
        const int dh = cvRound(74 * cs);
        cv::Rect db(vp.x + 2, vp.y + vp.height - dh - 2, vp.width - 4, dh);
        uitheme::blendRound(img, db, std::max(4, cvRound(10 * cs)), cv::Scalar(0, 0, 0), 0.55);
        const double fs = 0.36 * cs;
        const int baseY = db.y + cvRound(24 * cs);
        const int step = cvRound(22 * cs);
        uitheme::text(img, d1, cv::Point(db.x + cvRound(12 * cs), baseY), fs,
                      cv::Scalar(0, 230, 230), 1);
        uitheme::text(img, d2, cv::Point(db.x + cvRound(12 * cs), baseY + step), fs,
                      cv::Scalar(0, 230, 230), 1);
        uitheme::text(img, d3, cv::Point(db.x + cvRound(12 * cs), baseY + 2 * step), fs,
                      cv::Scalar(0, 230, 230), 1);
    }
}

// ================= 界面按钮（鼠标可点，不用背快捷键） =================
enum Action {
    ACT_NONE = 0,
    ACT_QUIT, ACT_CALIB, ACT_CLEARCAL, ACT_CENTER, ACT_RESET,
    ACT_MODE, ACT_CTRL, ACT_VOICE, ACT_DEBUG, ACT_POSE,
    ACT_HEAD_DN, ACT_HEAD_UP, ACT_TURN_DN, ACT_TURN_UP,
};

struct UiButton {
    cv::Rect r;
    std::string label;
    int  action = ACT_NONE;
    bool toggle = false;     // 开关型：off 时用暗色（VOICE/DEBUG 这种）
    bool on = false;
    std::string hint;        // 右下角快捷键小字
};

// 控制面板要显示的状态
struct PanelState {
    bool calibrating = false;
    bool passwordMode = false;
    bool voiceOn = false;
    bool debugOn = false;
    bool poseOn = true;
    float headGain = 1.0f;
    float turnW = 0.3f;
    const char* ctrl = "融合";
    const char* calib = "自动";
};

static std::vector<UiButton> g_btns;       // 每帧重填，鼠标回调做命中测试
static int      g_pendingAction = ACT_NONE;
static cv::Point g_mouse{-1, -1};          // 窗口坐标（显示尺寸）
static double    g_viewScale = 1.0;        // 显示尺寸 / canvas 尺寸

static void onMouse(int event, int x, int y, int, void*)
{
    static const bool trace = (getenv("EYEGAZE_MOUSE_TRACE") != nullptr);
    if (trace)
        std::cout << "[MOUSE] ev=" << event << " at " << x << "," << y
                  << " scale=" << g_viewScale << "\n" << std::flush;
    g_mouse = cv::Point(x, y);
    if (event != cv::EVENT_LBUTTONDOWN) return;
    double s = std::max(0.05, g_viewScale);
    cv::Point p((int)(x / s), (int)(y / s));
    for (size_t i = 0; i < g_btns.size(); ++i) {
        if (g_btns[i].r.contains(p)) {
            g_pendingAction = g_btns[i].action;
            return;
        }
    }
}

static void drawButton(cv::Mat& img, const UiButton& b, bool hover)
{
    const uitheme::Palette& P = uitheme::palette();
    cv::Scalar acc = (b.toggle && !b.on) ? P.textDim : P.accent;
    cv::Scalar fill = hover ? uitheme::mix(P.key, acc, 0.22) : P.key;
    const float s = g_ui;
    uitheme::fillRound(img, b.r, std::max(4, cvRound(10 * s)), fill, cv::FILLED);
    uitheme::fillRound(img, b.r, std::max(4, cvRound(10 * s)),
                       uitheme::mix(P.keyEdge, acc, hover ? 0.95 : 0.45),
                       hover ? std::max(2, cvRound(2 * s)) : 1);
    cv::Scalar tcol = (b.toggle && !b.on) ? P.textDim : P.text;
    int cx = b.r.x + b.r.width / 2;
    int cy = b.r.y + b.r.height / 2;
    if (b.label == "-" || b.label == "+") {
        const double fs = 0.52 * s;
        const int th = std::max(2, cvRound(2 * s));
        int base = 0;
        cv::Size ts = cv::getTextSize(b.label, cv::FONT_HERSHEY_DUPLEX, fs, th, &base);
        uitheme::text(img, b.label, cv::Point(cx, cy + ts.height / 2), fs, tcol, th, 1);
    } else {
        uitheme::textCN(img, b.label, cv::Point(cx, cy + cvRound(5 * s)),
                        std::max(11, cvRound(14 * s)), tcol, 1);
    }
    if (!b.hint.empty())
        uitheme::text(img, b.hint,
                      cv::Point(b.r.x + b.r.width - cvRound(7 * s), b.r.y + b.r.height - cvRound(5 * s)),
                      0.30 * s, P.textDim, 1, 2);
}

// 控制面板：三行按钮（常用动作 + 头部参考强度步进）
static void drawControlPanel(cv::Mat& img, const cv::Rect& pn, const PanelState& st,
                            const cv::Point& mouse)
{
    const uitheme::Palette& P = uitheme::palette();
    const float s = g_ui;
    // 面板底是静态的、铺在深色背景上，直接用键盘色实心填充；不再每帧做浮点半透明混合。
    uitheme::fillRound(img, pn, std::max(8, cvRound(22 * s)), P.panel, cv::FILLED);
    uitheme::fillRound(img, pn, std::max(8, cvRound(22 * s)), P.panelEdge, 1);

    g_btns.clear();
    const int padX = cvRound(14 * s), gap = cvRound(8 * s), bh = cvRound(38 * s);
    const int bw = (pn.width - 2 * padX - 3 * gap) / 4;
    const int y1 = pn.y + cvRound(14 * s);
    const int y2 = y1 + bh + cvRound(10 * s);
    const int y3 = y2 + bh + cvRound(14 * s);

    auto push = [&](const cv::Rect& r, const std::string& label, int act,
                    bool tog, bool on, const std::string& hint) {
        UiButton b;
        b.r = r; b.label = label; b.action = act;
        b.toggle = tog; b.on = on; b.hint = hint;
        g_btns.push_back(b);
    };
    auto cell = [&](int col, int y) {
        return cv::Rect(pn.x + padX + col * (bw + gap), y, bw, bh);
    };

    push(cell(0, y1), st.calibrating ? "取消" : "标定",
         ACT_CALIB, st.calibrating, st.calibrating, st.calibrating ? "ESC" : "K");
    push(cell(1, y1), "清标定", ACT_CLEARCAL, false, false, "X");
    push(cell(2, y1), "取零位", ACT_CENTER,   false, false, "C");
    push(cell(3, y1), "重置", ACT_RESET,  false, false, "R");

    push(cell(0, y2), st.passwordMode ? "密码" : "视线",
         ACT_MODE, false, false, "M");
    push(cell(1, y2), st.ctrl, ACT_CTRL, false, false, "H");
    push(cell(2, y2), std::string("语音") + (st.voiceOn ? "开" : "关"),
         ACT_VOICE, true, st.voiceOn, "V");
    push(cell(3, y2), std::string("调试") + (st.debugOn ? "开" : "关"),
         ACT_DEBUG, true, st.debugOn, "D");

    // 第三行：头部参考强度 / 转头占比——“眼睛不够准就把头调大”
    {
        const int hh = cvRound(32 * s);
        char v1[32], v2[32];
        snprintf(v1, sizeof(v1), "x%.2f", st.headGain);
        snprintf(v2, sizeof(v2), "%.2f", st.turnW);
        auto stepper = [&](int x, const char* name, const char* val, int actDn, int actUp) {
            uitheme::textCN(img, name, cv::Point(x, y3 + cvRound(22 * s)),
                            std::max(11, cvRound(15 * s)), P.textDim);
            uitheme::text(img, val, cv::Point(x + cvRound(46 * s), y3 + cvRound(21 * s)),
                          0.44 * s, P.accent, 1);
            push(cv::Rect(x + cvRound(112 * s), y3, hh, hh), "-", actDn, false, false, "");
            push(cv::Rect(x + cvRound(112 * s) + hh + cvRound(6 * s), y3, hh, hh), "+",
                 actUp, false, false, "");
        };
        stepper(pn.x + padX, "头部", v1, ACT_HEAD_DN, ACT_HEAD_UP);
        stepper(pn.x + pn.width / 2 + cvRound(4 * s), "转头", v2, ACT_TURN_DN, ACT_TURN_UP);
        uitheme::textCN(img, "头部增益 / 转头占比",
                        cv::Point(pn.x + pn.width - padX, pn.y + pn.height - cvRound(5 * s)),
                        std::max(9, cvRound(11 * s)), P.textDim, 2);
    }

    for (size_t i = 0; i < g_btns.size(); ++i)
        drawButton(img, g_btns[i], g_btns[i].r.contains(mouse));
}

// 控制模式显示名 / 循环切换
static const char* ctrlName(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:  return "EYE ONLY";
    case ControlMode::HeadOnly: return "HEAD ONLY";
    default:                    return "FUSED";
    }
}
// 中文名（界面上用这个）
static const char* ctrlNameCN(ControlMode m)
{
    switch (m) {
    case ControlMode::EyeOnly:  return "纯眼";
    case ControlMode::HeadOnly: return "纯头";
    default:                    return "融合";
    }
}
static ControlMode nextCtrl(ControlMode m)
{
    return (ControlMode)(((int)m + 1) % 3);
}

// 在摄像头上画检测框、视线十字，以及头/眼/融合三个方向向量
// （向量从脸框中心出发：绿=眼睛，橙=头部，品红=融合结果）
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
                       "  pupil=" + std::to_string(pupils),
                cv::Point(10, 58), cv::FONT_HERSHEY_SIMPLEX, 0.6,
                pupils >= 2 ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 165, 255), 2);

    // 头 / 眼 / 融合 三个方向向量：从"两眼中点"出发（视线的物理起点就在这里，
    // 从脸框中心出发会让人以为线没对准眼睛）。没检到眼睛时退到脸框上方 12% 处。
    cv::Point org(tr.faceBox.x + tr.faceBox.width / 2,
                  tr.faceBox.y + tr.faceBox.height / 2);
    if (!tr.eyes.empty()) {
        cv::Point2f mid(0.f, 0.f);
        for (size_t i = 0; i < tr.eyes.size(); ++i)
            mid += cv::Point2f((float)tr.eyes[i].box.x + tr.eyes[i].box.width * 0.5f,
                               (float)tr.eyes[i].box.y + tr.eyes[i].box.height * 0.5f);
        mid *= 1.f / (float)tr.eyes.size();
        org = cv::Point(cvRound(mid.x), cvRound(mid.y));
    } else {
        org.y = tr.faceBox.y + tr.faceBox.height * 38 / 100;
    }
    cv::circle(frame, org, 5, cv::Scalar(200, 200, 200), 1, cv::LINE_AA);
    auto arrow = [&](const cv::Point2f& g, const cv::Scalar& c, int thick) {
        cv::Point tip = org + cv::Point((int)(g.x * 0.55f * tr.faceBox.width),
                                        (int)(g.y * 0.75f * tr.faceBox.height));
        cv::line(frame, org, tip, c, thick, cv::LINE_AA);
        cv::circle(frame, tip, 4, c, cv::FILLED);
    };
    // 标定后的坐标里键5中心是 (0,-0.25)；画方向箭头时减去它，使"正前方"仍指向画面中心方向。
    const cv::Point2f keyOff = tr.keyCoords
        ? cv::Point2f(GazeTracker::kKeyCenterX, GazeTracker::kKeyCenterY)
        : cv::Point2f(0.f, 0.f);
    const cv::Point2f eG = tr.gazeEye - keyOff;
    const cv::Point2f hG = tr.gazeHead - keyOff;
    const cv::Point2f cG = tr.gaze - keyOff;
    arrow(eG, cv::Scalar(0, 255, 0), 2);     // 绿：眼睛
    arrow(hG, cv::Scalar(0, 165, 255), 2);   // 橙：头部
    arrow(cG, cv::Scalar(255, 0, 255), 1);   // 品红：融合

    // 用一个小十字显示当前控制量（画在画面中心附近）
    cv::Point center(frame.cols / 2, frame.rows / 2);
    cv::Point tip = center + cv::Point((int)(cG.x * 80), (int)(cG.y * 80));
    cv::line(frame, center, tip, cv::Scalar(0, 255, 0), 2);
    cv::circle(frame, tip, 6, cv::Scalar(0, 255, 0), 2);
}

// 标定状态简称（界面上用中文）
static const char* calibStateNameCN(const GazeTracker& t)
{
    if (t.hasEyeCalibration() && t.hasHeadCalibration()) return "已标定";
    if (t.hasEyeCalibration()) return "仅眼标定";
    if (t.hasHeadCalibration()) return "仅头标定";
    return "自动";
}

// 标定覆盖层：全场压暗 + 目标键聚光 + 注视圆点 + 采集进度环
static void drawCalibration(cv::Mat& canvas, const GridUI& grid, const GazeTracker& t)
{
    const uitheme::Palette& P = uitheme::palette();
    int r = 1, c = 1;
    t.calibTargetCell(r, c);
    r = std::max(0, std::min(kGridRows - 1, r));
    c = std::max(0, std::min(kGridCols - 1, c));
    cv::Rect cr = grid.cells[r][c];
    cv::Point center(cr.x + cr.width / 2, cr.y + cr.height / 2);

    // ① 压暗全画面，只留目标键亮着（把注意力集中到圆点上）
    canvas.convertTo(canvas, -1, 0.42, 0);

    // ② 目标键重新点亮
    const float s = g_ui;
    const int rad = std::max(8, cvRound(16 * s));
    uitheme::fillRound(canvas, cr, rad, P.accentDim, cv::FILLED);
    uitheme::fillRound(canvas, cr, rad, P.accent, std::max(2, cvRound(3 * s)));

    // ③ 注视圆点 + 采集进度环
    int radius = cvRound((14 + (t.calibPreparing() ? 5 : 0)) * s);
    uitheme::glow(canvas, center, radius * 4, P.accent, 0.55);
    cv::circle(canvas, center, radius, cv::Scalar(0, 255, 255), cv::FILLED, cv::LINE_AA);
    cv::circle(canvas, center, radius + cvRound(14 * s), P.accent,
               std::max(2, cvRound(2 * s)), cv::LINE_AA);
    float p = t.calibProgress();
    if (p > 0.001f)
        cv::ellipse(canvas, center, cv::Size(radius + cvRound(26 * s), radius + cvRound(26 * s)), 0.0,
                    -90.0, -90.0 + 360.0 * p, P.green, std::max(3, cvRound(5 * s)), cv::LINE_AA);

    // ④ 文字提示（底部左）
    std::string msg = std::string(t.calibHeadPhase() ? "头部标定 " : "眼动标定 ")
                    + std::to_string(t.calibStep() + 1) + " / " + std::to_string(t.calibTotal());
    if (t.calibPreparing())      msg += "　准备，盯住黄点";
    else if (t.calibHeadPhase()) msg += "　用头跟着圆点走";
    else                         msg += "　头别动，只动眼";

    uitheme::textCN(canvas, msg, cv::Point(cvRound(40 * s), g_canvasH - cvRound(44 * s)),
                    std::max(14, cvRound(20 * s)), cv::Scalar(0, 255, 255));
    uitheme::textCN(canvas, "按 ESC 或点右侧「取消」可以中止标定",
                    cv::Point(cvRound(40 * s), g_canvasH - cvRound(18 * s)),
                    std::max(11, cvRound(14 * s)), P.textDim);
}

// 语音提示：每一步的注视方向；中文优先，无中文语音时说英文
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
    } else {
        switch (step) {
        case 1: voice.say(L"眼动标定完成。现在做头部标定，请用头部跟随圆点，眼睛继续看着圆点。第一点，回到中央。",
                          L"Eye calibration complete. Head calibration: follow the dot with your head. Point one, back to the center."); break;
        case 2: voice.say(L"第二点，头部向左转。", L"Point two, turn your head left."); break;
        case 3: voice.say(L"第三点，头部向右转。", L"Point three, turn your head right."); break;
        case 4: voice.say(L"第四点，头向上抬。", L"Point four, tilt your head up."); break;
        case 5: voice.say(L"第五点，头向下低。", L"Point five, tilt your head down."); break;
        default: break;
        }
    }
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
    // 注意：不要调用 SetProcessDPIAware()。高 DPI 屏上按物理分辨率(如 2880x1920)
    // 逐帧重绘 5 百万像素的大柔光/面板/文字，会把视线帧率拖到只有几帧每秒；交给
    // Windows 把窗口整体放大，界面相对尺寸/键位不变，但渲染量只有逻辑分辨率。
    int camIndex = 0;
    bool camSpecified = false;
    std::string videoPath;
    int maxFrames = 0;          // 0 = 不限制；便于离线视频快速验证
    bool autoCalib = false;     // --calibrate：启动即进入引导式标定
    bool loopVideo = false;     // --loop：循环播放视频，便于无摄像头验证标定
    bool startPassword = false; // --password：启动即进入密码模式（演示/测试用）
    bool hideConsole = false;   // --hide-console：由启动脚本使用时隐藏控制台窗口
    bool headless = false;      // --headless：离线性能测试（不创建窗口）
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc)      { camIndex = std::atoi(argv[++i]); camSpecified = true; }
        else if (a == "--video" && i + 1 < argc)  { videoPath = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { maxFrames = std::atoi(argv[++i]); }
        else if (a == "--calibrate")              { autoCalib = true; }
        else if (a == "--loop")                   { loopVideo = true; }
        else if (a == "--password")               { startPassword = true; }
        else if (a == "--hide-console")           { hideConsole = true; }
        else if (a == "--headless")               { headless = true; }
    }
#ifdef _WIN32
    if (hideConsole) {
        if (HWND cw = GetConsoleWindow()) ShowWindow(cw, SW_HIDE);
    }
#endif

    GazeTracker tracker;
    std::string cascadeDir = findCascadeDir();
    if (cascadeDir.empty() || !tracker.load(cascadeDir)) {
        std::cerr << "[ERROR] cannot load haarcascades. Put xml files under data/haarcascades\n";
        return 1;
    }
    std::cout << "[INFO] cascades loaded from: " << cascadeDir << "\n";

    // 引导式标定：优先加载已有标定文件，没有则使用自动量程
    std::string calibPath = "data/calibration.yml";
    bool calibLoaded = false;
    const char* calibCandidates[] = {
        "data/calibration.yml",
        "../data/calibration.yml",
        "../../data/calibration.yml",
    };
    bool calibFileSeen = false;
    for (auto p : calibCandidates) {
        std::ifstream f(p);
        if (!f.good()) continue;   // 先判断文件是否存在，避免 OpenCV 刷一堆打开失败日志
        calibFileSeen = true;
        if (tracker.loadCalibration(p)) { calibPath = p; calibLoaded = true; break; }
    }
    if (calibLoaded) {
        const CalibData& cd = tracker.calibration();
        std::cout << "[CALIB] loaded " << calibPath
                  << " (eye=" << (cd.eyeValid ? "on" : "off")
                  << ", head=" << (cd.headValid ? "on" : "off") << ")\n";
    } else if (calibFileSeen) {
        std::cout << "[CALIB] calibration.yml is an old/invalid format (need ver 3); "
                     "using auto-range. Press K to recalibrate.\n";
    } else {
        std::cout << "[CALIB] no calibration.yml yet; using auto-range. Press K to calibrate.\n";
    }

    // 头部参考强度（界面上 +/- 按钮可调）落盘，下次启动沿用
    const char* tuningCandidates[] = { "data/tuning.yml", "../data/tuning.yml", "../../data/tuning.yml" };
    std::string tuningPath = "data/tuning.yml";
    for (auto p : tuningCandidates) {
        std::ifstream f(p);
        if (!f.good()) continue;          // 先判存在，避免 OpenCV 刷一堆打开失败日志
        cv::FileStorage fs(p, cv::FileStorage::READ);
        if (!fs.isOpened()) continue;
        float g = tracker.headGain(), w = tracker.turnWeight();
        if (fs["headGain"].isReal())  fs["headGain"]  >> g;
        if (fs["turnShare"].isReal()) fs["turnShare"] >> w;
        tracker.setHeadGain(g);
        tracker.setTurnWeight(w);
        tuningPath = p;
        std::cout << "[TUNE] loaded " << tuningPath
                  << " headGain=x" << tracker.headGain()
                  << " turn=" << tracker.turnWeight() << "\n";
        break;
    }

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

    // 画布用屏幕物理分辨率创建；界面以 768 高为基准等比放大，全屏显示
#ifdef _WIN32
    g_canvasW = GetSystemMetrics(SM_CXSCREEN);
    g_canvasH = GetSystemMetrics(SM_CYSCREEN);
#endif
    if (g_canvasW < 640 || g_canvasH < 480) { g_canvasW = 1024; g_canvasH = 768; }
    g_ui = (float)g_canvasH / 768.0f;
    std::cout << "[UI] fullscreen canvas " << g_canvasW << "x" << g_canvasH
              << " uiScale=" << g_ui << "\n";

    const std::string winMain = "EyeGazePassword";
    if (!headless) {
        cv::namedWindow(winMain, cv::WINDOW_NORMAL);
        cv::setMouseCallback(winMain, onMouse, nullptr);   // 界面按钮的鼠标点击
#ifdef _WIN32
        installMenu(winMain);   // 先挂菜单（保留窗口过程子类化），随后由无边框全屏隐藏菜单栏
        enterBorderlessFullscreen(winMain, g_canvasW, g_canvasH);
#endif
    }

    // 语音指导：延迟到首帧检测完成后再初始化，避免影响 OpenCV 并行后端
    VoiceGuide voice;
    bool voiceInited = false;

    if (autoCalib) {
        tracker.startCalibration();
        std::cout << "[CALIB] auto-start via --calibrate\n";
    }

    GridUI grid;
    PasswordGate gate;
    bool passwordMode = startPassword;
    bool debug = !calibLoaded;   // 没标定时默认显示调试信息（正在调参），有标定则干净界面
    int calibCooldown = 0;   // 标定结束后短暂禁止选键，避免残留视线误选
    int calibToast = 0;      // “标定完成”提示持续时间（帧）

    // 顶部提示条（PIN 面板里显示）
    std::string toastText;
    int toastFrames = 0;
    auto toast = [&](const std::string& s, int frames = 50) {
        toastText = s;
        toastFrames = frames;
    };

    // 眼控和键盘共用同一个入口：数字 / 退格 / 确定
    auto pressKey = [&](const GazeKey& k) {
        if (k.kind == KeyDigit) {
            if (passwordMode) {
                if ((int)gate.entered().size() >= PasswordGate::kLen && gate.state() == 0) {
                    toast("已满 4 位，请盯「确定」", 60);
                    std::cout << "[KEY] ignored (" << gate.entered() << " full, press OK)\n" << std::flush;
                    return;
                }
                gate.inputDigit(k.digit);
                toast(std::string("输入 ") + k.label);
                std::cout << "[KEY] " << k.label << "  pin=" << gate.entered() << "\n" << std::flush;
            } else {
                toast(std::string("看到 ") + k.label);
                std::cout << "[GAZE] looking at " << k.label << "\n" << std::flush;
            }
            return;
        }
        if (k.kind == KeyBackspace) {
            gate.backspace();
            toast("退格");
            std::cout << "[KEY] DEL  pin=" << gate.entered() << "\n" << std::flush;
            return;
        }
        // 确定
        if (!passwordMode) { toast("请先切到密码模式"); return; }
        if (gate.state() != 0) {                 // 已经有结果：再按一次确定 = 清空重输
            gate.clear();
            toast("已清空，可重输");
            std::cout << "[GATE] cleared\n" << std::flush;
            return;
        }
        if (!gate.confirm()) {
            int need = PasswordGate::kLen - (int)gate.entered().size();
            toast("还差 " + std::to_string(need) + " 位", 60);
            std::cout << "[GATE] not full yet (" << gate.entered() << ")\n" << std::flush;
            return;
        }
        if (gate.state() == 1) {
            toast("密码正确，解锁成功", 90);
            std::cout << "[GATE] GRANTED\n" << std::flush;
            voice.say(L"密码正确，解锁成功。", L"Access granted.");
        } else {
            toast("密码错误", 90);
            std::cout << "[GATE] DENIED\n" << std::flush;
            voice.say(L"密码错误。", L"Wrong pin. Please try again.");
        }
    };

    cv::Mat frame;
    int frameNo = 0;
    while (true) {
        cap >> frame;
        if (frame.empty()) {
            if (loopVideo && !videoPath.empty()) {   // 离线验证：视频循环播放
                cap.open(videoPath);
                if (!cap.isOpened()) break;
                continue;
            }
            break;
        }
        if (maxFrames > 0 && frameNo >= maxFrames) break;
        ++frameNo;
        cv::flip(frame, frame, 1); // 镜像，符合照镜子习惯

        TrackResult tr = tracker.process(frame);

        // 首帧检测已完成（OpenCV 并行后端已初始化），此时再初始化 SAPI
        if (!voiceInited) {
            voiceInited = true;
            bool voiceOk = voice.init();
            if (voiceOk) {
                std::cout << "[VOICE] SAPI ready (" << (voice.chineseVoice() ? "Chinese" : "English fallback")
                          << "); V toggles voice\n" << std::flush;
                if (!autoCalib && voice.enabled())
                    voice.say(L"语音指导已就绪。按 K 开始标定。", L"Voice guide ready. Press K to calibrate.");
            } else {
                std::cout << "[VOICE] SAPI unavailable; voice guide disabled\n" << std::flush;
            }
        }

        // 标定完成：打印中心/量程并落盘
        if (tracker.consumeCalibFinished()) {
            const CalibData& cd = tracker.calibration();
            std::cout << "[CALIB] finished: eye "
                      << (tracker.calibLastEyeOk() ? "OK" : "failed/kept")
                      << ", head " << (tracker.calibLastHeadOk() ? "OK" : "failed/kept") << "\n";
            if (cd.eyeValid) {
                std::cout << "  eye  center=(" << cd.eyeCenter.x << ", " << cd.eyeCenter.y
                          << ") slope=(" << cd.eyeXL << ", " << cd.eyeXR << ", "
                          << cd.eyeYU << ", " << cd.eyeYD << ")\n";
            }
            if (cd.headValid) {
                std::cout << "  head center=(" << cd.headCenter.x << ", " << cd.headCenter.y
                          << ") slope=(" << cd.headXL << ", " << cd.headXR << ", "
                          << cd.headYU << ", " << cd.headYD << ")\n";
            }
            if (tracker.calibrationValid()) {
                if (tracker.saveCalibration(calibPath))
                    std::cout << "[CALIB] saved " << calibPath << "\n";
                else
                    std::cout << "[CALIB] WARNING: cannot save " << calibPath << "\n";
            } else {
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

        // 标定分步日志：方便无界面/远程调试时确认当前阶段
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
        } else {
            lastCalibStepKey = -1;
        }

        drawOverlay(frame, tr);   // 检测框/瞳孔/方向箭头画在原帧上，PIP 里能看到

        // ---------------- 画布：屏幕分辨率 + 全屏，键盘占左侧大部分空间 ----------------
        static cv::Mat canvas;
        if (canvas.empty() || canvas.cols != g_canvasW || canvas.rows != g_canvasH)
            canvas.create(g_canvasH, g_canvasW, CV_8UC3);
        const uitheme::Palette& P = uitheme::palette();
        const float s = g_ui;

        // 面板布局：左侧大键盘；右侧竖排 PIN / 摄像头 / 控制面板。
        // 屏幕越宽，多出来的横向空间全给键盘；高度方向上键盘几乎占满。
        const int topY    = cvRound(84 * s);
        const int bottomY = g_canvasH - cvRound(62 * s);   // 底部留出两行提示的空间
        const int contentH = std::max(cvRound(300 * s), bottomY - topY);
        const int leftX   = cvRound(40 * s);
        const int rightW  = cvRound(450 * s);
        const int rightX  = g_canvasW - leftX - rightW;
        const int gap     = cvRound(24 * s);
        const int leftW   = std::max(cvRound(280 * s), rightX - leftX - gap);
        cv::Rect keyPanel(leftX, topY, leftW, contentH);
        cv::Rect pinPanel(rightX, topY, rightW, cvRound(204 * s));
        cv::Rect camPanel(rightX, pinPanel.y + pinPanel.height + cvRound(12 * s),
                          rightW, cvRound(232 * s));
        const int ctrlTop = camPanel.y + camPanel.height + cvRound(12 * s);
        cv::Rect ctrlPanel(rightX, ctrlTop, rightW,
                           std::max(cvRound(150 * s), bottomY - ctrlTop));

        // 静态底图只生成一次：渐变 + 两团大柔光 + 三块面板。
        // 原实现每帧都做 1900x1900 级别的浮点柔光/半透明混合，全屏高分屏上会掉到几帧每秒；
        // 这些内容本来就不随视线变化，缓存后每帧只拷贝一次即可。
        static cv::Mat baseCanvas;
        if (baseCanvas.empty() || baseCanvas.cols != g_canvasW || baseCanvas.rows != g_canvasH) {
            baseCanvas.create(g_canvasH, g_canvasW, CV_8UC3);
            uitheme::gradient(baseCanvas, P.bgTop, P.bgBottom);
            uitheme::glow(baseCanvas, cv::Point(g_canvasW - cvRound(130 * s), cvRound(60 * s)),
                          cvRound(380 * s), P.accentDim, 0.6);
            uitheme::glow(baseCanvas, cv::Point(cvRound(70 * s), g_canvasH - cvRound(30 * s)),
                          cvRound(320 * s), cv::Scalar(96, 56, 24), 0.35);
            const cv::Rect panels[3] = { keyPanel, pinPanel, camPanel };
            const int rad = std::max(8, cvRound(22 * s));
            for (int i = 0; i < 3; ++i) {
                uitheme::blendRound(baseCanvas, panels[i], rad, P.panel, 0.90);
                uitheme::fillRound(baseCanvas, panels[i], rad, P.panelEdge, 1);
            }
        }
        baseCanvas.copyTo(canvas);

        // ---------- 顶栏：标题 + 状态芯片 ----------
        {
            const int titlePx = std::max(18, cvRound(26 * s));
            uitheme::textCN(canvas, "眼神密码",
                            cv::Point(cvRound(40 * s), cvRound(58 * s)), titlePx, P.text, 0, true);
            int tw = uitheme::textWidthCN("眼神密码", titlePx);
            uitheme::textCN(canvas, "眼控键盘演示",
                            cv::Point(cvRound(40 * s) + tw + cvRound(16 * s), cvRound(58 * s)),
                            std::max(11, cvRound(14 * s)), P.textDim);

            std::string labels[4] = {
                std::string("模式 ") + (passwordMode ? "密码" : "视线"),
                std::string("控制 ") + ctrlNameCN(tracker.controlMode()),
                std::string("标定 ") + calibStateNameCN(tracker),
                std::string("语音 ") + (voice.enabled() ? "开" : "关"),
            };
            bool ons[4] = { true, true, tracker.calibrationValid(), voice.enabled() };
            const int chipPx = std::max(11, cvRound(15 * s));
            const int chipH = std::max(22, cvRound(30 * s));
            int x = g_canvasW - cvRound(40 * s);
            for (int i = 3; i >= 0; --i) {
                int w = uitheme::chipWidthCN(labels[i], chipPx);
                x -= w;
                uitheme::chipCN(canvas, cv::Rect(x, cvRound(26 * s), w, chipH),
                                labels[i], ons[i], P.accent, chipPx);
                x -= cvRound(10 * s);
            }
        }

        layoutGrid(grid, keyPanel, cvRound(16 * s), cvRound(12 * s));

        if (calibCooldown > 0) --calibCooldown;

        int curR = -1, curC = -1;
        static int holdR = -1, holdC = -1;   // 回差：上次落到的键，离开边界要额外跨 eps
        // 标定中/冷却期不选键；没脸时不选键
        bool aiming = !tracker.isCalibrating() && calibCooldown <= 0
                   && tr.faceFound
                   && gazeToCell(tr.gaze, tr.keyCoords, holdR, holdC, curR, curC);
        if (!aiming) { holdR = holdC = -1; curR = curC = -1; }
        else { holdR = curR; holdC = curC; }
        // 简单防抖：连续 3 帧落在同一键才算数
        static int lastR = -1, lastC = -1, same = 0;
        if (aiming && curR == lastR && curC == lastC) same++;
        else { same = 0; lastR = curR; lastC = curC; }
        bool stable = aiming && same >= 3;

        // 帧间隔（毫秒）：凝视进度按时间算，换机器/掉帧都不会变成"太灵敏"
        static double lastTick = 0.0;
        double nowTick = (double)cv::getTickCount() / cv::getTickFrequency();
        float dtMs = lastTick > 0.0 ? (float)((nowTick - lastTick) * 1000.0) : 33.f;
        lastTick = nowTick;
        dtMs = std::max(1.f, std::min(200.f, dtMs));

        // ---------- 键盘 + 视线光标 ----------
        int hitR = -1, hitC = -1;
        bool picked = drawKeypad(canvas, grid, curR, curC, stable, dtMs, hitR, hitC);

        static cv::Point2f gazeDot(keyPanel.x + keyPanel.width / 2.f,
                                  keyPanel.y + keyPanel.height / 2.f);
        {
            cv::Point2f target;
            if (stable && curR >= 0) {                       // 锁到键上：吸附到键中心
                cv::Rect cr = grid.cells[curR][curC];
                target = cv::Point2f(cr.x + cr.width / 2.f, cr.y + cr.height / 2.f);
            } else {
                cv::Rect a = grid.area;
                // 标定后的键盘坐标：键中心正好在 x=±2/3, 0；y=-3/4,-1/4,+1/4,+3/4。
                // 这里让坐标 ±1 对应键盘区域边缘，画出的落点才和键位置一致。
                const float spread = tr.keyCoords ? 0.5f : 0.42f;
                const float gy = tr.keyCoords ? tr.gaze.y : tr.gaze.y * kRowScale;
                target = cv::Point2f(a.x + a.width / 2.f + tr.gaze.x * a.width * spread,
                                     a.y + a.height / 2.f + gy * a.height * spread);
            }
            gazeDot += (target - gazeDot) * 0.30f;
            if (!tracker.isCalibrating() && tr.faceFound) {
                if (stable && curR >= 0) drawLockHalo(canvas, grid.cells[curR][curC]);
                else                     drawGazeCursor(canvas, gazeDot);
            }
        }

        // ---------- 任务5：密码输入（眼控选键 -> 数字/退格/确定） ----------
        if (picked && !tracker.isCalibrating())
            pressKey(kKeys[hitR][hitC]);

        if (tr.geoRecentered) {
            toast("位置变化，已自动重取零位", 120);
            std::cout << "[GEO] camera-face geometry changed -> neutral re-taken\n";
        }

        drawPinPanel(canvas, pinPanel, gate, passwordMode,
                     toastFrames > 0 ? toastText : std::string());
        if (toastFrames > 0) --toastFrames;

        // ---------- 摄像头预览（调试信息也放这里） ----------
        std::string d1, d2, d3;
        if (debug) {
            cv::Point2f ag = tracker.autoGain();
            const CalibData& cd = tracker.calibration();
            char b1[220], b2[220], b3[220];
            snprintf(b1, sizeof(b1),
                     "eye=(%.2f,%.2f) head=(%.2f,%.2f) ctl=(%.2f,%.2f) c=(%d,%d) w=%.2f/%.2f%s",
                     tr.gazeEye.x, tr.gazeEye.y, tr.gazeHead.x, tr.gazeHead.y,
                     tr.gaze.x, tr.gaze.y, curR, curC, tr.eyeWeight, tr.headWeight,
                     stable ? " aim" : "");
            snprintf(b2, sizeof(b2),
                     "rawE=(%.2f,%.2f) rawH=(%.2f,%.2f) gain=(%.1f,%.1f) pupil=%.2f",
                     tr.rawEye.x, tr.rawEye.y, tr.rawHead.x, tr.rawHead.y,
                     ag.x, ag.y, tr.pupilConf);
            snprintf(b3, sizeof(b3),
                     "eC=(%.2f,%.2f) hC=(%.2f,%.2f) %s HG=%.2f TW=%.2f pose=%s",
                     cd.eyeCenter.x, cd.eyeCenter.y, cd.headCenter.x, cd.headCenter.y,
                     tr.keyCoords ? "KEY" : "AUTO",
                     tracker.headGain(), tracker.turnWeight(),
                     tracker.poseEnabled() ? (tr.poseFresh ? "on" : "hold") : "off");
            d1 = b1; d2 = b2; d3 = b3;
            if (frameNo % 45 == 0)
                std::cout << "[DBG] " << b1 << " | " << b2 << "\n" << std::flush;
        }
        drawCameraPip(canvas, frame, camPanel, debug, d1, d2, d3);

        // ---------- 底栏提示 ----------
        if (!tracker.isCalibrating()) {
            const int hintPx = std::max(10, cvRound(13 * s));
            uitheme::textCN(canvas,
                            "可直接点按钮；快捷键：K 标定  H 控制  C 零位  X 清标定  "
                            "V 语音  D 调试  [ ] 头部增益  - = 转头占比  ESC 退出",
                            cv::Point(cvRound(40 * s), g_canvasH - cvRound(20 * s)),
                            hintPx, P.textDim);
            if (!tracker.calibrationValid() && toastFrames <= 0) {
                uitheme::textCN(canvas,
                                calibFileSeen
                                    ? "旧版标定已失效：请按 K（或点「标定」）重新做一次 5+5 点标定，准很多"
                                    : "尚未标定（当前自动量程）：点「标定」做一次 5+5 点会准很多",
                                cv::Point(cvRound(40 * s), g_canvasH - cvRound(46 * s)),
                                hintPx, cv::Scalar(32, 176, 255));
            } else if (calibToast > 0) {
                uitheme::textCN(canvas, "标定完成（详见控制台）",
                                cv::Point(g_canvasW - cvRound(40 * s), g_canvasH - cvRound(20 * s)),
                                std::max(12, cvRound(15 * s)), P.green, 2);
                --calibToast;
            } else {
                uitheme::textCN(canvas, "演示密码 1234",
                                cv::Point(g_canvasW - cvRound(40 * s), g_canvasH - cvRound(20 * s)),
                                hintPx, P.textDim, 2);
            }
        }
        if (tracker.isCalibrating())
            drawCalibration(canvas, grid, tracker);

        // ---------- 控制面板（可点击按钮） ----------
        {
            PanelState st;
            st.calibrating  = tracker.isCalibrating();
            st.passwordMode = passwordMode;
            st.voiceOn      = voice.enabled();
            st.debugOn      = debug;
            st.poseOn       = tracker.poseEnabled();
            st.headGain     = tracker.headGain();
            st.turnW        = tracker.turnWeight();
            st.ctrl         = ctrlNameCN(tracker.controlMode());
            st.calib        = calibStateNameCN(tracker);
            cv::Point mc((int)(g_mouse.x / std::max(0.05, g_viewScale)),
                         (int)(g_mouse.y / std::max(0.05, g_viewScale)));
            drawControlPanel(canvas, ctrlPanel, st, mc);
        }

        int key = -1;
        if (!headless) {
            cv::imshow(winMain, canvas);
            {
                // 全屏显示尺寸 == canvas 尺寸；拖动/缩放窗口时仍用实际显示尺寸反算鼠标坐标
                cv::Rect wr = cv::getWindowImageRect(winMain);
                g_viewScale = (wr.width > 0) ? (double)wr.width / canvas.cols : 1.0;
                if (g_viewScale < 0.05) g_viewScale = 0.05;
            }
            key = cv::waitKey(1);   // 只等 1ms：界面/视线要低延迟，不再人为压到 30fps
        }

        auto toggleVoice = [&]() {
            voice.toggle();
            std::cout << "[VOICE] " << (voice.enabled() ? "ON" : "OFF") << "\n" << std::flush;
            if (voice.enabled())
                voice.say(L"语音指导已开启。", L"Voice guide on.");
        };

        // 动作分发：鼠标点击和快捷键走同一条路
        bool quit = false;
        auto saveTuning = [&]() {
            cv::FileStorage fs(tuningPath, cv::FileStorage::WRITE);
            if (!fs.isOpened()) return;
            fs << "headGain" << tracker.headGain();
            fs << "turnShare" << tracker.turnWeight();
        };
        auto applyAction = [&](int act) {
            if (act == ACT_NONE) return;
            if (act == ACT_QUIT) { quit = true; return; }

            // 标定中只允许：取消 / 语音 / 调试
            if (tracker.isCalibrating()) {
                if (act == ACT_CALIB) {
                    tracker.cancelCalibration();
                    std::cout << "[CALIB] cancelled\n" << std::flush;
                    voice.say(L"已取消标定。", L"Calibration cancelled.");
                } else if (act == ACT_VOICE) {
                    toggleVoice();
                } else if (act == ACT_DEBUG) {
                    debug = !debug;
                }
                return;
            }

            switch (act) {
            case ACT_CALIB:
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n" << std::flush;
                break;
            case ACT_CLEARCAL:
                tracker.clearCalibration();
                std::remove(calibPath.c_str());
                std::cout << "[CALIB] cleared; using auto-range\n" << std::flush;
                voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
                break;
            case ACT_CENTER:
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n" << std::flush;
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                break;
            case ACT_RESET:
                gate.clear();
                toast("密码已清空");
                break;
            case ACT_MODE:
                passwordMode = !passwordMode;
                gate.clear();
                break;
            case ACT_CTRL:
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n" << std::flush;
                break;
            case ACT_VOICE:
                toggleVoice();
                break;
            case ACT_DEBUG:
                debug = !debug;
                std::cout << "[UI] debug " << (debug ? "ON" : "OFF") << "\n" << std::flush;
                break;
            case ACT_POSE:
                tracker.setPoseEnabled(!tracker.poseEnabled());
                std::cout << "[HEAD] pose term " << (tracker.poseEnabled() ? "ON" : "OFF") << "\n" << std::flush;
                if (tracker.hasHeadCalibration())
                    toast("转头项已切换，重新按 K 标定后生效", 80);
                else
                    toast(tracker.poseEnabled() ? "转头项 开" : "转头项 关");
                break;
            case ACT_HEAD_DN:
            case ACT_HEAD_UP: {
                float g = tracker.headGain() + (act == ACT_HEAD_UP ? 0.1f : -0.1f);
                tracker.setHeadGain(g);
                saveTuning();
                char b[64];
                snprintf(b, sizeof(b), "[HEAD] gain x%.2f", tracker.headGain());
                std::cout << b << "\n" << std::flush;
                snprintf(b, sizeof(b), "头部增益 x%.2f", tracker.headGain());
                toast(b);
                break;
            }
            case ACT_TURN_DN:
            case ACT_TURN_UP: {
                float w = tracker.turnWeight() + (act == ACT_TURN_UP ? 0.1f : -0.1f);
                tracker.setTurnWeight(w);
                saveTuning();
                char b[64];
                snprintf(b, sizeof(b), "[HEAD] turn share %.2f", tracker.turnWeight());
                std::cout << b << "\n" << std::flush;
                if (tracker.hasHeadCalibration())
                    toast("转头占比已保存，重新按 K 标定后生效", 80);
                else {
                    snprintf(b, sizeof(b), "转头占比 %.2f", tracker.turnWeight());
                    toast(b);
                }
                break;
            }
            default: break;
            }
        };

        // 鼠标点按钮（接口在主循环里执行，和键盘同一条路）
        if (g_pendingAction != ACT_NONE) {
            applyAction(g_pendingAction);
            g_pendingAction = ACT_NONE;
        }
        if (quit) break;

        // 处理菜单命令（菜单过程只记录，真正执行放这里）
#ifdef _WIN32
        if (g_menuQuit) break;
        if (g_menuCmd == 7) { toggleVoice(); g_menuCmd = 0; }
        if (g_menuCmd == 5) {                                    // 开始引导式标定
            if (!tracker.isCalibrating()) {
                tracker.startCalibration();
                std::cout << "[CALIB] started: 5 eye points, then 5 head points\n";
            }
            g_menuCmd = 0;
        }
        if (g_menuCmd == 6) {                                    // 清除标定
            tracker.clearCalibration();
            std::remove(calibPath.c_str());
            std::cout << "[CALIB] cleared; using auto-range\n";
            voice.say(L"已清除标定，恢复自动量程。", L"Calibration cleared. Using auto range.");
            g_menuCmd = 0;
        }
        if (!tracker.isCalibrating()) {
            if (g_menuCmd == 1) { gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 2) { passwordMode = !passwordMode; gate.clear(); g_menuCmd = 0; }
            if (g_menuCmd == 3) {                                // 切换控制模式
                tracker.setControlMode(nextCtrl(tracker.controlMode()));
                std::cout << "[CTRL] " << ctrlName(tracker.controlMode()) << "\n";
                g_menuCmd = 0;
            }
            if (g_menuCmd == 4) {                                // 重取零位/中立位
                tracker.recenterCalibration();
                if (tracker.calibrationValid()) tracker.saveCalibration(calibPath);
                std::cout << "[CALIB] zero recentered\n";
                voice.say(L"已重新取零位。", L"Zero position recentered.");
                g_menuCmd = 0;
            }
        } else {
            g_menuCmd = 0;   // 标定中忽略其它菜单命令
        }
#endif

        if (tracker.isCalibrating()) {
            if (key == 27) applyAction(ACT_CALIB);                    // 标定中 ESC 只取消标定
            if (key == 'v' || key == 'V') applyAction(ACT_VOICE);      // 标定中也可静音
            if (key == 'd' || key == 'D') applyAction(ACT_DEBUG);
        } else {
            if (key == 27 || key == 'q' || key == 'Q') applyAction(ACT_QUIT);
            if (key == 'k' || key == 'K') applyAction(ACT_CALIB);
            if (key == 'x' || key == 'X') applyAction(ACT_CLEARCAL);
            if (key == 'c' || key == 'C') applyAction(ACT_CENTER);
            if (key == 'r' || key == 'R') applyAction(ACT_RESET);
            if (key == 'm' || key == 'M') applyAction(ACT_MODE);
            if (key == 'h' || key == 'H') applyAction(ACT_CTRL);
            if (key == 'v' || key == 'V') applyAction(ACT_VOICE);
            if (key == 'd' || key == 'D') applyAction(ACT_DEBUG);
            if (key == 'p' || key == 'P') applyAction(ACT_POSE);
            if (key == '[')               applyAction(ACT_HEAD_DN);   // 头部参考减弱
            if (key == ']')               applyAction(ACT_HEAD_UP);   // 头部参考加强
            if (key == '-' || key == '_') applyAction(ACT_TURN_DN);
            if (key == '=' || key == '+') applyAction(ACT_TURN_UP);
            if (quit) break;

            // 键盘路：与眼控同一入口，方便对比测试
            // 数字 0~9 直接输入、Backspace 退格、Enter 确定
            if (passwordMode && key >= '0' && key <= '9') {
                gate.inputDigit((char)key);
                toast(std::string("输入 ") + (char)key);
                std::cout << "[KEY-kbd] " << (char)key
                          << "  pin=" << gate.entered() << "\n";
            }
            if (key == 8 || key == 127) {                        // Backspace 退格
                gate.backspace();
                toast("退格");
                std::cout << "[KEY-kbd] DEL  pin=" << gate.entered() << "\n";
            }
            if (key == 13 || key == 10) {                        // Enter 确定
                if (passwordMode) {
                    if (gate.confirm()) {
                        bool ok = gate.state() == 1;
                        toast(ok ? "密码正确，解锁成功" : "密码错误", 90);
                        std::cout << "[GATE-kbd] " << (ok ? "GRANTED" : "DENIED") << "\n";
                    } else {
                        int need = PasswordGate::kLen - (int)gate.entered().size();
                        toast("还差 " + std::to_string(need) + " 位", 60);
                    }
                }
            }
        }
    }
    std::cout << "[INFO] processed " << frameNo << " frames\n";
    return 0;
}
