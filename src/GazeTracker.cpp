#include "GazeTracker.h"
#include "EyePosition.h"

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

bool GazeTracker::findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi, cv::Point2f& pupilOut)
{
    return findDarkEyeCenter(gray, eyeRoi, pupilOut);
}

bool GazeTracker::recenter()
{
    if (!hasCurrentGaze_) return false;
    center_ = rawGaze_;
    smoothGaze_ = cv::Point2f(0.f, 0.f);
    extX_ = extY_ = 0.12f;
    return true;
}

TrackResult GazeTracker::process(const cv::Mat& frame)
{
    TrackResult res;
    hasCurrentGaze_ = false;
    validEyes_ = 0;
    rawUsable_ = false;
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::equalizeHist(gray, gray);
    const double now = cv::getTickCount() / cv::getTickFrequency();

    // ---------- 任务2：人脸检测 ----------
    std::vector<cv::Rect> faces;
    faceCascade_.detectMultiScale(gray, faces, 1.1, 5, 0, cv::Size(80, 80));
    if (faces.empty()) {
        if (faceLostSince_ == 0) faceLostSince_ = now;
        if (now - faceLostSince_ >= 1.0) {
            lastEyeTime_[0] = lastEyeTime_[1] = lastPairTime_ = 0;
            eyeReferenceLocked_ = false;
        }
        return res;
    }
    faceLostSince_ = 0;

    res.faceFound = true;
    res.faceBox = *std::max_element(faces.begin(), faces.end(), [](const cv::Rect& a, const cv::Rect& b) { return a.area() < b.area(); });

    // ---------- 任务3：人眼检测 ----------
    // 眼睛一般在人脸的上半部分，缩小搜索范围可以提速+降误检
    cv::Rect upper(res.faceBox.x, res.faceBox.y,
                   res.faceBox.width, res.faceBox.height * 55 / 100);
    upper &= cv::Rect(0, 0, gray.cols, gray.rows);

    std::vector<cv::Rect> eyes;
    if (!eyeReferenceLocked_)
        eyeCascade_.detectMultiScale(gray(upper), eyes, 1.1, 4, 0,
                                     cv::Size(res.faceBox.width / 12, res.faceBox.height / 14));
    cv::Rect selected[2];
    for (const auto& e : eyes) {
        const cv::Rect abs = e + cv::Point(upper.x, upper.y);
        const int side = (abs.x + abs.width/2 < res.faceBox.x + res.faceBox.width/2) ? 0 : 1;
        if (abs.area() > selected[side].area()) selected[side] = abs;
    }
    for (int side=0; side<2; ++side) {
        if (selected[side].area() > 0) {
            const auto e = selected[side];
            const cv::Rect2f detected((e.x-res.faceBox.x)/(float)res.faceBox.width, (e.y-res.faceBox.y)/(float)res.faceBox.height,
                                      e.width/(float)res.faceBox.width, e.height/(float)res.faceBox.height);
            // Stabilize the eye box relative to the face. A box that follows
            // the iris can otherwise cancel the movement being measured.
            if (lastEyeTime_[side] > 0 && now-lastEyeTime_[side] < 1.0) {
                const auto old = lastEye_[side];
                lastEye_[side] = cv::Rect2f(old.x*0.9f+detected.x*0.1f, old.y*0.9f+detected.y*0.1f,
                                            old.width*0.9f+detected.width*0.1f, old.height*0.9f+detected.height*0.1f);
            } else lastEye_[side] = detected;
            lastEyeTime_[side] = now;
        }
        if (lastEyeTime_[side] > 0 && (eyeReferenceLocked_ || now-lastEyeTime_[side] < 1.0)) {
            const auto p = lastEye_[side];
            selected[side] = cv::Rect(res.faceBox.x + int(p.x*res.faceBox.width), res.faceBox.y + int(p.y*res.faceBox.height),
                                      int(p.width*res.faceBox.width), int(p.height*res.faceBox.height)) & upper;
        }
        if (selected[side].area() <= 0) continue;
        EyeInfo info;
        info.box = selected[side];
        info.side = side;
        info.hasPupil = findPupil(gray, info.box, info.pupil);
        res.eyes.push_back(info);
    }

    // ---------- 任务4：视线估计（简化版） ----------
    // 思路：瞳孔在眼睛框中的相对位置 ≈ 视线方向
    //   pupil 在眼框左侧  -> gaze.x < 0 （看左边）
    //   pupil 在眼框上侧  -> gaze.y < 0 （看上边）
    // 双眼结果取平均，更稳一些
    float gx = 0, gy = 0; int n = 0, lastSide = -1;
    cv::Point2f offsets[2];
    for (auto& e : res.eyes) {
        if (!e.hasPupil || e.box.width < 8) continue;
        float nx = (e.pupil.x - (e.box.x + e.box.width * 0.5f)) / (e.box.width * 0.5f);
        float ny = (e.pupil.y - (e.box.y + e.box.height * 0.5f)) / (e.box.height * 0.5f);
        gx += nx; gy += ny; ++n;
        offsets[e.side] = cv::Point2f(nx, ny);
        lastSide = e.side;
    }

    if (n > 0) {
        validEyes_ = n;
        framesLostEyes_ = 0;
        rawGaze_ = cv::Point2f(gx / n, gy / n);
        if (n == 2) {
            pairCorrection_[0] = rawGaze_ - offsets[0];
            pairCorrection_[1] = rawGaze_ - offsets[1];
            lastPairTime_ = now;
            rawUsable_ = true;
        } else if (lastSide >= 0 && lastPairTime_ > 0 && now-lastPairTime_ < 3.0) {
            // Brief loss of one eye: approximate the two-eye mean from the
            // most recently observed binocular offset. Stop after 3 seconds.
            rawGaze_ += pairCorrection_[lastSide];
            rawUsable_ = true;
        }
        hasCurrentGaze_ = true;
        cv::Point2f raw = rawGaze_ - center_;
        raw.x = std::max(-1.f, std::min(1.f, raw.x));
        raw.y = std::max(-1.f, std::min(1.f, raw.y));

        // 自动量程：跟踪各轴历史极值（每秒遗忘约 1.5%），把实际达到的
        // 范围拉伸到接近 [-1,1]，保证边缘格子够得着
        extX_ = std::max(std::fabs(raw.x), extX_ * 0.9995f);
        extY_ = std::max(std::fabs(raw.y), extY_ * 0.9995f);
        float ax = std::max(extX_, 0.12f);
        float ay = std::max(extY_, 0.12f);
        raw.x = std::max(-1.f, std::min(1.f, raw.x / ax * 0.9f));
        raw.y = std::max(-1.f, std::min(1.f, raw.y / ay * 0.9f));

        // 指数滑动平均：当前值占 40%，历史占 60%，压掉单帧瞳孔抖动
        smoothGaze_ = smoothGaze_ * 0.6f + raw * 0.4f;
    } else {
        // 眼睛偶尔丢检：短时间保持上次视线，超过 15 帧才慢慢回到中心
        if (++framesLostEyes_ > 15)
            smoothGaze_ *= 0.85f;
    }
    res.gaze = smoothGaze_;
    return res;
}
