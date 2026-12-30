#pragma once
#pragma once
#include <opencv2/opencv.hpp>

class EmaFilter2D {
public:
    explicit EmaFilter2D(float alpha = 0.35f) : alpha_(alpha), inited_(false) {}

    void setAlpha(float a) { alpha_ = std::max(0.05f, std::min(1.0f, a)); }

    void reset() { inited_ = false; }

    cv::Point2f apply(const cv::Point2f& x) {
        if (!inited_) {
            val_ = x;
            inited_ = true;
        }
        else {
            val_.x = alpha_ * x.x + (1.0f - alpha_) * val_.x;
            val_.y = alpha_ * x.y + (1.0f - alpha_) * val_.y;
        }
        return val_;
    }

    cv::Point2f value() const { return val_; }

private:
    float alpha_;
    bool inited_;
    cv::Point2f val_{ 0.f, 0.f };
};