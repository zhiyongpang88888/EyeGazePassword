#pragma once
#pragma once
#include <opencv2/opencv.hpp>
#include <opencv2/objdetect.hpp>
#include <string>
#include <vector>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <iostream>

enum class ControlMode {
    Fused = 0,
    EyeOnly = 1,
    HeadOnly = 2
};

struct EyeInfo {
    cv::Rect box;
    bool hasPupil = false;
    cv::Point pupil{ 0, 0 };
};

struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;

    cv::Point2f rawEye{ 0.f, 0.f };
    cv::Point2f rawHead{ 0.f, 0.f };

    cv::Point2f gazeEye{ 0.f, 0.f };
    cv::Point2f gazeHead{ 0.f, 0.f };
    cv::Point2f gaze{ 0.f, 0.f };

    bool poseFresh = false;
};

struct CalibData {
    bool eyeValid = false;
    bool headValid = false;

    cv::Point2f eyeCenter{ 0.f, 0.f };
    cv::Point2f eyeScale{ 1.f, 1.f };

    cv::Point2f headCenter{ 0.f, 0.f };
    cv::Point2f headScale{ 1.f, 1.f };
};

class GazeTracker {
public:
    GazeTracker() = default;

    bool load(const std::string& cascadeDir) {
        std::string faceXml = cascadeDir + "/haarcascade_frontalface_alt2.xml";
        std::string eyeXml = cascadeDir + "/haarcascade_eye.xml";

        if (!std::ifstream(faceXml).good()) return false;
        if (!std::ifstream(eyeXml).good())  return false;

        if (!faceCascade_.load(faceXml)) return false;
        if (!eyeCascade_.load(eyeXml))   return false;

        loaded_ = true;
        return true;
    }

