#pragma once
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

struct PupilLocation {
    bool valid = false;
    cv::Point2f center{0.f, 0.f};
    cv::Mat mask; // 与传入眼部图大小一致，仅保留所选连通域
    float score = 0.f;
};

// 候选区域启发式，不是医学或高精度眼动仪模型。失败时明确返回无测量。
inline PupilLocation locatePupilComponent(const cv::Mat& eye)
{
    PupilLocation result;
    if (eye.empty() || eye.type() != CV_8UC1 || eye.cols < 16 || eye.rows < 12) return result;
    const cv::Rect search(eye.cols / 12, eye.rows / 4,
                          eye.cols - 2 * (eye.cols / 12), eye.rows * 7 / 10);
    if (search.width < 8 || search.height < 8) return result;
    cv::Mat blur;
    cv::GaussianBlur(eye(search), blur, cv::Size(3, 3), 0);
    cv::Mat otsuMask;
    const double otsu = cv::threshold(blur, otsuMask, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    for (double factor : {0.65, 0.82, 1.0}) {
        cv::Mat bin, labels, stats, centers;
        cv::threshold(blur, bin, otsu * factor, 255, cv::THRESH_BINARY_INV);
        cv::morphologyEx(bin, bin, cv::MORPH_OPEN,
                        cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3)));
        const int count = cv::connectedComponentsWithStats(bin, labels, stats, centers);
        for (int component = 1; component < count; ++component) {
            const int x = stats.at<int>(component, cv::CC_STAT_LEFT);
            const int y = stats.at<int>(component, cv::CC_STAT_TOP);
            const int width = stats.at<int>(component, cv::CC_STAT_WIDTH);
            const int height = stats.at<int>(component, cv::CC_STAT_HEIGHT);
            const int area = stats.at<int>(component, cv::CC_STAT_AREA);
            // 剔除与边界相连的眼镜框/阴影、细长眼睑、过大暗区和极小噪点。
            if (x <= 0 || y <= 0 || x + width >= bin.cols || y + height >= bin.rows
                || area < std::max(6., search.area() * 0.008) || area > search.area() * 0.35
                || width < 3 || height < 3) continue;
            const float aspect = static_cast<float>(width) / height;
            if (aspect < 0.4f || aspect > 2.4f || area < width * height * 0.35f) continue;
            cv::Mat componentMask = labels == component;
            cv::Mat ring;
            cv::dilate(componentMask, ring, cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7)));
            ring.setTo(0, componentMask);
            if (cv::countNonZero(ring) < 6) continue;
            const double contrast = cv::mean(blur, ring)[0] - cv::mean(blur, componentMask)[0];
            if (contrast < 8.) continue;
            const float cx = static_cast<float>(centers.at<double>(component, 0));
            const float cy = static_cast<float>(centers.at<double>(component, 1));
            const float centerPrior = 1.f - 0.4f * std::fabs(cx / bin.cols - 0.5f);
            const float roundness = std::min(aspect, 1.f / aspect);
            const float score = static_cast<float>(contrast * std::sqrt(static_cast<double>(area))) * centerPrior * roundness;
            if (score <= result.score) continue;
            result.valid = true;
            result.score = score;
            result.center = cv::Point2f(search.x + cx, search.y + cy);
            result.mask = cv::Mat::zeros(eye.size(), CV_8U);
            componentMask.copyTo(result.mask(search));
        }
    }
    return result;
}
