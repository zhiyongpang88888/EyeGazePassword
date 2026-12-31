// main.cpp —— 眼控密码系统 V2
// 在 V1 基线（固定阈值 + 明文密码）之上加入：
//   E1 引导式九点标定 + 马氏距离最近邻分类      E4 平滑/迟滞防抖 + 眨眼确认
//   E5 防肩窥乱序键盘 + SHA-256 加盐 + 错误锁定  E7 配置文件 + 会话日志 + 自测
// 运行：EyeGazePassword.exe [--camera N] [--video 文件] [--no-window] [--frames N] [--stats] [--snapshot]
#include <opencv2/opencv.hpp>
#include "GazeTracker.h"
#include "GazeSmoother.h"
#include "GazeMapper.h"
#include "Calibrator.h"
#include "BlinkDetector.h"
#include "DwellSelector.h"
#include "Keypad.h"
#include "TwoStepKeypad.h"
#include "PasswordGate.h"
#include "IniFile.h"
#include "SessionLog.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX   // 防止 windows.h 把 min/max 定义成宏，破坏 std::min/std::max（MSVC 下必需）
#endif
#include <windows.h>
#endif

static long long nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// ---------- 鼠标：点击 = 输入（与眼控走同一入口） ----------
struct MouseState { int clickedX = -1, clickedY = -1; };
static void onMouse(int event, int x, int y, int, void* userdata) {
    MouseState* m = (MouseState*)userdata;
    if (event == cv::EVENT_LBUTTONDOWN && m) { m->clickedX = x; m->clickedY = y; }
}

// ---------- 自动挑选画面不黑的摄像头 ----------
static bool openCamera(cv::VideoCapture& cap, int index, const IniFile& cfg) {
    if (index >= 0) { cap.open(index, cv::CAP_DSHOW); return cap.isOpened(); }
    for (int i = 0; i < 3; i++) {
        cv::VideoCapture c(i, cv::CAP_DSHOW);
        if (!c.isOpened()) continue;
        c.set(cv::CAP_PROP_FRAME_WIDTH, cfg.getInt("camera.width", 640));
        c.set(cv::CAP_PROP_FRAME_HEIGHT, cfg.getInt("camera.height", 480));
        cv::Mat f; double sum = 0; int n = 0;
        for (int k = 0; k < 8; k++) { c >> f; if (!f.empty()) { sum += cv::mean(f)[0]; n++; } }
        std::cout << "  camera " << i << " mean=" << (n ? sum / n : 0) << (n && sum / n > 15 ? "  <- use" : "") << "\n";
        if (n && sum / n > 15) { cap = c; return true; }
        c.release();
    }
    return false;
}