    TrackResult process(const cv::Mat& frame) {
        TrackResult tr;
        if (!loaded_ || frame.empty()) return tr;

        cv::Mat gray;
        if (frame.channels() == 3)
            cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
        else
            gray = frame.clone();

        cv::equalizeHist(gray, gray);

        std::vector<cv::Rect> faces;
        faceCascade_.detectMultiScale(
            gray, faces, 1.1, 4, 0,
            cv::Size(std::max(60, gray.cols / 12), std::max(60, gray.rows / 12))
        );

        if (faces.empty()) {
            if (!calibrating_) {
                smoothHead_ = cv::Point2f(0.f, 0.f);
            }
            return tr;
        }

        // 选择最大人脸
        cv::Rect face = faces[0];
        for (const auto& r : faces) {
            if (r.area() > face.area()) face = r;
        }

        tr.faceFound = true;
        tr.faceBox = face;
        tr.poseFresh = true;

        // 眼睛检测（取人脸上半部分）
        cv::Rect upperFace(face.x, face.y,
            face.width, (int)(face.height * 0.58f));
        upperFace &= cv::Rect(0, 0, gray.cols, gray.rows);

        std::vector<cv::Rect> eyeRects;
        if (upperFace.width > 10 && upperFace.height > 10) {
            cv::Mat faceRoi = gray(upperFace);
            eyeCascade_.detectMultiScale(
                faceRoi, eyeRects, 1.1, 5, 0,
                cv::Size(std::max(14, face.width / 10),
                    std::max(14, face.height / 10))
            );
        }

        // 最多保留 2 只眼睛，按面积/位置排序
        std::sort(eyeRects.begin(), eyeRects.end(),
            [](const cv::Rect& a, const cv::Rect& b) { return a.x < b.x; });
        if (eyeRects.size() > 2) eyeRects.resize(2);

        cv::Point2f pupilSum(0.f, 0.f);
        int pupilCount = 0;

        for (const auto& er : eyeRects) {
            EyeInfo info;
            info.box = cv::Rect(er.x + upperFace.x, er.y + upperFace.y,
                er.width, er.height);

            cv::Rect safeBox = info.box & cv::Rect(0, 0, gray.cols, gray.rows);
            if (safeBox.width > 6 && safeBox.height > 6) {
                cv::Mat eyeRoi = gray(safeBox);
                cv::Mat inv;
                cv::threshold(eyeRoi, inv, 0, 255,
                    cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

                // 去掉边界边框影响
                inv.rowRange(0, inv.rows / 5).setTo(0);
                inv.rowRange(inv.rows * 4 / 5, inv.rows).setTo(0);
                inv.colRange(0, inv.cols / 5).setTo(0);
                inv.colRange(inv.cols * 4 / 5, inv.cols).setTo(0);

                cv::Moments m = cv::moments(inv, true);
                if (m.m00 > 5.0) {
                    int px = (int)(m.m10 / m.m00);
                    int py = (int)(m.m01 / m.m00);
                    info.hasPupil = true;
                    info.pupil = cv::Point(safeBox.x + px, safeBox.y + py);
                    pupilSum += cv::Point2f((float)info.pupil.x, (float)info.pupil.y);
                    ++pupilCount;
                }
            }
            tr.eyes.push_back(info);
        }

        // 计算眼睛相对偏移 rawEye
        if (pupilCount > 0) {
            cv::Point2f avgPupil = pupilSum * (1.0f / pupilCount);
            cv::Point2f faceCenter(face.x + face.width * 0.5f,
                face.y + face.height * 0.5f);
            cv::Point2f eyeBoxCenter(faceCenter.x, face.y + face.height * 0.36f);

            float rx = (avgPupil.x - eyeBoxCenter.x) / (face.width * 0.22f);
            float ry = (avgPupil.y - eyeBoxCenter.y) / (face.height * 0.14f);

            rx = std::max(-1.0f, std::min(1.0f, rx));
            ry = std::max(-1.0f, std::min(1.0f, ry));

            if (pupilCount == 1) {
                // 单眼时平滑一下，减少抖动
                tr.rawEye.x = lastRawEye_.x * 0.7f + rx * 0.3f;
                tr.rawEye.y = lastRawEye_.y * 0.7f + ry * 0.3f;
            }
            else {
                tr.rawEye.x = rx;
                tr.rawEye.y = ry;
            }
            lastRawEye_ = tr.rawEye;
        }
        else {
            // 这一帧没找到瞳孔时，保持上一帧，不要突然归零乱跳
            tr.rawEye = lastRawEye_;
        }


        // 计算头部相对偏移 rawHead
        {
            cv::Point2f faceCenter(face.x + face.width * 0.5f,
                face.y + face.height * 0.5f);

            if (!headInited_) {
                lastFaceCenter_ = faceCenter;
                lastFaceWidth_ = (float)face.width;
                headInited_ = true;
            }

            // 自动量程：相对画面中心
            if (!calib_.headValid) {
                float hx = (faceCenter.x - frame.cols * 0.5f) / (frame.cols * 0.25f);
                float hy = (faceCenter.y - frame.rows * 0.5f) / (frame.rows * 0.25f);
                tr.rawHead.x = std::max(-1.0f, std::min(1.0f, hx));
                tr.rawHead.y = std::max(-1.0f, std::min(1.0f, hy));
            }
            else {
                tr.rawHead.x = std::max(-1.0f, std::min(1.0f,
                    (faceCenter.x - calib_.headCenter.x) / std::max(0.01f, calib_.headScale.x)));
                tr.rawHead.y = std::max(-1.0f, std::min(1.0f,
                    (faceCenter.y - calib_.headCenter.y) / std::max(0.01f, calib_.headScale.y)));
            }

            lastFaceCenter_ = faceCenter;
            lastFaceWidth_ = (float)face.width;
        }

        // 应用眼睛标定
        if (calib_.eyeValid) {
            tr.gazeEye.x = (tr.rawEye.x - calib_.eyeCenter.x) / std::max(0.01f, calib_.eyeScale.x);
            tr.gazeEye.y = (tr.rawEye.y - calib_.eyeCenter.y) / std::max(0.01f, calib_.eyeScale.y);
        }
        else {
            tr.gazeEye = tr.rawEye;
        }

        // 应用头部标定
        if (poseEnabled_) {
            if (calib_.headValid) {
                tr.gazeHead.x = (tr.rawHead.x - calib_.headCenter.x) / std::max(0.01f, calib_.headScale.x);
                tr.gazeHead.y = (tr.rawHead.y - calib_.headCenter.y) / std::max(0.01f, calib_.headScale.y);
            }
            else {
                tr.gazeHead = tr.rawHead;
            }
        }
        else {
            tr.gazeHead = cv::Point2f(0.f, 0.f);
        }

        tr.gazeEye.x = std::max(-1.0f, std::min(1.0f, tr.gazeEye.x));
        tr.gazeEye.y = std::max(-1.0f, std::min(1.0f, tr.gazeEye.y));
        tr.gazeHead.x = std::max(-1.0f, std::min(1.0f, tr.gazeHead.x));
        tr.gazeHead.y = std::max(-1.0f, std::min(1.0f, tr.gazeHead.y));

        // 融合 / 单眼 / 单头
        switch (controlMode_) {
        case ControlMode::EyeOnly:
            tr.gaze = tr.gazeEye;
            break;
        case ControlMode::HeadOnly:
            tr.gaze = tr.gazeHead;
            break;
        case ControlMode::Fused:
        default:
            tr.gaze.x = 0.65f * tr.gazeEye.x + 0.35f * tr.gazeHead.x;
            tr.gaze.y = 0.65f * tr.gazeEye.y + 0.35f * tr.gazeHead.y;
            break;
        }

        tr.gaze.x = std::max(-1.0f, std::min(1.0f, tr.gaze.x));
        tr.gaze.y = std::max(-1.0f, std::min(1.0f, tr.gaze.y));

        // 标定状态机推进
        if (calibrating_) {
            updateCalibration(tr);
        }

        return tr;
    }

    // ---------- 标定相关 ----------
    void startCalibration() {
        calibrating_ = true;
        calibHeadPhase_ = false;
        calibStep_ = 0;
        calibFrame_ = 0;
        calibFinishedPending_ = false;
        calibLastEyeOk_ = false;
        calibLastHeadOk_ = false;
        eyeSamples_.clear();
        headSamples_.clear();
        tempEye_.assign(5, cv::Point2f(0, 0));
        tempHead_.assign(5, cv::Point2f(0, 0));
        eyeAccum_.assign(5, cv::Point2f(0, 0));
        headAccum_.assign(5, cv::Point2f(0, 0));
        eyeCount_.assign(5, 0);
        headCount_.assign(5, 0);
    }

    void cancelCalibration() {
        calibrating_ = false;
    }

    bool isCalibrating() const { return calibrating_; }

    bool consumeCalibFinished() {
        if (calibFinishedPending_) {
            calibFinishedPending_ = false;
            return true;
        }
        return false;
    }

    bool calibLastEyeOk() const { return calibLastEyeOk_; }
    bool calibLastHeadOk() const { return calibLastHeadOk_; }

    int calibTotal() const { return 10; }
    int calibStep() const { return calibStep_; }
    bool calibHeadPhase() const { return calibHeadPhase_; }

    bool calibPreparing() const {
        return calibFrame_ < kPrepareFrames;
    }

    float calibProgress() const {
        if (calibFrame_ <= kPrepareFrames) return 0.f;
        int sampleFrames = calibFrame_ - kPrepareFrames;
        return std::min(1.0f, (float)sampleFrames / (float)kSampleFrames);
    }

    void calibTargetCell(int& r, int& c) const {
        static const int rows[5] = { 1, 1, 1, 0, 2 };
        static const int cols[5] = { 1, 0, 2, 1, 1 };
        int s = std::max(0, std::min(4, calibStep_));
        r = rows[s];
        c = cols[s];
    }

    void clearCalibration() {
        calib_ = CalibData();
    }

    void recenterCalibration() {
        if (calib_.eyeValid) {
            calib_.eyeCenter = lastRawEye_;
        }
        if (calib_.headValid) {
            calib_.headCenter = lastRawHead_;
        }
    }

    bool loadCalibration(const std::string& path) {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        if (!fs.isOpened()) return false;

        CalibData cd;
        cd.eyeValid = (int)fs["eyeValid"] != 0;
        cd.headValid = (int)fs["headValid"] != 0;

        auto readPt = [&](const char* name, cv::Point2f& out) {
            cv::FileNode n = fs[name];
            if (!n.empty() && n.isSeq() && n.size() == 2) {
                out.x = (float)n[0];
                out.y = (float)n[1];
            }
            };
        readPt("eyeCenter", cd.eyeCenter);
        readPt("eyeScale", cd.eyeScale);
        readPt("headCenter", cd.headCenter);
        readPt("headScale", cd.headScale);

        calib_ = cd;
        return true;
    }

    bool saveCalibration(const std::string& path) const {
        cv::FileStorage fs(path, cv::FileStorage::WRITE);
        if (!fs.isOpened()) return false;

        fs << "eyeValid" << (int)calib_.eyeValid;
        fs << "headValid" << (int)calib_.headValid;

        auto writePt = [&](const char* name, const cv::Point2f& p) {
            fs << name << "[" << p.x << p.y << "]";
            };
        writePt("eyeCenter", calib_.eyeCenter);
        writePt("eyeScale", calib_.eyeScale);
        writePt("headCenter", calib_.headCenter);
        writePt("headScale", calib_.headScale);
        return true;
    }

    const CalibData& calibration() const { return calib_; }
    bool calibrationValid() const { return calib_.eyeValid || calib_.headValid; }
    bool hasEyeCalibration() const { return calib_.eyeValid; }
    bool hasHeadCalibration() const { return calib_.headValid; }

    ControlMode controlMode() const { return controlMode_; }
    void setControlMode(ControlMode m) { controlMode_ = m; }

    bool poseEnabled() const { return poseEnabled_; }
    void setPoseEnabled(bool en) { poseEnabled_ = en; }

private:
    static constexpr int kPrepareFrames = 20;
    static constexpr int kSampleFrames = 45;

    void updateCalibration(const TrackResult& tr) {
        if (!tr.faceFound) {
            ++calibFrame_;
            return;
        }

        if (calibFrame_ >= kPrepareFrames) {
            if (!calibHeadPhase_) {
                if (tr.eyes.size() >= 2 || tr.rawEye != cv::Point2f(0, 0)) {
                    eyeAccum_[calibStep_] += tr.rawEye;
                    eyeCount_[calibStep_]++;
                }
            }
            else {
                headAccum_[calibStep_] += tr.rawHead;
                headCount_[calibStep_]++;
            }
        }

        ++calibFrame_;

        if (calibFrame_ >= kPrepareFrames + kSampleFrames) {
            if (!calibHeadPhase_) {
                if (eyeCount_[calibStep_] > 0)
                    tempEye_[calibStep_] = eyeAccum_[calibStep_] / (float)eyeCount_[calibStep_];
            }
            else {
                if (headCount_[calibStep_] > 0)
                    tempHead_[calibStep_] = headAccum_[calibStep_] / (float)headCount_[calibStep_];
            }

            calibFrame_ = 0;
            ++calibStep_;

            if (calibStep_ >= 5) {
                if (!calibHeadPhase_) {
                    // 眼睛 5 点完成，计算中心与量程
                    calibLastEyeOk_ = computeCalib(tempEye_,
                        calib_.eyeCenter,
                        calib_.eyeScale);
                    calib_.eyeValid = calibLastEyeOk_;
                    calibHeadPhase_ = true;
                    calibStep_ = 0;
                }
                else {
                    calibLastHeadOk_ = computeCalib(tempHead_,
                        calib_.headCenter,
                        calib_.headScale);
                    calib_.headValid = calibLastHeadOk_;
                    calibrating_ = false;
                    calibFinishedPending_ = true;
                }
            }
        }
    }

    // 根据 5 点：0=中，1=左，2=右，3=上，4=下，求中心与缩放
    bool computeCalib(const std::vector<cv::Point2f>& pts,
        cv::Point2f& center, cv::Point2f& scale) const {
        cv::Point2f c = pts[0];
        cv::Point2f left = pts[1];
        cv::Point2f right = pts[2];
        cv::Point2f up = pts[3];
        cv::Point2f down = pts[4];

        float sx1 = std::fabs(right.x - c.x);
        float sx2 = std::fabs(c.x - left.x);
        float sy1 = std::fabs(down.y - c.y);
        float sy2 = std::fabs(c.y - up.y);

        float sx = (sx1 + sx2) * 0.5f;
        float sy = (sy1 + sy2) * 0.5f;

        if (sx < 0.02f || sy < 0.02f) return false;

        center = c;
        scale = cv::Point2f(sx, sy);
        return true;
    }

    bool loaded_ = false;
    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    ControlMode controlMode_ = ControlMode::Fused;
    bool poseEnabled_ = true;

    CalibData calib_;

    bool calibrating_ = false;
    bool calibHeadPhase_ = false;
    int calibStep_ = 0;
    int calibFrame_ = 0;
    bool calibFinishedPending_ = false;
    bool calibLastEyeOk_ = false;
    bool calibLastHeadOk_ = false;

    std::vector<cv::Point2f> eyeSamples_, headSamples_;
    std::vector<cv::Point2f> tempEye_, tempHead_;
    std::vector<cv::Point2f> eyeAccum_, headAccum_;
    std::vector<int> eyeCount_, headCount_;

    bool headInited_ = false;
    cv::Point2f lastFaceCenter_{ 0.f, 0.f };
    float lastFaceWidth_ = 0.f;

    cv::Point2f smoothHead_{ 0.f, 0.f };
    cv::Point2f lastRawEye_{ 0.f, 0.f };
    cv::Point2f lastRawHead_{ 0.f, 0.f };
};