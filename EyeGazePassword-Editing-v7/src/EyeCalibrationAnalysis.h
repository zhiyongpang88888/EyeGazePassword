#pragma once
#include <opencv2/core.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// 工程启发式：用方向间信号与方向内抖动比较，仍须真人验证。
struct EyeCalibrationAnalysis {
    bool ok = false;
    std::string message = "not tested";
    cv::Point2f center{0.f, 0.f}, scale{0.f, 0.f}, sign{1.f, 1.f};
    cv::Point2f median[5], noise[5];
};

inline float calibrationMedian(std::vector<float> values)
{
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) * 0.5f;
}

inline EyeCalibrationAnalysis analyzeEyeCalibration(const std::vector<cv::Point2f> (&points)[5])
{
    EyeCalibrationAnalysis a;
    const char* directions[] = {"CENTER", "LEFT", "RIGHT", "UP", "DOWN"};
    for (int i = 0; i < 5; ++i) {
        if (points[i].size() < 15) {
            a.message = std::string("few samples at ") + directions[i];
            return a;
        }
        std::vector<float> xs, ys;
        for (const auto& sample : points[i]) {
            if (!std::isfinite(sample.x) || !std::isfinite(sample.y)) {
                a.message = "invalid samples";
                return a;
            }
            xs.push_back(sample.x); ys.push_back(sample.y);
        }
        a.median[i] = cv::Point2f(calibrationMedian(xs), calibrationMedian(ys));
        for (auto& value : xs) value = std::fabs(value - a.median[i].x);
        for (auto& value : ys) value = std::fabs(value - a.median[i].y);
        // MAD 对少量眨眼/异常帧较稳健；下限防止量化后出现“零噪声”。
        a.noise[i] = cv::Point2f(std::max(0.001f, 1.4826f * calibrationMedian(xs)),
                                 std::max(0.001f, 1.4826f * calibrationMedian(ys)));
    }
    a.center = a.median[0];
    const float delta[4] = {a.median[1].x - a.center.x, a.median[2].x - a.center.x,
                           a.median[3].y - a.center.y, a.median[4].y - a.center.y};
    a.scale = cv::Point2f(std::max(std::fabs(delta[0]), std::fabs(delta[1])),
                           std::max(std::fabs(delta[2]), std::fabs(delta[3])));
    for (int axis = 0; axis < 2; ++axis) {
        const float first = delta[axis * 2], second = delta[axis * 2 + 1];
        const std::string label = axis ? "Y" : "X";
        if (first * second >= 0.f) {
            a.message = label + " directions overlap"; return a;
        }
        float noise = axis ? a.noise[0].y : a.noise[0].x;
        for (int i = 1; i <= 2; ++i) {
            const int point = axis * 2 + i;
            noise = std::max(noise, axis ? a.noise[point].y : a.noise[point].x);
        }
        const float smaller = std::min(std::fabs(first), std::fabs(second));
        if (smaller < std::max(0.004f, 4.f * noise)) {
            a.message = label + " signal close to jitter"; return a;
        }
        if (smaller < 0.45f * std::max(std::fabs(first), std::fabs(second))) {
            a.message = label + " one side too weak"; return a;
        }
    }
    // 左/上应映射为负，右/下为正；用实际标定方向确定极性。
    a.sign = cv::Point2f(delta[1] > 0.f ? 1.f : -1.f, delta[3] > 0.f ? 1.f : -1.f);
    a.ok = true;
    a.message = "OK (small-motion)";
    return a;
}