static std::string masked(const PasswordGate& g, int len) {
    std::string s;
    for (int i = 0; i < len; i++) s += (i < g.size()) ? '*' : '_';
    return s;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    int camera = -1; std::string video; bool showWindow = true; int maxFrames = -1;
    bool stats = false, snapshot = false; std::string setPin, startMode;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--camera" && i + 1 < argc) camera = std::stoi(argv[++i]);
        else if (a == "--video" && i + 1 < argc) video = argv[++i];
        else if (a == "--no-window") showWindow = false;
        else if (a == "--frames" && i + 1 < argc) maxFrames = std::stoi(argv[++i]);
        else if (a == "--stats") stats = true;
        else if (a == "--snapshot") snapshot = true;
        else if (a == "--set-pin" && i + 1 < argc) setPin = argv[++i];
        else if (a == "--mode" && i + 1 < argc) startMode = argv[++i];   // demo | password | calib（截图/演示用）
    }

    IniFile cfg("config.ini");
    if (!cfg.loaded()) std::cout << "提示：未找到 config.ini，使用默认参数\n";

    PasswordGate gate;
    gate.maxAttempts = cfg.getInt("security.max_attempts", 5);
    gate.lockMs = cfg.getInt("security.lock_ms", 30000);
    std::string err;
    if (!gate.open(cfg.get("paths.passwd", "passwd.txt"), "1234", err)) { std::cerr << "密码文件错误: " << err << "\n"; return 1; }
    if (!setPin.empty()) {   // 命令行改密码
        if (gate.changePin(setPin, err)) std::cout << "密码已修改\n";
        else std::cerr << "修改失败: " << err << "\n";
        return err.empty() ? 0 : 1;
    }

    // ---------- 打开视频源 ----------
    cv::VideoCapture cap;
    if (!video.empty()) cap.open(video);
    else {
        if (!openCamera(cap, cfg.getInt("camera.index", camera), cfg)) { std::cerr << "无法打开视频源\n"; return 1; }
        cap.set(cv::CAP_PROP_FRAME_WIDTH, cfg.getInt("camera.width", 640));
        cap.set(cv::CAP_PROP_FRAME_HEIGHT, cfg.getInt("camera.height", 480));
    }

    GazeTracker tracker;
    if (!tracker.load(cfg.get("paths.cascades", "data/haarcascades"), err, cfg.get("paths.yunet", "data/models/face_detection_yunet_2023mar.onnx"))) { std::cerr << err << "\n"; return 1; }
    GazeSmoother smoother;
    smoother.setAlpha(cfg.getDouble("gaze.smooth_alpha", 0.4));
    smoother.setHoldFrames(cfg.getInt("gaze.hold_frames", 10));

    // ---------- 视线映射器：固定阈值(V1) / 九点标定(V2) ----------
    auto fixed = std::make_unique<FixedThresholdMapper>();
    fixed->dead = cfg.getDouble("mapper.dead", 0.35);
    auto calib = std::make_unique<CalibratedMapper>();
    calib->maxDist = cfg.getDouble("mapper.max_dist", 3.5);
    bool hasCalib = calib->load(cfg.get("paths.calib", "calib.txt"));
    bool useCalib = cfg.get("mapper.mode", "calibrated") != "fixed" && hasCalib;
    if (cfg.get("mapper.mode", "calibrated") != "fixed" && !hasCalib)
        std::cout << "提示：尚未标定，暂用固定阈值映射。按 C 进行九点标定。\n";

    DwellSelector selector;
    selector.dwellMs = cfg.getInt("dwell.ms", 1000);
    selector.stableFrames = cfg.getInt("dwell.stable_frames", 3);
    selector.confirmMode = cfg.getInt("dwell.confirm_mode", 0);
    selector.blinkWindowMs = cfg.getInt("dwell.blink_window_ms", 2500);
    BlinkDetector blink;
    Calibrator calibrator;
    Keypad keypad;
    keypad.ratio = cfg.getDouble("keypad.ratio", 0.70);
    bool scramble = cfg.getBool("keypad.scramble", true);
    std::mt19937 rng((unsigned)nowMs());

    // ---------- 两步选择键盘（先选行、再选列）+ 时间投票 ----------
    BandMapper bandMapper;
    bandMapper.minMargin = cfg.getDouble("twostep.min_margin", 0.35);
    bandMapper.maxDist = cfg.getDouble("twostep.max_dist", 4.0);
    bandMapper.fixedHeadWeight = cfg.getDouble("twostep.head_weight", -1.0);   // -1=标定时自动学权重
    const std::string bandCalibPath = cfg.get("paths.bandcalib", "bandcalib.txt");
    bool hasBands = bandMapper.load(bandCalibPath);
    bool bandsDerived = false;
    if (!hasBands && hasCalib) { bandMapper.deriveFrom(*calib); hasBands = bandMapper.ready(); bandsDerived = hasBands; }
    BandCalibrator bandCal;
    bandCal.leadMs = cfg.getInt("twostep.lead_ms", 700);
    bandCal.collectMs = cfg.getInt("twostep.collect_ms", 1000);
    VoteFilter vote;
    vote.window = cfg.getInt("twostep.vote_frames", 9);
    vote.minRatio = cfg.getDouble("twostep.vote_ratio", 0.6);
    TwoStepKeypad two;
    DwellSelector selector2;                 // 两步模式专用（3 个目标）
    selector2.dwellMs = cfg.getInt("twostep.dwell_ms", 900);
    selector2.stableFrames = cfg.getInt("dwell.stable_frames", 3);
    selector2.confirmMode = cfg.getInt("dwell.confirm_mode", 0);
    selector2.blinkWindowMs = cfg.getInt("dwell.blink_window_ms", 2500);
    bool twoStep = cfg.getBool("twostep.enabled", true) && hasBands;
    int step = TwoStepKeypad::ROW, rowSel = -1, flashBand = -1;
    long long stepStart = 0, flashBandUntil = 0;
    const int stepTimeoutMs = cfg.getInt("twostep.step_timeout_ms", 6000);
    if (cfg.getBool("twostep.enabled", true) && !hasBands)
        std::cout << "提示：两步选择键盘缺少标定数据，暂用九宫格。按 V 进行条带标定。\n";

    SessionLog log;
    std::string logPath;
    const long long tStart = nowMs();
    log.open(cfg.get("paths.logs", "logs"), tStart, logPath);

    enum Mode { DEMO, PASSWORD, CALIBRATE, BANDCAL } mode = DEMO;
    if (startMode == "password") { mode = PASSWORD; if (scramble) keypad.scramble(rng); }
    if (startMode == "calib") { mode = CALIBRATE; calibrator.start(0); }
    if (startMode == "twostep") { mode = PASSWORD; twoStep = true; step = TwoStepKeypad::ROW; if (scramble) keypad.scramble(rng); }
    if (startMode == "twostep2") { mode = PASSWORD; twoStep = true; step = TwoStepKeypad::COL; rowSel = 1; stepStart = nowMs(); if (scramble) keypad.scramble(rng); }
    int frames = 0, nFace = 0, nEyes2 = 0, nPupil2 = 0, nGaze = 0, nHeld = 0;
    int flashCell = -1, wrongCount = 0, grantedCount = 0, blinkCount = 0; long long flashUntil = 0;
    long long statusUntil = 0, attemptStart = tStart, lastDigit = tStart;
    std::string status, statusKind = "info";
    MouseState mouse;
    double fps = 0;
    float hxS = 0; bool hxHas = false;      // 头动特征的指数平滑值（与视线平滑同风格）

    std::cout << "人脸检测器: " << tracker.detectorName() << "   日志: " << logPath << "\n"
              << "按键：M 切换模式  R 重置  C 标定  V 条带标定(两步键盘)  T 两步/九宫格  W 窗口铺满/原始  P 改密码  B 眨眼确认开/关  S 乱序开/关  "
                 "F 切换映射器  Q/ESC 退出  密码模式下可用键盘 1~9 或鼠标点击对照输入\n"
              << "输入方式: " << (twoStep ? (bandsDerived ? "两步选择（由九点标定推导）" : "两步选择（条带标定）") : "九宫格直接选择") << "\n";

    // ---------- 窗口：默认按屏幕大小放大显示（目标越大，眼睛转动角度越大，信号越强） ----------
