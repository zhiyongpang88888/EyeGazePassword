// GazeTracker.cpp —— 人脸 / 人眼 / 瞳孔 / 视线特征提取
#include "GazeTracker.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#ifdef HAVE_OPENCV_DNN
#endif

using namespace cv;

bool GazeTracker::load(const std::string& dir, std::string& err, const std::string& yunetModel) {
    if (!faceCas_.load(dir + "/haarcascade_frontalface_alt2.xml")) { err = "无法加载人脸级联: " + dir; return false; }
    if (!eyeCas_.load(dir + "/haarcascade_eye_tree_eyeglasses.xml")) { err = "无法加载眼睛级联: " + dir; return false; }
    if (!openCas_.load(dir + "/haarcascade_eye.xml")) { err = "无法加载睁眼级联: " + dir; return false; }
#ifdef HAVE_OPENCV_DNN
    if (!yunetModel.empty() && std::ifstream(yunetModel).good()) {
        try {
            yunet_ = cv::FaceDetectorYN::create(yunetModel, "", cv::Size(640, 480), 0.6, 0.3, 5000);
            useYunet_ = true;
            std::cout << "人脸检测器: YuNet (DNN)\n";
        } catch (const std::exception& e) { err = std::string("YuNet 初始化失败，改用 Haar: ") + e.what(); }
    }
#else
    (void)yunetModel;
#endif
    return true;
}

void GazeTracker::reset() { hasFace_ = false; hasEyes_ = 0; hold_ = 0; hasHx_ = false; }

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static Rect2f blendRect(const Rect2f& a, const Rect2f& b, float t) {
    return Rect2f(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.width, b.width, t), lerpf(a.height, b.height, t));
}

