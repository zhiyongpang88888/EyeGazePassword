#pragma once
#include <algorithm>
#include <cmath>

// 负责“何时选中”，不负责画图或校验密码。时间由调用方提供，便于独立测试。
class GazeInputController {
public:
    void reset() {
        target_ = locked_ = 0;
        started_ = 0.;
        awaySince_ = lastObservation_ = -1.;
    }

    // 编辑密码后，仍停在原格的视线不能把刚删除的数字自动补回。
    void requireRelease(int cell) {
        reset();
        if (cell >= 1 && cell <= 9) locked_ = cell;
    }

    // cell=1..9 为宫格，0 为有效观测下的待机区；valid=false 不能算作主动移开。
    int update(int cell, bool valid, double now) {
        if (!std::isfinite(now) || now < 0.) { cancelPending(); return 0; }
        if (lastObservation_ >= 0. && (now < lastObservation_ || now - lastObservation_ > 0.5))
            cancelPending(); // 卡顿不能当作连续注视，且不能解除已选中格的锁。
        lastObservation_ = now;
        if (!valid) { cancelPending(); return 0; }
        if (cell < 1 || cell > 9) cell = 0;

        if (locked_) {
            if (cell == locked_) { awaySince_ = -1.; return 0; }
            if (awaySince_ < 0.) awaySince_ = now;
            if (now - awaySince_ < 0.3) return 0;
            locked_ = 0;
            awaySince_ = -1.;
        }
        if (!cell) { target_ = 0; return 0; }
        if (cell != target_) { target_ = cell; started_ = now; return 0; }
        if (now - started_ < 1.0) return 0;

        const int picked = target_;
        target_ = 0;
        locked_ = picked;
        awaySince_ = -1.;
        return picked; // 仅在这次状态转换时发出一个输入事件。
    }

    int activeCell() const { return target_; }
    int lockedCell() const { return locked_; }
    bool waitingForRelease() const { return locked_ != 0; }
    float progress(double now) const {
        if (!target_ || locked_ || !std::isfinite(now)) return 0.f;
        return static_cast<float>(std::max(0., std::min(1., (now - started_) / 1.0)));
    }

private:
    void cancelPending() { target_ = 0; awaySince_ = -1.; }
    int target_ = 0, locked_ = 0;
    double started_ = 0., awaySince_ = -1., lastObservation_ = -1.;
};