#ifdef _WIN32
    const int scrW = GetSystemMetrics(SM_CXSCREEN), scrH = GetSystemMetrics(SM_CYSCREEN);
#else
    const int scrW = 1280, scrH = 800;
#endif
    const double cfgScale = cfg.getDouble("window.scale", 0);   // 0 = 自动铺满屏幕；>0 = 固定放大倍数（此时默认不铺满）
    bool fillScreen = (cfgScale <= 0);
    auto displaySizeFor = [&](const cv::Size& src) {
        double k = fillScreen ? std::min(scrW * 0.96 / src.width, scrH * 0.90 / src.height) : (cfgScale > 0 ? cfgScale : 1.0);
        return cv::Size((int)(src.width * k), (int)(src.height * k));
    };
    if (showWindow) {
        cv::namedWindow("EyeGazePassword", cv::WINDOW_NORMAL);
        cv::setMouseCallback("EyeGazePassword", onMouse, &mouse);
    }
    {
        cv::Size d = displaySizeFor(cv::Size(cfg.getInt("camera.width", 640), cfg.getInt("camera.height", 480)));
        std::cout << "屏幕 " << scrW << "x" << scrH << "，显示窗口 " << d.width << "x" << d.height
                  << "（相对摄像头画面放大 " << cv::format("%.2f", (double)d.width / cfg.getInt("camera.width", 640)) << " 倍）\n";
    }
    cv::Mat frame, canvas;
    bool needResize = true;
    auto enterDigit = [&](int d, const char* src) {
        PasswordGate::Status st = gate.pushDigit(d, nowMs());
        lastDigit = nowMs();
        log.event(nowMs() - tStart, "digit", -1, d, 0, 0, 0, src);
        std::cout << "[KEY-" << src << "] " << d << "  pin=" << masked(gate, gate.pinLen) << "\n";
        if (st == PasswordGate::GRANTED) {
            status = "ACCESS GRANTED"; statusKind = "ok"; statusUntil = nowMs() + 3000; grantedCount++;
            log.event(nowMs() - tStart, "granted", -1, -1, 0, 0, 0, "ms=" + std::to_string(nowMs() - attemptStart));
            if (scramble) keypad.scramble(rng);
        } else if (st == PasswordGate::WRONG) {
            wrongCount++;
            if (gate.locked(nowMs())) { status = "LOCKED"; statusKind = "bad"; }
            else { status = "WRONG PASSWORD"; statusKind = "bad"; }
            statusUntil = nowMs() + 3000;
            log.event(nowMs() - tStart, gate.locked(nowMs()) ? "locked" : "wrong", -1, -1, 0, 0, 0, "");
            if (scramble) keypad.scramble(rng);
        } else if (st == PasswordGate::LOCKED) { status = "LOCKED"; statusKind = "bad"; statusUntil = nowMs() + 500; }
    };

    // 条带命中后的统一处理（凝视与鼠标共用）：第 1 步记行，第 2 步合成格并输入数字
    auto applyBand = [&](int hitBand, const char* src, float gx, float gy, float mg) {
        const long long t = nowMs();
        if (step == TwoStepKeypad::ROW) {
            rowSel = hitBand; step = TwoStepKeypad::COL; stepStart = t;
            flashBand = hitBand; flashBandUntil = t + 400;
            selector2.reset(); vote.clear();
            log.event(t - tStart, "row", hitBand, -1, gx, gy, mg, src);
            std::cout << "[STEP1-" << src << "] 选中第 " << hitBand + 1 << " 行\n";
        } else {
            int hitCell = rowSel * 3 + hitBand;
            int d = keypad.digitOf(hitCell);
            flashBand = hitBand; flashBandUntil = t + 400;
            log.event(t - tStart, "gaze2", hitCell, d, gx, gy, mg, src);
            if (gate.size() == 0) attemptStart = t;
            enterDigit(d, src);
            step = TwoStepKeypad::ROW; rowSel = -1; selector2.reset(); vote.clear();
        }
    };

    while (true) {
        cap >> frame;
        if (frame.empty()) break;
        cv::flip(frame, frame, 1);                 // 镜像，所见即所得
        frames++;
        const long long t0 = nowMs();

        TrackResult r = tracker.process(frame);
        nFace += r.faceValid; nEyes2 += (r.eyeCount == 2 || r.eyesGeom); nPupil2 += (r.pupilCount == 2); nHeld += r.eyesHeld;
        canvas = frame.clone();
        tracker.draw(canvas, r);
        const cv::Size dispSize = displaySizeFor(canvas.size());
        const double ws = (double)dispSize.width / canvas.cols;      // 显示放大倍数
        if (dispSize != canvas.size()) cv::resize(canvas, canvas, dispSize, cv::INTER_LINEAR);
        keypad.layout(canvas.size());
        two.topMargin = (int)(canvas.rows * 0.075);
        two.bottomMargin = (int)(canvas.rows * 0.095);
        two.textScale = ws;

        float sx = 0, sy = 0;
        bool sv = smoother.update(r, sx, sy);
        nGaze += sv;
        if (r.headValid) { hxS = hxHas ? (float)(hxS + 0.4 * (r.hx - hxS)) : r.hx; hxHas = true; }   // 头动平滑
        const bool blinkNow = blink.update(r.faceValid, r.openEyes, t0);
        if (blinkNow) { blinkCount++; log.event(t0 - tStart, "blink"); }

        // ---------- 标定模式 ----------
        if (calibrator.active()) {
            int res = calibrator.update(t0, sv, sx, sy, *calib);
            if (res >= 0) {
                hasCalib = true; useCalib = true;
                int sep = 0, pairs = 0, n = 0;
                double acc = calib->leaveOneOutAccuracy(&n), ratio = calib->separationRatio(&sep, &pairs);
                calib->save(cfg.get("paths.calib", "calib.txt"));
                std::cout << "标定完成：有效点 " << calib->validCount() << "/9，留一法正确率 " << (int)(acc * 100 + 0.5)
                          << "% (" << n << " 样本)，相邻格可分 " << sep << "/" << pairs << "（最小可分度 " << ratio << "）\n";
                for (int b : calibrator.badCells()) std::cout << "  警告：格 " << b << " 样本不足，请光线充足时重新标定\n";
                log.event(t0 - tStart, "calibrated", -1, -1, 0, 0, (float)acc, "sep=" + std::to_string(sep) + "/" + std::to_string(pairs));
                mode = PASSWORD;
                status = "CALIBRATION SAVED"; statusKind = "ok"; statusUntil = t0 + 2500;
                if (scramble) keypad.scramble(rng);
            }
        }

        // ---------- 条带标定（两步键盘专用：3 横条 + 3 竖条） ----------
        if (bandCal.active()) {
            int res = bandCal.update(t0, sv, sx, sy, bandMapper, hxS, hxHas && r.headValid);
            if (res >= 0) {
                hasBands = bandMapper.ready(); bandsDerived = false;
                int sepR = 0, totR = 0, sepC = 0, totC = 0;
                double rR = bandMapper.separation(true, &sepR, &totR), rC = bandMapper.separation(false, &sepC, &totC);
                bandMapper.save(bandCalibPath);
                std::cout << "条带标定完成：行可分 " << sepR << "/" << totR << "（最小可分度 " << rR
                          << "），列可分 " << sepC << "/" << totC << "（最小可分度 " << rC << "）\n";
                if (bandMapper.fusedCols)
                    std::cout << cv::format("  头动融合已启用：列特征 = %.2f×瞳孔x + %.2f×头动（Fisher 自动学得，J 最大）\n",
                                            1.0 - bandMapper.headWeight, bandMapper.headWeight);
                else
                    std::cout << "  头动融合未启用（头动样本不足或无判别力），列仍用纯瞳孔 x\n";
                for (int b : bandCal.badTargets())
                    std::cout << "  警告：条带 " << b << (b < 3 ? "（行）" : "（列）") << " 样本不足，请重新标定\n";
                log.event(t0 - tStart, "bandcal", -1, -1, (float)rR, (float)rC, 0,
                          "sepR=" + std::to_string(sepR) + "/" + std::to_string(totR) + " sepC=" + std::to_string(sepC) + "/" + std::to_string(totC));
                mode = PASSWORD; twoStep = hasBands;
                step = TwoStepKeypad::ROW; rowSel = -1; selector2.reset(); vote.clear();
                status = "BAND CALIBRATION SAVED"; statusKind = "ok"; statusUntil = t0 + 2500;
                if (scramble) keypad.scramble(rng);
            }
        }

        // ---------- 视线 → 目标 → 凝视选择 ----------
        GazeMapper* mapper = useCalib ? (GazeMapper*)calib.get() : (GazeMapper*)fixed.get();
        int cell = -1; float progress = 0, dist = 0; int cand = -1;
        const bool twoActive = twoStep && mode == PASSWORD;
        int band = -1; float margin = 0, voteRatio = 0, bandProgress = 0; int bandCand = -1;
        if (sv) {
            fixed->observe(sx, sy);
            if (!calibrator.active() && !bandCal.active()) {
                cell = mapper->cellOf(sx, sy, &dist);
                band = (step == TwoStepKeypad::ROW)
                           ? bandMapper.rowOf(sx, sy, &margin)
                           : bandMapper.colOf(sx, sy, hxHas ? hxS : 0.f, &margin);   // 列方向用瞳孔+头动融合特征
            }
        }

        if (twoActive) {
            // 两步选择：视线 → 条带 → 时间投票 → 凝视
            vote.push(band);
            int voted = vote.value(&voteRatio);
            int hitBand = selector2.update(voted, blinkNow, t0, &bandProgress, &bandCand);
            if (step == TwoStepKeypad::COL && stepStart > 0 && t0 - stepStart > stepTimeoutMs) {   // 第 2 步超时 → 退回第 1 步
                step = TwoStepKeypad::ROW; rowSel = -1; selector2.reset(); vote.clear();
                log.event(t0 - tStart, "cancel", -1, -1, sx, sy, 0, "step2 timeout");
                std::cout << "[STEP] 第 2 步超时，退回第 1 步\n";
            } else if (hitBand >= 0) {
                applyBand(hitBand, "GAZE2", sx, sy, margin);
            }
            two.draw(canvas, step, rowSel, keypad.digitAt, bandCand, bandProgress, (t0 < flashBandUntil) ? flashBand : -1, -1,
                     cv::format("%s band=%d mg=%.2f vote=%.0f%%", step == TwoStepKeypad::ROW ? "ROW" : "COL", bandCand, margin, voteRatio * 100));
        } else {
            int hit = selector.update(cell, blinkNow, t0, &progress, &cand);
            int flash = (t0 < flashUntil) ? flashCell : -1;
            if (mode == PASSWORD) keypad.draw(canvas, cand, progress, flash, -1, selector.isCandidate());
            else if (mode == CALIBRATE) keypad.draw(canvas, -1, 0, -1, calibrator.target(), false);
            else if (mode == BANDCAL)
                two.draw(canvas, bandCal.targetIsRow() ? TwoStepKeypad::ROW : TwoStepKeypad::COL, -1, keypad.digitAt, -1, 0, -1, bandCal.target(), "");
            else keypad.draw(canvas, cand, progress, flash);
            if (mode == CALIBRATE && sv) {   // 标定时显示绿色十字，提示当前视线落点
                cv::Point c((int)(canvas.cols / 2 + sx / 0.3 * keypad.box().width / 2), (int)(canvas.rows / 2 + sy / 0.3 * keypad.box().height / 2));
                cv::line(canvas, {c.x - 12, c.y}, {c.x + 12, c.y}, {0, 255, 0}, 2);
                cv::line(canvas, {c.x, c.y - 12}, {c.x, c.y + 12}, {0, 255, 0}, 2);
            }
            if (hit >= 0 && mode == PASSWORD) {
                int d = keypad.digitOf(hit);
                flashCell = hit; flashUntil = t0 + 400;
                log.event(t0 - tStart, "gaze", hit, d, sx, sy, dist);
                if (gate.size() == 0) attemptStart = t0;
                enterDigit(d, "GAZE");
            }
        }

        // ---------- 状态文本 ----------
        std::string bar;
        if (mode == CALIBRATE) bar = cv::format("CALIBRATING  cell %d/9   gaze at the orange target", calibrator.target() + 1);
        else if (mode == BANDCAL)
            bar = cv::format("BAND CALIBRATING  %s %d/3   gaze at the orange band",
                             bandCal.targetIsRow() ? "ROW" : "COL", bandCal.targetIndex() + 1);
        else if (gate.locked(t0)) bar = cv::format("LOCKED  %ds   attempts=%d", gate.lockRemainingMs(t0) / 1000 + 1, gate.maxAttempts);
        else if (t0 < statusUntil) bar = status;
        else if (mode == PASSWORD) {
            if (gate.size() == gate.pinLen) gate.reset();
            bar = std::string(twoActive ? "TWO-STEP " : "Mode: PASSWORD  ") + "PIN: " + masked(gate, gate.pinLen) +
                  cv::format("  attempts=%d/%d", gate.attempts(), gate.maxAttempts);
        } else bar = "Mode: DEMO";
        cv::Scalar barCol = statusKind == "ok" ? cv::Scalar(0, 255, 0) : (statusKind == "bad" ? cv::Scalar(0, 0, 255) : cv::Scalar(255, 255, 255));
        if (t0 >= statusUntil) statusKind = "info";

        double p = r.procMs; fps = 0.9 * fps + 0.1 * (p > 0 ? 1000.0 / (p + 12) : 0);
        std::string hud = cv::format("eyes %d%s pupil %d open %d | gaze=(%.2f,%.2f) %s cell=%d d=%.1f | %.0ffps",
                                     r.eyeCount, (r.eyesDnn ? "(dnn)" : (r.eyesGeom ? "(geom)" : "")), r.pupilCount, r.openEyes, sx, sy,
                                     mapper->name(), cand, dist, fps);
        if (twoActive)
            hud = cv::format("eyes %d%s pupil %d | gaze=(%.2f,%.2f) hx=%+.2f%s | %.0ffps",
                             r.eyeCount, (r.eyesDnn ? "(dnn)" : (r.eyesGeom ? "(geom)" : "")), r.pupilCount, sx, sy,
                             hxHas ? hxS : 0.f, (bandMapper.fusedCols ? " F" : ""), fps);
        cv::putText(canvas, hud, {10, (int)(26 * ws)}, cv::FONT_HERSHEY_SIMPLEX, 0.5 * ws, {0, 0, 0}, (int)std::max(3.0, 3 * ws));
        cv::putText(canvas, hud, {10, (int)(26 * ws)}, cv::FONT_HERSHEY_SIMPLEX, 0.5 * ws, r.gazeValid ? cv::Scalar(0, 255, 0) : cv::Scalar(0, 200, 255), (int)std::max(1.0, ws));
        cv::rectangle(canvas, {0, canvas.rows - (int)(42 * ws)}, {canvas.cols, canvas.rows}, {30, 30, 30}, -1);
        cv::putText(canvas, bar, {10, canvas.rows - (int)(12 * ws)}, cv::FONT_HERSHEY_SIMPLEX, 0.65 * ws, barCol, (int)std::max(2.0, 2 * ws));
        if (snapshot && frames == 10) { cv::imwrite("logs/snapshot.jpg", canvas); std::cout << "已保存截图 logs/snapshot.jpg\n"; }

        if (showWindow) {
            if (needResize) { cv::resizeWindow("EyeGazePassword", dispSize.width, dispSize.height); needResize = false; }
            cv::imshow("EyeGazePassword", canvas);
            int k = cv::waitKey(1);
            if (k == 27 || k == 'q' || k == 'Q') {
                if (mode == CALIBRATE) { calibrator.cancel(); mode = DEMO; }
                else if (mode == BANDCAL) { bandCal.cancel(); mode = PASSWORD; }
                else break;
            }
            else if (k == 'm' || k == 'M') {
                mode = (mode == PASSWORD) ? DEMO : PASSWORD; gate.reset(); statusUntil = 0;
                step = TwoStepKeypad::ROW; rowSel = -1; stepStart = t0; selector2.reset(); vote.clear();
                if (mode == PASSWORD && scramble) keypad.scramble(rng);
            }
            else if (k == 'c' || k == 'C') { mode = CALIBRATE; calibrator.start(t0); selector.reset(); std::cout << "开始九点标定：依次注视橙色目标格，每格约 1.7 秒\n"; }
            else if (k == 'v' || k == 'V') {
                mode = BANDCAL; bandCal.start(t0); selector.reset(); selector2.reset(); vote.clear();
                std::cout << "开始条带标定：先盯 3 条横条，再盯 3 条竖条，每条约 1.7 秒\n";
            }
            else if (k == 't' || k == 'T') {
                if (!hasBands) std::cout << "两步键盘缺少标定数据，请先按 V 做条带标定（或按 C 做九点标定）\n";
                else {
                    twoStep = !twoStep;
                    step = TwoStepKeypad::ROW; rowSel = -1; selector.reset(); selector2.reset(); vote.clear();
                    std::cout << "输入方式: " << (twoStep ? "两步选择（行→列）" : "九宫格直接选择") << "\n";
                }
            }
            else if (k == 'r' || k == 'R') { gate.reset(); statusUntil = 0; step = TwoStepKeypad::ROW; rowSel = -1; stepStart = t0; selector.reset(); selector2.reset(); vote.clear(); }
            else if (k == 'w' || k == 'W') {
                fillScreen = !fillScreen;
                needResize = true;
                std::cout << "窗口: " << (fillScreen ? "铺满屏幕" : "原始大小") << "\n";
            }
            else if (k == 'b' || k == 'B') { selector.confirmMode ^= 1; selector2.confirmMode = selector.confirmMode; std::cout << "眨眼确认: " << (selector.confirmMode ? "开" : "关") << "\n"; }
            else if (k == 's' || k == 'S') { scramble = !scramble; if (!scramble) keypad.restore(); std::cout << "乱序键盘: " << (scramble ? "开" : "关") << "\n"; }
            else if (k == 'f' || k == 'F') { if (hasCalib) { useCalib = !useCalib; std::cout << "映射器: " << (useCalib ? "九点标定" : "固定阈值") << "\n"; } }
            else if (k == 'p' || k == 'P') {
                std::string np;
                std::cout << "输入新密码（4 位数字）: "; std::cin >> np;
                if (gate.changePin(np, err)) std::cout << "密码已修改\n"; else std::cout << "修改失败: " << err << "\n";
            }
            else if (mode == PASSWORD && k >= '1' && k <= '9') {
                if (gate.size() == 0) attemptStart = t0;
                enterDigit(k - '0', "KEYBOARD");
                step = TwoStepKeypad::ROW; rowSel = -1; selector2.reset(); vote.clear();
            }
            if (mouse.clickedX >= 0) {
                cv::Rect ir = cv::getWindowImageRect("EyeGazePassword");     // 窗口可能带缩放，换算回画布坐标
                double kx = ir.width > 0 ? (double)canvas.cols / ir.width : 1.0;
                double ky = ir.height > 0 ? (double)canvas.rows / ir.height : 1.0;
                cv::Point pt((int)((mouse.clickedX - ir.x) * kx), (int)((mouse.clickedY - ir.y) * ky));
                if (mode == PASSWORD) {
                    if (twoActive) {                       // 两步模式：点条带 = 选行 / 选列
                        int b = two.bandAt(canvas.size(), step, pt);
                        if (b >= 0) applyBand(b, "MOUSE", 0, 0, 0);
                    } else {
                        int d = keypad.digitOf(keypad.cellAt(pt));
                        if (d > 0) { if (gate.size() == 0) attemptStart = t0; enterDigit(d, "MOUSE"); }
                    }
                }
                mouse.clickedX = mouse.clickedY = -1;
            }
        }
        if (maxFrames > 0 && frames >= maxFrames) break;
    }

    if (stats || !showWindow) {
        std::cout << "\n== 检测统计（" << frames << " 帧）==\n";
        std::cout << cv::format("人脸检出率 %.1f%%  双眼检出率 %.1f%%  双瞳孔率 %.1f%%  视线有效率 %.1f%%  眼框保持帧 %d\n",
                                100.0 * nFace / frames, 100.0 * nEyes2 / frames, 100.0 * nPupil2 / frames, 100.0 * nGaze / frames, nHeld);
        std::cout << " granted=" << grantedCount << " wrong=" << wrongCount << " blink=" << blinkCount << "\n";
        log.event(nowMs() - tStart, "summary", -1, -1, (float)nFace / frames, (float)nGaze / frames, (float)nEyes2 / frames,
                  "frames=" + std::to_string(frames));
    }
    cap.release();
    cv::destroyAllWindows();
    return 0;
}
