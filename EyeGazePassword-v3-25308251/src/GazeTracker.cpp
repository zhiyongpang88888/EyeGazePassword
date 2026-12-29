#include "GazeTracker.h"
#include <algorithm>
#include <cmath>

namespace {

// 把原始眼/头特征映射到键盘归一化坐标：
// 中心点映射到键 "5" 中心 (0, -0.25)，中心左右/上下各用独立斜率。
// 分段线性比"单边最大值归一化"更贴近键盘的实际几何，左右/上下幅度
// 不完全对称时也能把每个键的中心对准。
inline cv::Point2f mapToKeypad(const cv::Point2f& raw,
                               const cv::Point2f& center,
                               float xl, float xr, float yu, float yd)
{
    const float dx = raw.x - center.x;
    const float dy = raw.y - center.y;
    return cv::Point2f(GazeTracker::kKeyCenterX + dx * (dx < 0.f ? xl : xr),
                       GazeTracker::kKeyCenterY + dy * (dy < 0.f ? yu : yd));
}

inline float clamp01(float v, float lo = -1.f, float hi = 1.f)
{
    return std::max(lo, std::min(hi, v));
}

} // namespace

bool GazeTracker::load(const std::string& cascadeDir)
{
    // 人脸级联分类器（OpenCV 自带，训练好的 xml 文件）
    bool okFace = faceCascade_.load(cascadeDir + "/haarcascade_frontalface_alt2.xml");
    // 戴眼镜也能识别的眼睛分类器
    bool okEye  = eyeCascade_.load(cascadeDir + "/haarcascade_eye_tree_eyeglasses.xml");
    if (!okEye)  // 退而求其次
        okEye = eyeCascade_.load(cascadeDir + "/haarcascade_eye.xml");
    return okFace && okEye;
}

float GazeTracker::percentile90(std::vector<float> v)
{
    if (v.empty()) return 0.f;
    const size_t k = (size_t)((v.size() - 1) * 0.9);
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

float GazeTracker::autoRange(float v, float& ext, float floorVal, float gain)
{
    v = std::max(-1.f, std::min(1.f, v));
    // 历史极值每帧遗忘 0.05%，保证量程跟着使用者的实际活动范围走
    ext = std::max(std::fabs(v), ext * 0.9995f);
    ext = std::max(ext, floorVal);
    float n = v / ext * gain;
    return std::max(-1.f, std::min(1.f, n));
}

// ==================== 引导式标定 ====================
// 5 点眼标定 + 5 点头标定，每点先用中位数剔除眨眼/误检，再求中心与量程。
// 标定结果存在 data/calibration.yml，下次启动自动加载；按 C 可重取零位，X 清除。

float GazeTracker::medianValue(std::vector<float>& v)
{
    if (v.empty()) return 0.f;
    size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    float m = v[mid];
    if (v.size() % 2 == 0) {
        std::nth_element(v.begin(), v.begin() + (mid - 1), v.end());
        m = 0.5f * (m + v[mid - 1]);
    }
    return m;
}

cv::Point2f GazeTracker::medianPoint(std::vector<cv::Point2f>& v)
{
    std::vector<float> xs, ys;
    xs.reserve(v.size());
    ys.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        xs.push_back(v[i].x);
        ys.push_back(v[i].y);
    }
    return cv::Point2f(medianValue(xs), medianValue(ys));
}

void GazeTracker::resetUncalibratedRefs()
{
    // 已标定通道的原始值依赖当前参考零位；重取零位/取消标定时不能把它重置，
    // 否则下一帧参考被重新初始化，已保存的 center 就对不上了。
    if (!calib_.eyeValid)  eyeCenterRefInit_ = false;
    if (!calib_.headValid) { headRefInit_ = false; poseBiasInit_ = false; }
}

