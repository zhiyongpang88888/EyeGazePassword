#include "../src/EyeSignalSelector.h"
#include "../src/EyeCalibrationAnalysis.h"
#include <limits>
#include "../src/PupilLocator.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static void fillCalibration(std::vector<cv::Point2f> (&points)[5], float noise = 0.0005f, bool reverse = false)
{
    const cv::Point2f centers[] = {{0.1f,0.2f},{0.08f,0.2f},{0.125f,0.2f},{0.1f,0.17f},{0.1f,0.225f}};
    for (int point = 0; point < 5; ++point) {
        points[point].clear();
        for (int sample = 0; sample < 40; ++sample) {
            cv::Point2f value = centers[point] + cv::Point2f(sample % 2 ? noise : -noise, sample % 2 ? -noise : noise);
            if (reverse) value = -value;
            points[point].push_back(value);
        }
    }
}

int main() {
    const cv::Rect face(0, 0, 200, 100);
    EyeInfo left, right;
    left.box = cv::Rect(20, 20, 40, 20);
    left.pupil = cv::Point2f(48.f, 30.f); // normalized x = +0.4
    left.hasPupil = true;
    right.box = cv::Rect(140, 20, 40, 20);
    right.pupil = cv::Point2f(152.f, 30.f); // normalized x = -0.4
    right.hasPupil = true;
    std::vector<EyeInfo> eyes{left, right};
    auto both = selectEyeSignal(eyes, face, EyeInputMode::Both);
    require(both.count == 2 && std::fabs(both.raw.x) < 0.001f, "opposite eye signals should average to zero");
    auto one = selectEyeSignal(eyes, face, EyeInputMode::ScreenLeft);
    require(one.count == 1 && std::fabs(one.raw.x - 0.4f) < 0.001f, "left source should keep its independent signal");
    one = selectEyeSignal(eyes, face, EyeInputMode::ScreenRight);
    require(one.count == 1 && std::fabs(one.raw.x + 0.4f) < 0.001f, "right source should keep its independent signal");
    eyes[0].hasPupil = false;
    one = selectEyeSignal(eyes, face, EyeInputMode::ScreenLeft);
    require(one.count == 0, "missing selected eye must not silently switch to the other eye");
    require(selectEyeSignal(eyes, face, EyeInputMode::Both).count == 1, "both mode should accept one available side");
    eyes[0] = left;
    EyeInfo duplicate = left;
    duplicate.box = cv::Rect(30, 24, 20, 10);
    eyes.push_back(duplicate);
    require(selectEyeSignal(eyes, face, EyeInputMode::Both).count == 2, "duplicate boxes must not increase a side's weight");
    require(selectEyeSignal({}, face, EyeInputMode::Both).count == 0, "empty detection must have no signal");
    require(selectEyeSignal(eyes, cv::Rect(), EyeInputMode::Both).count == 0, "invalid face must have no signal");
    std::cout << "Eye signal checks passed (8 cases).\n";
    std::vector<cv::Point2f> points[5];
    fillCalibration(points);
    auto quality = analyzeEyeCalibration(points);
    require(quality.ok && quality.scale.x < 0.08f && quality.scale.y < 0.08f,
            "small but separable signals should calibrate below the old fixed floor");
    require(quality.sign.x == 1.f && quality.sign.y == 1.f, "normal directions must keep positive polarity");
    fillCalibration(points, 0.01f);
    require(!analyzeEyeCalibration(points).ok, "noisy data must not pass merely because its range is large");
    fillCalibration(points);
    points[2] = points[1];
    require(!analyzeEyeCalibration(points).ok, "overlapping left/right targets must fail");
    fillCalibration(points);
    points[4].resize(14);
    require(!analyzeEyeCalibration(points).ok, "undersampled target must fail");
    fillCalibration(points, 0.0005f, true);
    quality = analyzeEyeCalibration(points);
    require(quality.ok && quality.sign.x == -1.f && quality.sign.y == -1.f,
            "reversed measurable directions must be corrected by calibration");
    fillCalibration(points);
    for (auto& point : points) for (auto& sample : point) sample = cv::Point2f(0.1f, 0.2f);
    require(!analyzeEyeCalibration(points).ok, "no directional signal must fail");
    fillCalibration(points);
    points[0][0].x = std::numeric_limits<float>::quiet_NaN();
    require(!analyzeEyeCalibration(points).ok, "non-finite samples must fail");
    fillCalibration(points);
    for (auto& sample : points[1]) sample.x = 0.095f;
    require(!analyzeEyeCalibration(points).ok, "one extremely weak direction must not be hidden by the other");
    std::cout << "Small-motion calibration checks passed (9 cases).\n";
    auto makeEye = [](int pupilX, bool reflection) {
        cv::Mat eye(50, 100, CV_8UC1, cv::Scalar(160));
        cv::ellipse(eye, {50,28}, {40,15}, 0, 0, 360, cv::Scalar(220), cv::FILLED);
        cv::line(eye, {2,8}, {98,8}, cv::Scalar(5), 3); // eyelash / upper frame
        cv::line(eye, {1,0}, {1,49}, cv::Scalar(5), 2); // border frame
        cv::circle(eye, {pupilX,28}, 7, cv::Scalar(15), cv::FILLED);
        cv::circle(eye, {20,24}, 2, cv::Scalar(5), cv::FILLED); // small dark distractor
        if (reflection) cv::circle(eye, {pupilX,28}, 2, cv::Scalar(250), cv::FILLED);
        return eye;
    };
    for (int x : {38, 50, 62}) {
        const auto pupil = locatePupilComponent(makeEye(x, false));
        require(pupil.valid && std::fabs(pupil.center.x - x) < 2.f && std::fabs(pupil.center.y - 28.f) < 2.f,
                "pupil localization must follow movement without averaging frame and distractors");
    }
    const auto reflection = locatePupilComponent(makeEye(50, true));
    require(reflection.valid && cv::norm(reflection.center - cv::Point2f(50,28)) < 2.f,
            "symmetric reflection should not move the estimated center");
    require(!locatePupilComponent(cv::Mat(50,100,CV_8UC1,cv::Scalar(200))).valid, "blank region must not produce a pupil");
    require(!locatePupilComponent(cv::Mat(50,100,CV_8UC1,cv::Scalar(0))).valid, "fully dark region must not produce a pupil");
    require(!locatePupilComponent(cv::Mat()).valid, "empty pupil image must fail");
    require(!locatePupilComponent(cv::Mat(5,5,CV_8UC1,cv::Scalar(200))).valid, "undersized eye region must fail");
    std::cout << "Pupil component checks passed (8 synthetic cases).\n";
}