// 瞳孔定位：眼框内 Otsu 求暗区，取最大连通域的质心
bool GazeTracker::findPupil(const Mat& grayEye, Point2f& pupil) const {
    if (grayEye.cols < 8 || grayEye.rows < 4) return false;
    Mat g;
    resize(grayEye, g, Size(), 2.0, 2.0, INTER_CUBIC);     // 放大 2 倍，提高质心精度
    GaussianBlur(g, g, Size(5, 5), 0);
    int top = (int)(g.rows * 0.15);                        // 去掉上部 15%（眉毛/上眼睑）
    int lx = (int)(g.cols * 0.10);                         // 去掉左右各 10%（眼角阴影）
    Rect inner(lx, top, g.cols - 2 * lx, g.rows - top);
    if (inner.width < 4 || inner.height < 3) return false;
    Mat roi = g(inner);
    Mat mask;
    threshold(roi, mask, 0, 255, THRESH_BINARY_INV | THRESH_OTSU);
    double dark = countNonZero(mask) / (double)mask.total();
    if (dark < 0.02 || dark > 0.75) return false;         // 暗像素太少或太多都不可信
    Mat labels, stats, cents;
    int n = connectedComponentsWithStats(mask, labels, stats, cents, 8);
    if (n <= 1) return false;
    // 取“最像瞳孔”的连通域：面积大者优先；贴着边框的（多为眼镜框/阴影）和极细长的降权
    int best = -1; double bestScore = -1;
    for (int i = 1; i < n; i++) {
        double a = stats.at<int>(i, CC_STAT_AREA);
        if (a < 6) continue;
        int x = stats.at<int>(i, CC_STAT_LEFT), y = stats.at<int>(i, CC_STAT_TOP);
        int w = stats.at<int>(i, CC_STAT_WIDTH), h = stats.at<int>(i, CC_STAT_HEIGHT);
        bool border = x <= 1 || y <= 1 || x + w >= mask.cols - 1 || y + h >= mask.rows - 1;
        double ar = (double)std::max(w, h) / std::max(1, std::min(w, h));
        double score = a * (border ? 0.15 : 1.0) * (ar > 4 ? 0.3 : 1.0);
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return false;
    double cx = (cents.at<double>(best, 0) + lx) / 2.0;
    double cy = (cents.at<double>(best, 1) + top) / 2.0;
    pupil = Point2f((float)cx, (float)cy);
    return true;
}

static Rect toRect(const Rect2f& f) {
    return Rect(cvRound(f.x), cvRound(f.y), cvRound(f.width), cvRound(f.height));
}

TrackResult GazeTracker::process(const Mat& frame) {
    auto t0 = std::chrono::steady_clock::now();
    TrackResult R;

    // ---------- 1. 人脸检测：优先 YuNet（DNN，带 5 个关键点），失败再退回 Haar ----------
    Mat gray;
    cvtColor(frame, gray, COLOR_BGR2GRAY);
    Rect2f det; bool got = false; lmValid_ = false;
#ifdef HAVE_OPENCV_DNN
    if (useYunet_) {
        yunet_->setInputSize(frame.size());
        Mat faces;
        yunet_->detect(frame, faces);           // YuNet 需要 3 通道输入
        if (!faces.empty()) {
            int bi = 0; for (int i = 1; i < faces.rows; i++) if (faces.at<float>(i, 14) > faces.at<float>(bi, 14)) bi = i;
            det = Rect2f(faces.at<float>(bi, 0), faces.at<float>(bi, 1), faces.at<float>(bi, 2), faces.at<float>(bi, 3));
            for (int i = 0; i < 2; i++) eyeLm_[i] = Point2f(faces.at<float>(bi, 4 + 2 * i), faces.at<float>(bi, 5 + 2 * i));
            if (eyeLm_[0].x > eyeLm_[1].x) std::swap(eyeLm_[0], eyeLm_[1]);   // 按x排序（画面已镜像）
            noseLm_ = Point2f(faces.at<float>(bi, 8), faces.at<float>(bi, 9)); // 关键点 5：鼻尖
            lmValid_ = true;
            got = true;
        }
    }
#endif
    if (!got) {                                   // Haar：缩小到宽 640 以内再检测，提速
        double sc = frame.cols > 640 ? 640.0 / frame.cols : 1.0;
        Mat small;
        if (sc < 1.0) resize(gray, small, Size(), sc, sc, INTER_AREA); else small = gray;
        equalizeHist(small, small);
        std::vector<Rect> faces;
        faceCas_.detectMultiScale(small, faces, faceScaleFactor, faceMinNeighbors, 0, Size(faceMinSize, faceMinSize));
        if (!faces.empty()) {
            Rect best = faces[0];
            for (auto& f : faces) if (f.area() > best.area()) best = f;
            det = Rect2f(best.x / sc, best.y / sc, best.width / sc, best.height / sc);
            got = true;
        }
    }
    if (got) {
        faceS_ = hasFace_ ? blendRect(faceS_, det, (float)smoothAlpha) : det;
        hasFace_ = true;
    } else {
        hasFace_ = false;
    }
    if (!hasFace_) { hold_ = 0; hasEyes_ = 0; return R; }
    R.faceValid = true;
    R.face = faceS_;

    // ---------- 1.5 头动特征：鼻尖相对人脸框中心的横向偏移 ----------
    //   转头时鼻尖在人脸框内横向移动，位移量远大于瞳孔移动，可补足左右方向的分辨率。
    //   按半脸宽归一化到约 [-1,1]，再做指数平滑（与视线同系数）。
    if (lmValid_) {
        float nx = (noseLm_.x - (faceS_.x + faceS_.width * 0.5f)) / std::max(faceS_.width * 0.5f, 1.f);
        hxS_ = hasHx_ ? lerpf(hxS_, nx, (float)smoothAlpha) : nx;
        hasHx_ = true;
    }
    R.hx = hxS_;
    R.headValid = hasHx_;

    // ---------- 2. 人眼检测（只在人脸 ROI 的上部区域找） ----------
    //   先用 Haar 级联在增强对比度、放大 2 倍的 ROI 上检测；
    //   戴眼镜 / 分辨率低时级联常常一个都找不到，此时按人脸框比例估计眼框（几何兜底）：
    //   眼睛约在人脸框 37% 高度，左右各偏离中心 18%，宽 24%、高 13%。
    const Rect2f& F = faceS_;
    Rect roi((int)(F.x + 0.08 * F.width), (int)(F.y + 0.10 * F.height),
             (int)(0.84 * F.width), (int)(0.40 * F.height));
    roi &= Rect(0, 0, frame.cols, frame.rows);
    if (roi.width < 16 || roi.height < 8) return R;
    Mat eyeGray;                                  // 增强对比度 + 放大 2 倍，提高小目标检出率
    equalizeHist(gray(roi), eyeGray);
    resize(eyeGray, eyeGray, Size(), 2.0, 2.0, INTER_CUBIC);
    Size minEye(std::max(16, (int)(0.16 * F.width)), std::max(12, (int)(0.10 * F.height)));
    std::vector<Rect> eyes;
    Rect2f det2[2];
    bool fromLm = lmValid_;
    bool fromCascade = false;
    if (fromLm) {                                 // YuNet 关键点：眼框以眼中心为中心，尺寸与双眼间距成比例
        float iod = (float)norm(eyeLm_[0] - eyeLm_[1]);
        for (int i = 0; i < 2; i++)
            det2[i] = Rect2f(eyeLm_[i].x - 0.27f * iod, eyeLm_[i].y - 0.15f * iod, 0.54f * iod, 0.30f * iod);
    } else {
    eyeCas_.detectMultiScale(eyeGray, eyes, 1.05, 3, 0, minEye);

    // 按面积从大到小，选两个不重叠的
    std::sort(eyes.begin(), eyes.end(), [](const Rect& a, const Rect& b) { return a.area() > b.area(); });
    std::vector<Rect> picked;
    for (auto& e : eyes) {
        bool overlap = false;
        for (auto& p : picked) if ((e & p).area() > 0.3 * std::min(e.area(), p.area())) overlap = true;
        if (!overlap) picked.push_back(e);
        if (picked.size() == 2) break;
    }
    Rect2f det2[2];
    fromCascade = (picked.size() == 2) && !fromLm;
    if (fromCascade) {
        std::sort(picked.begin(), picked.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
        for (int i = 0; i < 2; i++)
            det2[i] = Rect2f((float)(roi.x + picked[i].x / 2.0), (float)(roi.y + picked[i].y / 2.0),
                             (float)picked[i].width / 2, (float)picked[i].height / 2);
    } else if (!fromLm) {
        for (int i = 0; i < 2; i++) {
            int s = (i == 0) ? -1 : 1;
            float cx = F.x + F.width * (0.5f + 0.18f * s), cy = F.y + F.height * 0.37f;
            det2[i] = Rect2f(cx - 0.12f * F.width, cy - 0.065f * F.height, 0.24f * F.width, 0.13f * F.height);
        }
    }
    }
    for (int i = 0; i < 2; i++)
        eyeS_[i] = (hasEyes_ == 2) ? blendRect(eyeS_[i], det2[i], (float)smoothAlpha) : det2[i];
    hasEyes_ = 2; hold_ = 0;
    R.eyeCount = (fromCascade || fromLm) ? 2 : 0;
    R.eyesGeom = !fromCascade && !fromLm;
    R.eyesDnn = fromLm;

    // ---------- 3. 每只眼：瞳孔质心 + 睁眼检测 ----------
    EyeInfo tmp[2];
    float wSum = 0, hSum = 0;
    int nw = 0;
    for (int i = 0; i < 2; i++) {
        Rect r = toRect(eyeS_[i]) & Rect(0, 0, frame.cols, frame.rows);
        if (r.width < 8 || r.height < 4) continue;
        tmp[i].box = eyeS_[i];
        wSum += r.width; hSum += r.height; nw++;
    }
    if (nw == 0) return R;
    float meanW = wSum / nw, meanH = hSum / nw;   // 用两眼平均尺寸做归一化，减轻转头影响

    for (int i = 0; i < 2; i++) {
        Rect r = toRect(eyeS_[i]) & Rect(0, 0, frame.cols, frame.rows);
        if (r.width < 8 || r.height < 4) continue;
        Mat g, ge;                                   // 睁眼检测同样在增强 + 放大后的图上做
        equalizeHist(gray(r), ge);
        resize(ge, g, Size(), 2.0, 2.0, INTER_CUBIC);
        Point2f p;
        if (findPupil(gray(r), p)) {
            tmp[i].pupilValid = true;
            tmp[i].pupil = Point2f(r.x + p.x, r.y + p.y);
            tmp[i].nx = (p.x - r.width * 0.5f) / (meanW * 0.5f);
            tmp[i].ny = (p.y - r.height * 0.5f) / (meanH * 0.5f);
        }
        std::vector<Rect> oe;
        openCas_.detectMultiScale(g, oe, 1.05, 3, 0, Size(std::max(12, r.width / 2), std::max(8, r.height / 2)));
        tmp[i].open = !oe.empty();
        R.eyes[i] = tmp[i];
    }
    R.pupilCount = (tmp[0].pupilValid ? 1 : 0) + (tmp[1].pupilValid ? 1 : 0);
    R.openEyes = (tmp[0].open ? 1 : 0) + (tmp[1].open ? 1 : 0);
    if (R.pupilCount > 0) {
        float sx = 0, sy = 0;
        for (int i = 0; i < 2; i++) if (tmp[i].pupilValid) { sx += tmp[i].nx; sy += tmp[i].ny; }
        R.gx = sx / R.pupilCount;
        R.gy = sy / R.pupilCount;
        R.gazeValid = true;
    }
    R.procMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return R;
}

void GazeTracker::draw(Mat& canvas, const TrackResult& r) const {
    if (r.faceValid) {
        rectangle(canvas, r.face, Scalar(0, 255, 255), 2);                     // 黄框 = 人脸
        for (int i = 0; i < 2; i++) {
            rectangle(canvas, r.eyes[i].box, r.eyesDnn ? Scalar(255, 200, 0) : Scalar(255, 255, 0), 2);   // 蓝/青框 = 眼睛
            if (r.eyes[i].pupilValid) circle(canvas, r.eyes[i].pupil, 3, Scalar(0, 0, 255), -1); // 红点 = 瞳孔
        }
    }
}
