// Calibrator.h —— 引导式九点标定流程控制
// 流程：依次高亮 9 个格子；每格先留 leadMs 让用户把视线移过去，再采集 collectMs 的 gaze 样本。
#pragma once
#include "GazeMapper.h"
#include <string>

class Calibrator {
public:
    int leadMs = 700;        // 引导时间（不计样本）
    int collectMs = 1000;    // 采集时间
    int minSamples = 10;     // 少于此数认为该点无效

    void start(long long now) { k_ = 0; t0_ = now; bad_.clear(); finished_ = false; }
    void cancel() { k_ = -1; finished_ = false; }
    bool active() const { return k_ >= 0 && !finished_; }
    int target() const { return k_; }
    float progress(long long now) const {   // 当前格的进度（含引导段）
        if (!active()) return 0.f;
        return std::min(1.f, (float)(now - t0_) / (float)(leadMs + collectMs));
    }
    const std::vector<int>& badCells() const { return bad_; }

    // 返回值：-1 进行中；0 完成且全部有效；1 完成但有无效点
    int update(long long now, bool gazeValid, float gx, float gy, CalibratedMapper& out) {
        if (!active()) return -1;
        if (now - t0_ > leadMs && gazeValid) buf_[k_].push_back(cv::Point2f(gx, gy));
        if (now - t0_ < leadMs + collectMs) return -1;
        if ((int)buf_[k_].size() >= minSamples) out.setSamples(k_, buf_[k_]);
        else bad_.push_back(k_);
        k_++;
        if (k_ >= 9) { finished_ = true; k_ = -1; return bad_.empty() ? 0 : 1; }
        t0_ = now;
        return -1;
    }

private:
    int k_ = -1;
    long long t0_ = 0;
    bool finished_ = false;
    std::vector<cv::Point2f> buf_[9];
    std::vector<int> bad_;
};
