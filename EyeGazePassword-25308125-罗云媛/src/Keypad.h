// Keypad.h —— 九宫格键盘：布局、数字排布（可乱序）、绘制
#pragma once
#include <opencv2/opencv.hpp>
#include <array>
#include <random>
#include <string>

class Keypad {
public:
    double ratio = 0.70;                 // 键盘边长占画面短边的比例
    std::array<int, 9> digitAt{{1, 2, 3, 4, 5, 6, 7, 8, 9}};   // cell -> digit

    void layout(const cv::Size& frame) {
        int side = (int)(std::min(frame.width, frame.height) * ratio);
        cv::Point c(frame.width / 2, frame.height / 2);
        box_ = cv::Rect(c.x - side / 2, c.y - side / 2, side, side);
    }
    const cv::Rect& box() const { return box_; }
    cv::Rect cellRect(int cell) const {
        int w = box_.width / 3, h = box_.height / 3;
        return cv::Rect(box_.x + (cell % 3) * w, box_.y + (cell / 3) * h, w, h);
    }
    int cellAt(const cv::Point& p) const {
        if (!box_.contains(p)) return -1;
        int c = (p.x - box_.x) / (box_.width / 3), r = (p.y - box_.y) / (box_.height / 3);
        return std::min(r, 2) * 3 + std::min(c, 2);
    }
    int digitOf(int cell) const { return (cell >= 0 && cell < 9) ? digitAt[cell] : -1; }
    // 防肩窥：随机打乱数字位置，每次调用得到新排列
    void scramble(std::mt19937& rng) { std::shuffle(digitAt.begin(), digitAt.end(), rng); }
    void restore() { digitAt = {{1, 2, 3, 4, 5, 6, 7, 8, 9}}; }
    bool isDefaultLayout() const {
        for (int k = 0; k < 9; k++) if (digitAt[k] != k + 1) return false;
        return true;
    }

    // candidate: 当前凝视格；progress: 进度；flashCell: 刚选中的格；target: 标定目标格（-1 无）
    void draw(cv::Mat& canvas, int candidate, float progress, int flashCell, int target = -1, bool candidateArmed = false) const {
        static const cv::Scalar base(40, 40, 40), cand(60, 200, 60), hit(0, 220, 255), tgt(255, 120, 0);
        for (int k = 0; k < 9; k++) {
            cv::Rect r = cellRect(k);
            cv::Scalar col = base;
            if (k == flashCell) col = hit;
            else if (k == target) col = tgt;
            else if (k == candidate) col = candidateArmed ? cv::Scalar(230, 160, 40) : cand;
            cv::Mat roi = canvas(r);
            cv::Mat overlay(r.size(), canvas.type(), col);
            cv::addWeighted(roi, 0.55, overlay, 0.45, 0, roi);
            cv::rectangle(canvas, r, cv::Scalar(255, 255, 255), 2);
            std::string t = std::to_string(digitAt[k]);
            int fs = r.height / 2;
            int bl;
            cv::Size ts = cv::getTextSize(t, cv::FONT_HERSHEY_SIMPLEX, fs / 60.0, 3, &bl);
            cv::Point org(r.x + (r.width - ts.width) / 2, r.y + (r.height + ts.height) / 2);
            cv::putText(canvas, t, org, cv::FONT_HERSHEY_SIMPLEX, fs / 60.0, cv::Scalar(255, 255, 255), 3, cv::LINE_AA);
            if (k == target) {   // 标定目标画十字
                cv::Point c(r.x + r.width / 2, r.y + r.height / 2);
                cv::line(canvas, {c.x - 20, c.y}, {c.x + 20, c.y}, cv::Scalar(0, 0, 255), 3);
                cv::line(canvas, {c.x, c.y - 20}, {c.x, c.y + 20}, cv::Scalar(0, 0, 255), 3);
            }
            if (k == candidate && progress > 0.f) {
                cv::Rect bar(r.x + 4, r.y + 4, (int)((r.width - 8) * progress), 10);
                cv::rectangle(canvas, bar, cv::Scalar(0, 255, 255), -1);
            }
        }
    }

private:
    cv::Rect box_;
};
