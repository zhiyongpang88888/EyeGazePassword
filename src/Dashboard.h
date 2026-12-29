#pragma once
#include <opencv2/opencv.hpp>
#include <algorithm>
#include <cmath>
#include <string>

// Data supplied by the caller. All text should use OpenCV Hershey-compatible
// characters. A cell value of 0 means "no target".
struct DashboardState {
    int cell = 0;
    double progress = 0;
    int calibrationTarget = 0;
    std::string header1, header2, header3;
    std::string footer1, footer2;
};

namespace dashboard {
constexpr int width = 960;
constexpr int height = 600;
constexpr int headerHeight = 100;
constexpr int footerHeight = 80;
constexpr int gridX = 548;
constexpr int gridY = 112;
constexpr int cellSize = 132;

inline cv::Rect cellRect(int digit) {
    if (digit < 1 || digit > 9) return {};
    const int index = digit - 1;
    return cv::Rect(gridX + (index % 3) * cellSize,
                    gridY + (index / 3) * cellSize, cellSize, cellSize);
}

// Fit a single line without spilling into the neighboring UI areas.
inline void textLine(cv::Mat& canvas, std::string text, cv::Point origin,
                     int maxWidth, cv::Scalar color, double scale = 0.55, int thickness = 1) {
    int baseline = 0;
    if (text.empty() || maxWidth <= 0) return;
    while (scale > 0.36 && cv::getTextSize(text, cv::FONT_HERSHEY_SIMPLEX, scale, thickness, &baseline).width > maxWidth)
        scale -= 0.03;
    if (cv::getTextSize(text, cv::FONT_HERSHEY_SIMPLEX, scale, thickness, &baseline).width > maxWidth) {
        while (!text.empty() && cv::getTextSize(text + "...", cv::FONT_HERSHEY_SIMPLEX, scale, thickness, &baseline).width > maxWidth)
            text.pop_back();
        text += "...";
    }
    cv::putText(canvas, text, origin, cv::FONT_HERSHEY_SIMPLEX, scale, color, thickness, cv::LINE_AA);
}
} // namespace dashboard

// 960x600 layout: reserved status strip at top, preview and 3x3 grid in
// separate panels, reserved status strip at bottom. The input image is never
// modified. Preview scaling preserves aspect ratio and stays within its panel.
inline cv::Mat renderDashboard(const cv::Mat& frame, const DashboardState& state) {
    using namespace dashboard;
    cv::Mat canvas(height, width, CV_8UC3, cv::Scalar(24, 25, 29));
    cv::rectangle(canvas, cv::Rect(0, 0, width, headerHeight), cv::Scalar(34, 35, 40), cv::FILLED);
    cv::rectangle(canvas, cv::Rect(0, height-footerHeight, width, footerHeight), cv::Scalar(34, 35, 40), cv::FILLED);

    const cv::Rect preview(16, 112, 500, 396);
    cv::rectangle(canvas, preview, cv::Scalar(10, 10, 10), cv::FILLED);
    if (!frame.empty() && frame.cols > 0 && frame.rows > 0) {
        cv::Mat src, eightBit;
        if (frame.depth() == CV_8U) eightBit = frame;
        else frame.convertTo(eightBit, CV_MAKETYPE(CV_8U, frame.channels()));
        if (eightBit.channels() == 3) src = eightBit;
        else if (eightBit.channels() == 1) cv::cvtColor(eightBit, src, cv::COLOR_GRAY2BGR);
        else if (eightBit.channels() == 4) cv::cvtColor(eightBit, src, cv::COLOR_BGRA2BGR);
        if (!src.empty()) {
            const double factor = std::min(preview.width / double(src.cols), preview.height / double(src.rows));
            const int w = std::max(1, std::min(preview.width, int(std::lround(src.cols * factor))));
            const int h = std::max(1, std::min(preview.height, int(std::lround(src.rows * factor))));
            const cv::Rect dst(preview.x + (preview.width-w)/2, preview.y + (preview.height-h)/2, w, h);
            cv::resize(src, canvas(dst), dst.size(), 0, 0, factor < 1 ? cv::INTER_AREA : cv::INTER_LINEAR);
        }
    }
    cv::rectangle(canvas, preview, cv::Scalar(80, 82, 90), 1);

    for (int digit = 1; digit <= 9; ++digit) {
        const cv::Rect cell = cellRect(digit);
        const bool active = state.cell == digit;
        cv::rectangle(canvas, cell, active ? cv::Scalar(55, 145, 55) : cv::Scalar(64, 65, 72), cv::FILLED);
        cv::rectangle(canvas, cell, cv::Scalar(130, 130, 138), 1);
        if (active) {
            const double p = std::isfinite(state.progress) ? std::max(0.0, std::min(1.0, state.progress)) : 0.0;
            const int barWidth = int(std::lround((cell.width - 16) * p));
            if (barWidth > 0) cv::rectangle(canvas, cv::Rect(cell.x+8, cell.y+8, barWidth, 6), cv::Scalar(0, 235, 255), cv::FILLED);
        }
        const std::string label(1, char('0' + digit));
        int baseline = 0;
        const auto textSize = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 2.0, 3, &baseline);
        const cv::Point textPos(cell.x + (cell.width-textSize.width)/2,
                                cell.y + (cell.height+textSize.height)/2);
        cv::putText(canvas, label, textPos, cv::FONT_HERSHEY_SIMPLEX, 2.0,
                    cv::Scalar(245, 245, 245), 3, cv::LINE_AA);
        if (digit == state.calibrationTarget)
            cv::rectangle(canvas, cv::Rect(cell.x+3, cell.y+3, cell.width-6, cell.height-6), cv::Scalar(0, 230, 255), 4);
    }
    textLine(canvas, state.header1, cv::Point(16, 25), width-32, cv::Scalar(245,245,245), 0.6, 1);
    textLine(canvas, state.header2, cv::Point(16, 52), width-32, cv::Scalar(210,210,210));
    textLine(canvas, state.header3, cv::Point(16, 79), width-32, cv::Scalar(80,225,255));
    textLine(canvas, state.footer1, cv::Point(16, 548), width-32, cv::Scalar(245,245,245), 0.65, 2);
    textLine(canvas, state.footer2, cv::Point(16, 578), width-32, cv::Scalar(80,225,255), 0.6, 1);
    return canvas;
}
