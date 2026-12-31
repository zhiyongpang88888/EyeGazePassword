// GazeSmoother.h —— 视线特征平滑（指数滑动平均 + 短时保持）
#pragma once
#include "GazeTracker.h"

class GazeSmoother {
public:
    void setAlpha(double a) { alpha_ = a; }
    void setHoldFrames(int n) { maxHold_ = n; }
    void reset() { has_ = false; hold_ = 0; }
    // 返回 true 表示输出有效（包括短时保持）
    bool update(const TrackResult& r, float& sx, float& sy) {
        if (r.gazeValid) {
            if (!has_) { x_ = r.gx; y_ = r.gy; has_ = true; }
            else { x_ += (float)alpha_ * (r.gx - x_); y_ += (float)alpha_ * (r.gy - y_); }
            hold_ = 0;
        } else if (has_ && hold_ < maxHold_) {
            hold_++;
        } else {
            has_ = false;
            return false;
        }
        sx = x_; sy = y_;
        return true;
    }
private:
    double alpha_ = 0.4;
    int maxHold_ = 10;
    float x_ = 0, y_ = 0;
    bool has_ = false;
    int hold_ = 0;
};