void GazeTracker::startCalibration()
{
    calibPhase_ = CalibPhase::Prepare;
    calibIndex_ = 0;
    calibPhaseFrames_ = 0;
    calibFinished_ = false;
    calibEyeOk_ = false;
    calibHeadOk_ = false;
    calibFreezeRef_ = false;
    for (int i = 0; i < kCalibSteps; ++i) {
        calibEyeSamples_[i].clear();
        calibHeadSamples_[i].clear();
    }
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

void GazeTracker::cancelCalibration()
{
    bool wasRunning = isCalibrating();
    calibPhase_ = CalibPhase::Idle;
    calibIndex_ = 0;
    calibPhaseFrames_ = 0;
    calibFinished_ = false;
    calibFreezeRef_ = false;
    for (int i = 0; i < kCalibSteps; ++i) {
        calibEyeSamples_[i].clear();
        calibHeadSamples_[i].clear();
    }
    if (wasRunning && (!calib_.eyeValid || !calib_.headValid))
        resetUncalibratedRefs();
}

void GazeTracker::clearCalibration()
{
    calib_ = CalibData();
    calibEyeOk_ = false;
    calibHeadOk_ = false;
    cancelCalibration();
    resetHeadReference();
    // 回到自动量程时让历史极值从默认值重新收敛，避免沿用旧标定时期的值
    extTx_ = 0.10f; extTy_ = 0.10f;
    extPx_ = 0.006f; extPy_ = 0.006f;
    magX_.clear(); magY_.clear();
    autoGainX_ = autoGainY_ = 1.f;
    eyeCenterRefInit_ = false;
    eyeRawInit_ = false;
    eyeRefN_ = 0;
    eyeWinInit_ = false;                 // 眼窗重新定位
    lastPupilOk_[0] = lastPupilOk_[1] = false;
    geoInit_ = false; geoMismatch_ = 0;
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

void GazeTracker::setHeadGain(float g)
{
    headGain_ = std::max(kHeadGainMin, std::min(kHeadGainMax, g));
    smoothHead_ = cv::Point2f(0.f, 0.f);   // 增益变了，旧平滑值作废
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

void GazeTracker::setTurnWeight(float w)
{
    turnW_ = std::max(kTurnWMin, std::min(kTurnWMax, w));
    smoothHead_ = cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

void GazeTracker::recenterCalibration()
{
    // 已标定通道：只把"原始中心"挪到当前值（斜率不变），这样当前姿态对应键5中心；
    // 未标定通道：重新取自适应零位。注意头部参考点/偏置属于标定坐标系，不能在这里丢弃。
    if (calib_.eyeValid) {
        calib_.eyeCenter = rawEye_;
        eyeCenterRef_ = rawEye_;
        eyeCenterRefInit_ = true;
    } else {
        eyeCenterRefInit_ = false;
    }
    if (calib_.headValid) {
        calib_.headCenter = rawHead_;
    } else {
        headRefInit_ = false;
        poseBiasInit_ = false;
    }
    smoothGaze_ = calib_.eyeValid
        ? cv::Point2f(kKeyCenterX, kKeyCenterY) : cv::Point2f(0.f, 0.f);
    smoothHead_ = calib_.headValid
        ? cv::Point2f(kKeyCenterX, kKeyCenterY) : cv::Point2f(0.f, 0.f);
    lastCtl_ = (calib_.eyeValid || calib_.headValid)
        ? cv::Point2f(kKeyCenterX, kKeyCenterY) : cv::Point2f(0.f, 0.f);
}

float GazeTracker::calibProgress() const
{
    if (calibPhase_ == CalibPhase::Collect)
        return std::min(1.f, (float)calibPhaseFrames_ / (float)kCalibCollectFrames);
    if (calibPhase_ == CalibPhase::Idle)
        return 1.f;
    return 0.f;
}

void GazeTracker::calibTargetCell(int& r, int& c) const
{
    // 屏幕上画标定圆点用的键位置（4 行键盘：0~2 是数字，3 是退格/0/确定那排）
    // “向下看”画在最下面那一排，和它实际对应的量程一致（往下看到底 = 最后一排）
    static const int cells[kCalibSteps][2] = {
        {1, 1},  // 中心
        {1, 0},  // 左
        {1, 2},  // 右
        {0, 1},  // 上
        {3, 1},  // 下（最下面一排）
    };
    int i = ((calibIndex_ % kCalibSteps) + kCalibSteps) % kCalibSteps;
    r = cells[i][0];
    c = cells[i][1];
}

bool GazeTracker::consumeCalibFinished()
{
    bool f = calibFinished_;
    calibFinished_ = false;
    return f;
}

void GazeTracker::updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                                    bool eyeOk, bool headOk)
{
    if (calibPhase_ == CalibPhase::Idle) return;

    if (calibPhase_ == CalibPhase::Prepare) {
        if (++calibPhaseFrames_ >= kCalibPrepareFrames) {
            // 准备结束，重取未标定通道的中立位；已标定通道保留原基准，
            // 新头相位的中心点采样会重新确定 headCenter。
            resetUncalibratedRefs();
            calibPhase_ = CalibPhase::Settle;
            calibPhaseFrames_ = 0;
        }
        return;
    }

    if (calibPhase_ == CalibPhase::Settle) {
        if (++calibPhaseFrames_ >= kCalibSettleFrames) {
            calibPhase_ = CalibPhase::Collect;
            calibPhaseFrames_ = 0;
        }
        return;
    }

    // Collect：眼相位只收眼，头相位只收头
    if (calibIndex_ < kCalibSteps) {
        if (eyeOk) calibEyeSamples_[calibIndex_].push_back(eye);
    } else {
        if (headOk) calibHeadSamples_[calibIndex_ - kCalibSteps].push_back(head);
    }

    if (++calibPhaseFrames_ < kCalibCollectFrames) return;

    // 当前点完成，进入下一点
    ++calibIndex_;
    calibPhaseFrames_ = 0;
    if (calibIndex_ == kCalibSteps) {
        // 进入头相位前冻结中立位，否则中立位会跟着头动，量程被吃掉
        calibFreezeRef_ = true;
    }
    if (calibIndex_ >= 2 * kCalibSteps) {
        finishCalibration();
        calibPhase_ = CalibPhase::Idle;
        calibIndex_ = 0;
        calibFinished_ = true;
        calibFreezeRef_ = false;
    } else {
        calibPhase_ = CalibPhase::Settle;
    }
}

void GazeTracker::finishCalibration()
{
    CalibData nd = calib_;   // 从旧值开始：某个通道失败时保留旧标定
    calibEyeOk_ = false;
    calibHeadOk_ = false;

    // 用"键5中心 -> 左右键中心 / 上下键中心"拟合分段线性映射。
    // 目标坐标来自 3 列 x 4 行键盘的真实几何：
    //   左右键中心 x = -2/3 / +2/3，中心键 x = 0；
    //   上键中心 y = -3/4，中心键 y = -1/4，下键中心 y = +3/4。
    // 每个方向单独求斜率：上下/左右运动幅度不对称时也能把键中心对准。
    auto fitChannel = [](const cv::Point2f med[kCalibSteps], float minDelta,
                         cv::Point2f& centerOut,
                         float& xl, float& xr, float& yu, float& yd) -> bool {
        const cv::Point2f& c = med[0];
        const float dl = med[1].x - c.x;
        const float dr = med[2].x - c.x;
        const float du = med[3].y - c.y;
        const float dd = med[4].y - c.y;
        if (std::fabs(dl) < minDelta || std::fabs(dr) < minDelta ||
            std::fabs(du) < minDelta || std::fabs(dd) < minDelta)
            return false;
        const float sxl = (GazeTracker::kKeyCenterX - 2.f / 3.f) / dl; // 左键x - 中心x
        const float sxr = (GazeTracker::kKeyCenterX + 2.f / 3.f) / dr;
        const float syu = (GazeTracker::kKeyCenterY - 0.5f - GazeTracker::kKeyCenterY) / du; // 上键 - 中心
        const float syd = (GazeTracker::kKeyCenterY + 1.0f - GazeTracker::kKeyCenterY) / dd; // 下键 - 中心
        // 每段斜率必须有限且不能大到把噪声放大成满屏（原始幅度阈值之外再加一道保险）
        if (!(std::isfinite(sxl) && std::isfinite(sxr) && std::isfinite(syu) && std::isfinite(syd)))
            return false;
        if (std::fabs(sxl) > 120.f || std::fabs(sxr) > 120.f ||
            std::fabs(syu) > 120.f || std::fabs(syd) > 120.f)
            return false;
        centerOut = c;
        xl = sxl; xr = sxr; yu = syu; yd = syd;
        return true;
    };

    // ---- 眼通道 ----
    cv::Point2f eyeMed[kCalibSteps];
    bool eyeEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if ((int)calibEyeSamples_[i].size() < kCalibMinSamples) { eyeEnough = false; break; }
        eyeMed[i] = medianPoint(calibEyeSamples_[i]);
    }
    if (eyeEnough) {
        cv::Point2f center;
        float xl, xr, yu, yd;
        if (fitChannel(eyeMed, kMinEyeScale, center, xl, xr, yu, yd)) {
            nd.eyeValid  = true;
            nd.eyeCenter = center;
            nd.eyeXL = xl; nd.eyeXR = xr; nd.eyeYU = yu; nd.eyeYD = yd;
            calibEyeOk_ = true;
        }
    }

    // ---- 头通道 ----
    cv::Point2f headMed[kCalibSteps];
    bool headEnough = true;
    for (int i = 0; i < kCalibSteps; ++i) {
        if ((int)calibHeadSamples_[i].size() < kCalibMinSamples) { headEnough = false; break; }
        headMed[i] = medianPoint(calibHeadSamples_[i]);
    }
    if (headEnough) {
        cv::Point2f center;
        float xl, xr, yu, yd;
        if (fitChannel(headMed, kMinHeadScale, center, xl, xr, yu, yd)) {
            nd.headValid  = true;
            nd.headCenter = center;
            nd.headXL = xl; nd.headXR = xr; nd.headYU = yu; nd.headYD = yd;
            nd.headRef = headRef_;
            nd.poseBias = poseBias_;
            nd.headTurnW = turnW_;
            nd.headPoseEnabled = poseEnabled_;
            calibHeadOk_ = true;
        }
    }

    calib_ = nd;
    if (calib_.headValid) {
        // 标定相位期间参考点是被冻结的；恢复时也要用同一份参考点，
        // 否则下次启动时同一坐姿下头部通道会整体偏移。
        headRef_ = calib_.headRef;
        poseBias_ = calib_.poseBias;
        headRefInit_ = true;
        poseBiasInit_ = true;
    }
    smoothGaze_ = calib_.eyeValid
        ? cv::Point2f(kKeyCenterX, kKeyCenterY) : cv::Point2f(0.f, 0.f);
    smoothHead_ = calib_.headValid
        ? cv::Point2f(kKeyCenterX, kKeyCenterY) : cv::Point2f(0.f, 0.f);
    lastCtl_ = cv::Point2f(0.f, 0.f);
}

bool GazeTracker::saveCalibration(const std::string& path) const
{
    if (!calib_.eyeValid && !calib_.headValid) return false;
    cv::FileStorage fs(path, cv::FileStorage::WRITE);
    if (!fs.isOpened()) return false;
    // ver 3：标定直接映射到 3x4 键盘归一化坐标，并保存头部参考点以便跨启动复用。
    // 旧的 v1/v2 文件中心/量程含义不同，不能准确换算，会被 loadCalibration 忽略。
    fs << "ver" << 3;
    fs << "eyeValid"   << (int)calib_.eyeValid;
    fs << "headValid"  << (int)calib_.headValid;
    fs << "eyeCenter"  << calib_.eyeCenter;
    fs << "eyeXL"      << calib_.eyeXL;
    fs << "eyeXR"      << calib_.eyeXR;
    fs << "eyeYU"      << calib_.eyeYU;
    fs << "eyeYD"      << calib_.eyeYD;
    fs << "headCenter" << calib_.headCenter;
    fs << "headXL"     << calib_.headXL;
    fs << "headXR"     << calib_.headXR;
    fs << "headYU"     << calib_.headYU;
    fs << "headYD"     << calib_.headYD;
    fs << "headRef"    << calib_.headRef;
    fs << "poseBias"   << calib_.poseBias;
    fs << "headTurnW"  << calib_.headTurnW;
    fs << "headPoseEnabled" << (int)calib_.headPoseEnabled;
    return true;
}

bool GazeTracker::loadCalibration(const std::string& path)
{
    cv::FileStorage fs(path, cv::FileStorage::READ);
    if (!fs.isOpened()) return false;
    CalibData d;
    int ver = 0, ev = 0, hv = 0;
    fs["ver"] >> ver;
    if (ver < 3) return false;   // v1/v2 的坐标系/字段已不适用，需要重新按 K 标定
    fs["eyeValid"]  >> ev;
    fs["headValid"] >> hv;
    d.eyeValid  = (ev != 0);
    d.headValid = (hv != 0);
    fs["eyeCenter"]  >> d.eyeCenter;
    fs["eyeXL"]      >> d.eyeXL;
    fs["eyeXR"]      >> d.eyeXR;
    fs["eyeYU"]      >> d.eyeYU;
    fs["eyeYD"]      >> d.eyeYD;
    fs["headCenter"] >> d.headCenter;
    fs["headXL"]     >> d.headXL;
    fs["headXR"]     >> d.headXR;
    fs["headYU"]     >> d.headYU;
    fs["headYD"]     >> d.headYD;
    fs["headRef"]    >> d.headRef;
    fs["poseBias"]   >> d.poseBias;
    if (fs["headTurnW"].isReal()) fs["headTurnW"] >> d.headTurnW;
    if (fs["headPoseEnabled"].isInt()) {
        int pe = 1;
        fs["headPoseEnabled"] >> pe;
        d.headPoseEnabled = (pe != 0);
    }

    auto slopesOk = [](float xl, float xr, float yu, float yd) {
        return std::isfinite(xl) && std::isfinite(xr) && std::isfinite(yu) && std::isfinite(yd)
            && xl != 0.f && xr != 0.f && yu != 0.f && yd != 0.f;
    };
    if (d.eyeValid && !slopesOk(d.eyeXL, d.eyeXR, d.eyeYU, d.eyeYD)) d.eyeValid = false;
    if (d.headValid && !slopesOk(d.headXL, d.headXR, d.headYU, d.headYD)) d.headValid = false;
    if (!d.eyeValid && !d.headValid) return false;
    calib_ = d;
    if (d.eyeValid) {
        eyeCenterRef_ = d.eyeCenter;
        eyeCenterRefInit_ = true;
        smoothGaze_ = cv::Point2f(GazeTracker::kKeyCenterX, GazeTracker::kKeyCenterY);
    }
    if (d.headValid) {
        // 恢复标定时的头部参考点/结构偏置，保证原始头动坐标与标定样本一致
        headRef_ = d.headRef;
        poseBias_ = d.poseBias;
        headRefInit_ = true;
        poseBiasInit_ = true;
        smoothHead_ = cv::Point2f(GazeTracker::kKeyCenterX, GazeTracker::kKeyCenterY);
    }
    return true;
}

// 在眼窗内找瞳孔。
// 旧实现的三个坑：①全局 equalizeHist 把虹膜和眼线的对比压平；②整块 ROI 暗像素质心，
// 眉毛/眼线/镜框被算进去质心就跑；③戴眼镜时高光把瞳孔切成两半。
// 现在：CLAHE → 去高光 → Otsu → 连通域按面积/长宽比/填充率筛，再按上一帧位置选。
bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi,
                           const cv::Point2f& prior, bool hasPrior,
                           cv::Point2f& pupilOut, float& confOut)
{
    confOut = 0.f;
    cv::Rect roi = eyeRoi & cv::Rect(0, 0, gray.cols, gray.rows);
    if (roi.width < 10 || roi.height < 10) return false;

    // 排除上方 22%（眉毛/睫毛比瞳孔还暗，会把质心带跑）
    cv::Rect inner(roi.x, roi.y + roi.height * 22 / 100,
                   roi.width, std::max(8, roi.height * 78 / 100));
    inner &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (inner.width < 10 || inner.height < 8) return false;

    cv::Mat eye = gray(inner).clone();

    // 局部对比度归一化：全局直方图均衡会把瞳孔与眼线的对比抹平
    cv::Ptr<cv::CLAHE> clahe = cv::createCLAHE(2.5, cv::Size(4, 4));
    clahe->apply(eye, eye);

    // 去高光：眼球/眼镜的反光斑会把暗区切开，用中值填掉
    cv::Mat bright;
    cv::threshold(eye, bright, 240, 255, cv::THRESH_BINARY);
    if (cv::countNonZero(bright) > 0) {
        cv::Mat med;
        cv::medianBlur(eye, med, 5);
        med.copyTo(eye, bright);
    }
    cv::GaussianBlur(eye, eye, cv::Size(3, 3), 0);

    cv::Mat bin;
    cv::threshold(eye, bin, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::morphologyEx(bin, bin, cv::MORPH_OPEN, kernel);
    cv::morphologyEx(bin, bin, cv::MORPH_CLOSE, kernel);

    const double area = (double)(bin.rows * bin.cols);
    const double darkRatio = cv::countNonZero(bin) / area;
    // 暗像素太少没瞳孔；太多说明阈值把整只眼都判暗了（闭眼/全黑），不可信
    if (darkRatio < 0.015 || darkRatio > 0.60) return false;

    cv::Mat labels, stats, cents;
    int nLab = cv::connectedComponentsWithStats(bin, labels, stats, cents, 8, CV_32S);
    if (nLab <= 1) return false;

    // 两轮筛选：先严格（高置信），失败再把面积/长宽比/填充率放宽一轮（低置信）。
    // 目的：戴眼镜、光照差时不再"整帧丢掉眼通道"，而是给一个弱信号让置信度加权去处理。
    int best = -1;
    float confScale = 1.f;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
        const double minA = area * ((pass == 0) ? 0.010 : 0.004);
        const double maxA = area * ((pass == 0) ? 0.35 : 0.50);
        const double arLo = (pass == 0) ? 0.35 : 0.22;
        const double arHi = (pass == 0) ? 2.60 : 3.40;
        const double minF = (pass == 0) ? 0.45 : 0.28;
        double bestScore = -1.0;
        for (int i = 1; i < nLab; ++i) {
            const double a = stats.at<int>(i, cv::CC_STAT_AREA);
            const double w = stats.at<int>(i, cv::CC_STAT_WIDTH);
            const double h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
            if (a < minA || a > maxA) continue;   // 太小是噪点，太大是整只眼/阴影
            if (w < 3 || h < 3) continue;
            const double ar = w / h;
            if (ar < arLo || ar > arHi) continue; // 眉毛/眼线/镜框是细长条
            const double fill = a / (w * h);      // 填充率：虹膜接近圆 → 高
            if (fill < minF) continue;

            double score = fill * std::sqrt(a);   // 又圆又大（虹膜约占眼窗 8%~25%）
            if (hasPrior) {
                const double px = prior.x - inner.x, py = prior.y - inner.y;
                const double d = std::hypot(cents.at<double>(i, 0) - px,
                                            cents.at<double>(i, 1) - py);
                score *= (d < 0.6 * bin.cols) ? 1.5 : 0.5;    // 跟上上一帧，不跟着眉毛跳
            }
            if (score > bestScore) { bestScore = score; best = i; }
        }
        if (best >= 0) confScale = (pass == 0) ? 1.0f : 0.55f;
    }
    if (best < 0) return false;

    // 亚像素质心：连通域质心只有像素级，视线会随每帧阈值边界抖 1~2px。
    // 在连通域内按“越暗权重越大”再做一次灰度加权质心，位置更平滑、更细。
    {
        cv::Rect bb(stats.at<int>(best, cv::CC_STAT_LEFT),
                    stats.at<int>(best, cv::CC_STAT_TOP),
                    stats.at<int>(best, cv::CC_STAT_WIDTH),
                    stats.at<int>(best, cv::CC_STAT_HEIGHT));
        bb &= cv::Rect(0, 0, eye.cols, eye.rows);
        double sw = 0.0, swx = 0.0, swy = 0.0;
        for (int y = bb.y; y < bb.y + bb.height; ++y) {
            const int* lp = labels.ptr<int>(y);
            const unsigned char* ep = eye.ptr<unsigned char>(y);
            for (int x = bb.x; x < bb.x + bb.width; ++x) {
                if (lp[x] != best) continue;
                const double w = 255.0 - (double)ep[x];
                if (w <= 0.0) continue;
                sw += w;
                swx += w * (double)x;
                swy += w * (double)y;
            }
        }
        if (sw > 1.0) {
            pupilOut = cv::Point2f((float)(inner.x + swx / sw), (float)(inner.y + swy / sw));
        } else {
            pupilOut = cv::Point2f((float)(inner.x + cents.at<double>(best, 0)),
                                   (float)(inner.y + cents.at<double>(best, 1)));
        }
    }

    const double bw = std::max(1.0, (double)stats.at<int>(best, cv::CC_STAT_WIDTH));
    const double bh = std::max(1.0, (double)stats.at<int>(best, cv::CC_STAT_HEIGHT));
    const double fillB = stats.at<int>(best, cv::CC_STAT_AREA) / (bw * bh);
    confOut = (float)std::max(0.15, std::min(1.0, (fillB - 0.40) / 0.45)) * confScale;
    return true;
}

// 头部通道：
//   平移项 = (脸框中心 - 中立位) / 脸宽   —— 信号强、噪声小，是主力
//   转角项 = -(眼中点相对脸框中心的偏移 - 结构偏置) / 脸宽
//           转头向右 -> 脸框（可见面部贴图的包围盒）相对眼睛整体右移 -> 取负后为正
// 两项各自自动量程后按 0.7 / 0.3 加权（转角项只有脸宽的百分之几，信噪比低于平移项）
cv::Point2f GazeTracker::estimateHead(const TrackResult& r, bool& poseFresh, cv::Point2f& rawOut)
{
    poseFresh = false;
    // 已标定或处于头相位标定时冻结中立位，保证头动幅度可测、可复用
    const bool freezeRef = calib_.headValid || calibFreezeRef_;
    // 标定后的头部特征合成方式固定（TURN/P 只在重新标定后生效），否则改权重会让映射失准
    const bool useStoredHeadConfig = calib_.headValid && !isCalibrating();
    const float featTurnW = useStoredHeadConfig ? calib_.headTurnW : turnW_;
    const bool featPoseOn = useStoredHeadConfig ? calib_.headPoseEnabled : poseEnabled_;
    const float fw = (float)std::max(1, r.faceBox.width);
    const float fh = (float)std::max(1, r.faceBox.height);
    const float cx = r.faceBox.x + r.faceBox.width * 0.5f;
    const float cy = r.faceBox.y + r.faceBox.height * 0.5f;

    // ---- 平移项 ----
    if (!headRefInit_) { headRef_ = {cx, cy}; headRefInit_ = true; headRefN_ = 0; }
    if (!freezeRef) {
        // 中立位：启动/按 C 后的前 2s 快速收敛到脸框均值（防第一帧误检框），
        // 之后半衰期约 10s —— 按住不动时几乎不跟（1s 凝视选格不受影响），
        // 松开头以后控制量会自动慢慢回中
        float refRate = (headRefN_++ < 60) ? 0.05f : 0.0035f;
        headRef_ = headRef_ * (1.f - refRate) + cv::Point2f(cx, cy) * refRate;
    }
    float tx = (cx - headRef_.x) / fw;
    float ty = (cy - headRef_.y) / fh;

    // ---- 转角项 ----
    float px = 0.f, py = 0.f;
    if (featPoseOn && r.eyes.size() >= 2) {
        // 取最宽的两只眼（假检出通常更小），并要求它们大致在同一水平线上
        const EyeInfo* best[2] = {nullptr, nullptr};
        for (const auto& e : r.eyes) {
            if (!best[0] || e.box.width > best[0]->box.width) { best[1] = best[0]; best[0] = &e; }
            else if (!best[1] || e.box.width > best[1]->box.width) { best[1] = &e; }
        }
        const float y0 = best[0]->box.y + best[0]->box.height * 0.5f;
        const float y1 = best[1]->box.y + best[1]->box.height * 0.5f;
        if (std::fabs(y0 - y1) < 0.35f * fh) {
            const float mx0 = best[0]->box.x + best[0]->box.width * 0.5f;
            const float mx1 = best[1]->box.x + best[1]->box.width * 0.5f;
            cv::Point2f rel((mx0 + mx1) * 0.5f - cx, (y0 + y1) * 0.5f - cy);
            rel.x /= fw; rel.y /= fh;

            if (!poseBiasInit_) { poseBias_ = rel; poseBiasInit_ = true; poseBiasN_ = 0; }
            if (!freezeRef) {
                // 同样先快速收敛（前 40 个有效样本），再按半衰期约 46s 慢速跟随：
                // 既跟得上距离/光照带来的框形变化，又不会把一次故意的转头当成"正前方"
                float rate = (poseBiasN_++ < 40) ? 0.05f : 0.0005f;
                poseBias_ = poseBias_ * (1.f - rate) + rel * rate;
            }

            // 镜像视图：转头向右 = 脸框相对眼睛右移 = rel.x 变小，取负号 -> 向右为正
            lastPose_ = cv::Point2f(-(rel.x - poseBias_.x), -(rel.y - poseBias_.y));
            framesNoPose_ = 0;
            poseFresh = true;
        }
    }
    if (!poseFresh && ++framesNoPose_ > 15)
        lastPose_ *= 0.85f;   // 长时间没姿态就慢慢回零，避免卡在旧方向上
    px = featPoseOn ? lastPose_.x : 0.f;
    py = featPoseOn ? lastPose_.y : 0.f;

    // 未量程的原始头动：标定和调试都看这一份
    cv::Point2f headRaw((1.f - featTurnW) * tx + featTurnW * px,
                        (1.f - featTurnW) * ty + featTurnW * py);
    rawOut = headRaw;
    rawHead_ = headRaw;

    // 已标定：直接映射到键盘归一化坐标（中心键5为 (0,-0.25)）
    if (calib_.headValid) {
        cv::Point2f mapped = mapToKeypad(headRaw, calib_.headCenter,
                                         calib_.headXL, calib_.headXR,
                                         calib_.headYU, calib_.headYD);
        mapped.x = clamp01(mapped.x);
        mapped.y = clamp01(mapped.y);
        smoothHead_ = smoothHead_ * 0.55f + mapped * 0.45f;
        return smoothHead_;
    }

    // 未标定：沿用自动量程
    tx = autoRange(tx, extTx_, 0.10f);
    ty = autoRange(ty, extTy_, 0.10f);
    px = autoRange(px, extPx_, 0.006f);
    py = autoRange(py, extPy_, 0.006f);

    cv::Point2f head((1.f - featTurnW) * tx + featTurnW * px,
                     (1.f - featTurnW) * ty + featTurnW * py);
    smoothHead_ = smoothHead_ * 0.55f + head * 0.45f;
    return smoothHead_;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    cv::Mat grayRaw;
    cv::cvtColor(frame, grayRaw, cv::COLOR_BGR2GRAY);
    cv::Mat gray;
    cv::equalizeHist(grayRaw, gray);   // 只给人脸/人眼级联用，瞳孔检测走 grayRaw

    // 判断最终输出是否使用"键盘归一化坐标"（由有效标定通道决定）
    const bool keyMode =
        (mode_ == ControlMode::EyeOnly  && calib_.eyeValid) ||
        (mode_ == ControlMode::HeadOnly && calib_.headValid) ||
        (mode_ == ControlMode::Fused    && (calib_.eyeValid || calib_.headValid));

    // ---------- 任务2：人脸检测 ----------
    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) {
        // 降级再试一次：小脸/光线差时召回率能好一些
        faceCascade_.detectMultiScale(gray, faces, 1.05, 3, 0, cv::Size(60, 60));
    }
    if (faces.empty()) {
        // 丢脸：保持上次输出，调用方靠 faceFound 决定是否选格
        ++framesNoFace_;
        lastFaceValid_ = false;
        lastPupilOk_[0] = lastPupilOk_[1] = false;
        if (framesNoFace_ > 4) eyeWinInit_ = false;   // 长时间丢脸后重新用脸框定位眼窗
        res.keyCoords = keyMode;
        res.gazeEye = smoothGaze_;
        res.gazeHead = smoothHead_;
        res.rawEye = rawEye_;
        res.rawHead = rawHead_;
        res.pupilConf = pupilConf_;
        res.gaze = lastCtl_;
        return res;
    }
    framesNoFace_ = 0;

    // 多张脸时优先选与上一帧重叠最多/位置最近的那张，其次选最大的，
    // 避免偶尔出现的背景假脸把人脸框抢走。
    int bestFace = 0;
    if (lastFaceValid_) {
        double bestScore = -1.0;
        for (int i = 0; i < (int)faces.size(); ++i) {
            cv::Rect inter = faces[i] & lastFaceBox_;
            const double interA = std::max(0, inter.area());
            const double unionA = std::max(1.0, (double)faces[i].area() + lastFaceBox_.area() - interA);
            const double iou = interA / unionA;
            const double areaRatio = (double)faces[i].area() / std::max(1, lastFaceBox_.area());
            const double score = iou * 2.0 + std::min(areaRatio, 1.5) * 0.15;
            if (score > bestScore) { bestScore = score; bestFace = i; }
        }
    } else {
        int bestArea = -1;
        for (int i = 0; i < (int)faces.size(); ++i) {
            const int a = faces[i].area();
            if (a > bestArea) { bestArea = a; bestFace = i; }
        }
    }
    cv::Rect det = faces[bestFace];
    if (lastFaceValid_) {
        // 脸框比检测框稳，能明显压低头通道的逐帧抖动；同时保留足够跟随速度
        cv::Rect& p = lastFaceBox_;
        det.x = cvRound(det.x * 0.62 + p.x * 0.38);
        det.y = cvRound(det.y * 0.62 + p.y * 0.38);
        det.width  = cvRound(det.width  * 0.62 + p.width  * 0.38);
        det.height = cvRound(det.height * 0.62 + p.height * 0.38);
        det &= cv::Rect(0, 0, frame.cols, frame.rows);
    }
    lastFaceBox_ = det;
    lastFaceValid_ = true;
    res.faceFound = true;
    res.faceBox = det;

    // ---------- 任务3：人眼检测（只用来微调眼窗位置，不当归一化基准） ----------
    cv::Rect upper(res.faceBox.x, res.faceBox.y,
                   res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
                                 cv::Size(std::max(10, res.faceBox.width / 12),
                                          std::max(10, res.faceBox.height / 14)));
    // 所有 Haar 眼框保留在 res.eyes 里用于画框/调试；另外挑出尺寸/位置合理的候选，
    // 只有这些候选才允许成对微调眼窗（眉毛、镜框、背景误检不会抢眼窗）。
    std::vector<cv::Rect> eyeCand;
    for (auto& e : eyes) {
        cv::Rect box = e + cv::Point(upper.x, upper.y);
        EyeInfo info;
        info.box = box;
        res.eyes.push_back(info);

        if (box.width  < 0.06f * res.faceBox.width || box.width  > 0.30f * res.faceBox.width) continue;
        if (box.height < 0.025f * res.faceBox.height || box.height > 0.25f * res.faceBox.height) continue;
        const float ecx = box.x + box.width * 0.5f;
        const float ecy = box.y + box.height * 0.5f;
        if (ecx < res.faceBox.x + 0.10f * res.faceBox.width ||
            ecx > res.faceBox.x + 0.90f * res.faceBox.width) continue;
        if (ecy < res.faceBox.y + 0.16f * res.faceBox.height ||
            ecy > res.faceBox.y + 0.55f * res.faceBox.height) continue;
        const float aspect = (float)box.width / (float)std::max(1, box.height);
        if (aspect < 0.8f || aspect > 5.5f) continue;
        eyeCand.push_back(box);
    }

    // ---------- 任务4a：眼通道 ----------
    // 特征 = 瞳孔在"固定眼窗"内的归一化偏移。
    // 眼窗锚点主要由人脸框决定（不会被瞳孔带走），Haar 眼框只做辅助微调；
    // 检测到成对且可信的眼睛时提高微调权重，脸转/头动时眼窗跟得更准。
    const float fw = (float)std::max(1, res.faceBox.width);
    const float fh = (float)std::max(1, res.faceBox.height);
    const float winW = std::max(14.f, fw * 0.34f);
    const float winH = std::max(12.f, fw * 0.22f);

    cv::Point2f haar[2];
    bool haveHaar = false;
    if (eyeCand.size() >= 2) {
        // 在所有候选里挑一对最像左右眼的：水平分开、高度接近、关于脸中轴对称
        float bestCost = 1e9f;
        for (int i = 0; i < (int)eyeCand.size(); ++i) {
            for (int j = i + 1; j < (int)eyeCand.size(); ++j) {
                cv::Rect a = eyeCand[i], b = eyeCand[j];
                if (a.x > b.x) std::swap(a, b);
                const float ax = a.x + a.width * 0.5f, ay = a.y + a.height * 0.5f;
                const float bx = b.x + b.width * 0.5f, by = b.y + b.height * 0.5f;
                const float dx = bx - ax;
                if (dx < 0.20f * fw || dx > 0.75f * fw) continue;
                if (std::fabs(by - ay) > 0.22f * fh) continue;
                const float midx = (ax + bx) * 0.5f;
                if (std::fabs(midx - (res.faceBox.x + fw * 0.5f)) > 0.15f * fw) continue;
                // 期望眼位：左眼在脸宽 32% 处，右眼 68% 处，纵向 40%
                const float exL = res.faceBox.x + 0.32f * fw, eyL = res.faceBox.y + 0.40f * fh;
                const float exR = res.faceBox.x + 0.68f * fw, eyR = res.faceBox.y + 0.40f * fh;
                const float cost = std::hypot(ax - exL, ay - eyL)
                                 + std::hypot(bx - exR, by - eyR);
                if (cost < bestCost) {
                    bestCost = cost;
                    haar[0] = cv::Point2f(ax, ay);
                    haar[1] = cv::Point2f(bx, by);
                    haveHaar = true;
                }
            }
        }
    }

    cv::Point2f anchor[2];
    anchor[0] = cv::Point2f(res.faceBox.x + 0.32f * fw, res.faceBox.y + 0.40f * fh);
    anchor[1] = cv::Point2f(res.faceBox.x + 0.68f * fw, res.faceBox.y + 0.40f * fh);
    if (haveHaar) {
        // 眼框只做低权重微调，主要仍由脸框定位：眼窗中心同时是瞳孔偏移的参考，
        // 跟 Haar 框太紧会把检测框的抖动带进视线信号。
        for (int i = 0; i < 2; ++i) anchor[i] = anchor[i] * 0.82f + haar[i] * 0.18f;
    }

    if (!eyeWinInit_) {
        eyeWinCenter_[0] = anchor[0];
        eyeWinCenter_[1] = anchor[1];
        eyeWinInit_ = true;
    } else {
        for (int i = 0; i < 2; ++i)
            eyeWinCenter_[i] = eyeWinCenter_[i] * 0.86f + anchor[i] * 0.14f;
    }

    float nxArr[2] = {0.f, 0.f}, nyArr[2] = {0.f, 0.f}, confArr[2] = {0.f, 0.f};
    bool okArr[2] = {false, false};
    for (int i = 0; i < 2; ++i) {
        cv::Rect win(cvRound(eyeWinCenter_[i].x - winW * 0.5f),
                     cvRound(eyeWinCenter_[i].y - winH * 0.5f),
                     cvRound(winW), cvRound(winH));

        cv::Point2f pupil;
        float conf = 0.f;
        bool found = findPupil(grayRaw, win, lastPupil_[i], lastPupilOk_[i], pupil, conf);
        if (!found) {
            // 眼窗稍微偏了（例如头转得快）时，放大一圈再找一次；置信度打折
            const float bw = winW * 1.30f, bh = winH * 1.30f;
            cv::Rect big(cvRound(eyeWinCenter_[i].x - bw * 0.5f),
                         cvRound(eyeWinCenter_[i].y - bh * 0.5f),
                         cvRound(bw), cvRound(bh));
            if (findPupil(grayRaw, big, lastPupil_[i], lastPupilOk_[i], pupil, conf)) {
                conf *= 0.85f;
                found = true;
            }
        }
        if (!found) { lastPupilOk_[i] = false; continue; }

        // 突然跳半只眼宽基本是误检（眉毛/眼角/镜框），丢掉
        const bool jump = lastPupilOk_[i] &&
            std::hypot(pupil.x - lastPupil_[i].x, pupil.y - lastPupil_[i].y) > 0.35f * winW;
        const float nx = (pupil.x - eyeWinCenter_[i].x) / (winW * 0.5f);
        const float ny = (pupil.y - eyeWinCenter_[i].y) / (winH * 0.5f);
        if (!jump && std::fabs(nx) < 1.2f && std::fabs(ny) < 1.2f) {
            nxArr[i] = nx; nyArr[i] = ny; confArr[i] = conf;
            okArr[i] = true;
            lastPupil_[i] = pupil;
            lastPupilOk_[i] = true;

            // 把瞳孔挂到最近的 Haar 眼框上（只为画框/调试）
            EyeInfo* best = nullptr;
            float bd = 1e9f;
            for (auto& e : res.eyes) {
                const float d = std::fabs(e.box.x + e.box.width * 0.5f - pupil.x);
                if (d < bd) { bd = d; best = &e; }
            }
            if (best && bd < winW) { best->hasPupil = true; best->pupil = pupil; }
        } else {
            lastPupilOk_[i] = false;
        }
    }

    // 双眼一致性：正常情况下左右眼在各自眼窗里的归一化位置应该接近。
    // 若两眼突然差得离谱，多半是其中一只瞳孔检到了眉毛/镜框反光，丢掉低置信度那只。
    if (okArr[0] && okArr[1] &&
        (std::fabs(nxArr[0] - nxArr[1]) > 0.70f || std::fabs(nyArr[0] - nyArr[1]) > 0.60f)) {
        const int drop = (confArr[0] >= confArr[1]) ? 1 : 0;
        okArr[drop] = false;
        lastPupilOk_[drop] = false;
    }

    float wsum = 0.f, nxSum = 0.f, nySum = 0.f;
    int n = 0;
    for (int i = 0; i < 2; ++i) {
        if (!okArr[i]) continue;
        wsum += confArr[i];
        nxSum += nxArr[i] * confArr[i];
        nySum += nyArr[i] * confArr[i];
        ++n;
    }
    pupilConf_ = (n > 0 && wsum > 1e-6f) ? wsum / n : 0.f;
    res.pupilConf = pupilConf_;

    if (n > 0) {
        framesLostEyes_ = 0;
        cv::Point2f raw(nxSum / wsum, nySum / wsum);
        raw.x = std::max(-1.5f, std::min(1.5f, raw.x));
        raw.y = std::max(-1.5f, std::min(1.5f, raw.y));
        // 单帧突跳（≈误检）直接不用：真实眼球转动一帧内动不了这里的量
        if (eyeRawInit_ && std::hypot(raw.x - rawEye_.x, raw.y - rawEye_.y) > 0.60f)
            raw = rawEye_;
        eyeRawInit_ = true;
        rawEye_ = raw;   // 标定/调试用的原始值

        if (calib_.eyeValid) {
            // 标定后直接用固定映射，不再让 eyeCenterRef_ 慢慢漂移，否则盯着同一个键
            // 看久了中心会被拉过去、光标自己往中间跑。
            cv::Point2f mapped = mapToKeypad(rawEye_, calib_.eyeCenter,
                                             calib_.eyeXL, calib_.eyeXR,
                                             calib_.eyeYU, calib_.eyeYD);
            mapped.x = clamp01(mapped.x);
            mapped.y = clamp01(mapped.y);
            smoothGaze_ = smoothGaze_ * 0.65f + mapped * 0.35f;
        } else {
            // 未标定：沿用自适应零位 + P90 量程
            if (!eyeCenterRefInit_) { eyeCenterRef_ = raw; eyeCenterRefInit_ = true; eyeRefN_ = 0; }
            else {
                const bool near = std::fabs(raw.x - eyeCenterRef_.x) < 0.25f &&
                                  std::fabs(raw.y - eyeCenterRef_.y) < 0.25f;
                // 启动/重取零位后先快速收敛（约 1 秒），之后靠近时小步跟随、远离时只留微量泄漏
                const float rate = (eyeRefN_ < 60) ? 0.12f : (near ? 0.04f : 0.004f);
                eyeCenterRef_ = eyeCenterRef_ * (1.f - rate) + raw * rate;
                ++eyeRefN_;
            }
            const cv::Point2f d = raw - eyeCenterRef_;

            if (pupilConf_ > 0.25f) {
                eyeMagX_.push_back(std::fabs(d.x));
                eyeMagY_.push_back(std::fabs(d.y));
                if (eyeMagX_.size() > 300) eyeMagX_.erase(eyeMagX_.begin());
                if (eyeMagY_.size() > 300) eyeMagY_.erase(eyeMagY_.begin());
            }
            const float tSx = std::max(0.15f, percentile90(eyeMagX_) * 1.10f);
            const float tSy = std::max(0.15f, percentile90(eyeMagY_) * 1.10f);
            auto slew = [](float& g, float t) { g += (t - g) * ((t < g) ? 0.25f : 0.01f); };
            slew(eyeScaleX_, tSx);
            slew(eyeScaleY_, tSy);
            const float ex = std::max(-1.f, std::min(1.f, d.x / eyeScaleX_));
            const float ey = std::max(-1.f, std::min(1.f, d.y / eyeScaleY_));
            // 眼动信号本身很小，输出多用历史压一压单帧抖动
            smoothGaze_ = smoothGaze_ * 0.65f + cv::Point2f(ex, ey) * 0.35f;
        }
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.9f;
    }
    res.rawEye = rawEye_;
    res.gazeEye = smoothGaze_;

    // ---------- 几何变化检测：换坐姿 / 折叠角度变了 ----------
    // 脸宽 ~ 相机到人的距离；眼中点相对脸心的纵向比例 ~ 相机俯仰（折叠角度）。
    // 两者都只由人脸框推导（稳定），变化持续十几帧就判定换了几何：
    // 把当前姿态直接当新零位，量程重新自适应；之后 90 帧冷却，避免来回触发。
    {
        const float eyeMidY = 0.5f * (eyeWinCenter_[0].y + eyeWinCenter_[1].y);
        const float pitch = (eyeMidY - (res.faceBox.y + fh * 0.5f)) / fh;
        if (geoCooldown_ > 0) --geoCooldown_;
        // 瞳孔都不可靠时不判几何，否则会把误检当成人换位置
        if (pupilConf_ < 0.30f) { geoMismatch_ = 0; if (geoInit_) { geoRefW_ = fw; geoRefPitch_ = pitch; } }
        else if (!geoInit_) {
            geoRefW_ = fw; geoRefPitch_ = pitch; geoInit_ = true;
        } else {
            const bool far  = std::fabs(fw - geoRefW_) / std::max(1.f, geoRefW_) > 0.15f;
            const bool tilt = std::fabs(pitch - geoRefPitch_) > 0.08f;
            if ((far || tilt) && geoCooldown_ == 0) { if (geoMismatch_ < 200) ++geoMismatch_; }
            else if (geoMismatch_ > 0) --geoMismatch_;

            if (geoMismatch_ > 20) {
                geoRefW_ = fw; geoRefPitch_ = pitch; geoMismatch_ = 0;
                geoCooldown_ = 300;   // 10 秒内不再重复触发
                if (!calibrationValid()) {
                    // 未标定：沿用自动重取零位 + 自动量程
                    eyeCenterRef_ = rawEye_; eyeCenterRefInit_ = true; eyeRefN_ = 0;
                    headRefInit_ = false;
                    poseBiasInit_ = false;
                    eyeMagX_.clear(); eyeMagY_.clear();   // 量程重新自适应
                    magX_.clear();    magY_.clear();      // 总增益窗口也重来
                    res.geoRecentered = true;
                }
                // 已标定时不自动改标定：转头/俯仰看边缘键也会让脸宽和俯仰比例变化，
                // 若把它们当成换坐姿而重置零位，会在凝视选键过程中把标定慢慢带偏；
                // 真换坐姿/位置时由用户按 C 显式重取零位。
            } else if (!far && !tilt) {
                // 稳定时慢速跟随，容忍自然的轻微前后/俯仰漂移
                geoRefW_ = geoRefW_ * 0.99f + fw * 0.01f;
                geoRefPitch_ = geoRefPitch_ * 0.99f + pitch * 0.01f;
            }
        }
    }

    // ---------- 任务4b：头通道 ----------
    bool poseFresh = false;
    cv::Point2f headRaw(0.f, 0.f);
    res.gazeHead = estimateHead(res, poseFresh, headRaw);
    res.poseFresh = poseFresh;
    res.rawHead = headRaw;

    // ---------- 引导式标定采集：眼/头原始值都算完之后推进 ----------
    updateCalibration(rawEye_, headRaw, n > 0, true);

    // ---------- 任务4c：融合 ----------
    // 未标定：沿用旧逻辑（两条通道归一化后相加，再由自适应增益兜底）。
    // 已标定：每条通道已映射到同一个键盘坐标系，已标定通道做加权平均即可；
    // 只有一路标定时只用那一路，避免把旧坐标系和键盘坐标混在一起。
    cv::Point2f ctl;
    res.eyeWeight = res.headWeight = 0.f;
    switch (mode_) {
    case ControlMode::EyeOnly:
        ctl = res.gazeEye;
        res.eyeWeight = 1.f;
        break;
    case ControlMode::HeadOnly:
        ctl = res.gazeHead;
        res.headWeight = 1.f;
        break;
    case ControlMode::Fused:
    default: {
        const bool eC = calib_.eyeValid;
        const bool hC = calib_.headValid;
        if (!eC && !hC) {
            // 眼通道按瞳孔置信度降权：眼睛检不准的那几帧自动让位给头部参考
            float we = kEyeWeight * std::min(1.f, res.pupilConf / 0.35f);
            float wh = kHeadWeight * headGain_;
            res.eyeWeight = we;
            res.headWeight = wh;
            ctl = cv::Point2f(we * res.gazeEye.x + wh * res.gazeHead.x,
                              we * res.gazeEye.y + wh * res.gazeHead.y);
        } else {
            float we = eC ? kEyeWeight * std::min(1.f, res.pupilConf / 0.35f) : 0.f;
            float wh = hC ? kHeadWeight * headGain_ : 0.f;
            float sum = we + wh;
            if (sum <= 1e-4f) {
                if (eC) we = 1.f;
                else if (hC) wh = 1.f;
                sum = we + wh;
            }
            if (sum > 1e-4f) {
                res.eyeWeight = we / sum;
                res.headWeight = wh / sum;
                ctl = cv::Point2f((we * res.gazeEye.x + wh * res.gazeHead.x) / sum,
                                  (we * res.gazeEye.y + wh * res.gazeHead.y) / sum);
            } else {
                ctl = cv::Point2f(kKeyCenterX, kKeyCenterY);
            }
        }
        break;
    }
    }
    ctl.x = clamp01(ctl.x);
    ctl.y = clamp01(ctl.y);

    // ---------- 任务4d：自适应增益（只用于未标定的旧坐标模式） ----------
    // 标定后键中心/边界是固定的，再做 P90 自适应会让瞄准范围随使用历史漂移。
    if (!keyMode) {
        if (std::fabs(ctl.x) > 0.05f) magX_.push_back(std::fabs(ctl.x));
        if (std::fabs(ctl.y) > 0.05f) magY_.push_back(std::fabs(ctl.y));
        if (magX_.size() > 360) magX_.erase(magX_.begin());
        if (magY_.size() > 360) magY_.erase(magY_.begin());

        float tx = 0.85f / std::max(percentile90(magX_), 0.18f);
        float ty = 0.85f / std::max(percentile90(magY_), 0.18f);
        tx = std::min(tx, 4.5f);
        ty = std::min(ty, 4.5f);
        // 快降慢升：信号变大立刻降增益（不放大突跳），变小则慢慢升（不放大抖动）
        auto slew = [](float& g, float t) { g += (t - g) * ((t < g) ? 0.25f : 0.02f); };
        slew(autoGainX_, tx);
        slew(autoGainY_, ty);
        ctl.x = clamp01(ctl.x * autoGainX_);
        ctl.y = clamp01(ctl.y * autoGainY_);
    }

    lastCtl_ = ctl;
    res.gaze = ctl;
    res.keyCoords = keyMode;
    return res;
}
