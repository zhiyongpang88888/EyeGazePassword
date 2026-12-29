#pragma once
#include <opencv2/opencv.hpp>
#include <algorithm>
#include <cmath>
#ifdef EYE_DEBUG
#include <iostream>
#endif

// Dark iris approximation, relative to the detected eye rectangle.
// Upsampling stabilizes filtering but cannot add detail to the camera image.
inline bool findDarkEyeCenter(const cv::Mat& gray, const cv::Rect& box, cv::Point2f& out)
{
    const cv::Rect roi = box & cv::Rect(0, 0, gray.cols, gray.rows);
    if (gray.type() != CV_8UC1 || roi.width < 12 || roi.height < 8) return false;
    // Keep the left and right edges: an iris at a corner may otherwise be
    // cropped away before it has a chance to become a valid component.
    const int x0 = roi.width / 50, y0 = roi.height * 15 / 100;
    const cv::Rect inner(roi.x + x0, roi.y + y0, roi.width - 2*x0, roi.height*75/100);
    if (inner.width < 8 || inner.height < 5 || (inner & roi) != inner) return false;
    cv::Mat scaled, blurred;
    cv::resize(gray(inner), scaled, cv::Size(120, 80), 0, 0, cv::INTER_CUBIC);
    cv::GaussianBlur(scaled, blurred, cv::Size(5, 5), 0);
    double low, high;
    cv::minMaxLoc(blurred, &low, &high);
    if (high - low < 18) return false;
    cv::Mat mask;
    const double otsu = cv::threshold(blurred, mask, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);
    cv::threshold(blurred, mask, low + 0.7 * (otsu - low), 255, cv::THRESH_BINARY_INV);
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN,
        cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3,3)));
    cv::Mat labels, stats, centers;
    const int count = cv::connectedComponentsWithStats(mask, labels, stats, centers, 8);
    double best = 0; int chosen = -1;
    for (int i = 1; i < count; ++i) {
        const int area = stats.at<int>(i, cv::CC_STAT_AREA);
        const int w = stats.at<int>(i, cv::CC_STAT_WIDTH);
        const int h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        const double fraction = area / static_cast<double>(mask.total());
#ifdef EYE_DEBUG
        std::cerr << "candidate fraction=" << fraction << " w=" << w << " h=" << h << "\n";
#endif
        if (fraction < 0.012 || fraction > 0.50 || w < 3 || h < 3) continue;
        const double aspect = static_cast<double>(w) / h;
        if (aspect > 3.5 || aspect < 0.25) continue;
        const double cy = centers.at<double>(i, 1) / mask.rows;
        const double score = area * std::max(0.35, 1.0-std::abs(cy-0.5)) * std::min(1.0, 2.0/aspect);
        if (score > best) { best = score; chosen = i; }
    }
    if (chosen < 0) return false;
    out.x = inner.x + static_cast<float>(centers.at<double>(chosen, 0)*inner.width/mask.cols);
    out.y = inner.y + static_cast<float>(centers.at<double>(chosen, 1)*inner.height/mask.rows);
    return true;
}
