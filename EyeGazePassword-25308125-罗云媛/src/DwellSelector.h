// DwellSelector.h —— 凝视选中（E4 防抖 + 两种确认方式）
// 模式 0（dwell）：同一格连续凝视满 dwellMs 直接触发。
// 模式 1（dwell+blink）：凝视满 dwellMs 后只进入“候选”状态，必须在其后 blinkWindowMs 内眨眼才确认；
//                       超时未眨眼则取消，并要求视线离开该格后才能再次候选（防止发呆误触）。
#pragma once
#include <algorithm>

class DwellSelector {
public:
    int dwellMs = 1000;        // 凝视时长
    int stableFrames = 3;      // 连续命中几帧才算“进入”该格（迟滞，防抖）
    int missTol = 3;           // 允许的丢帧数
    int confirmMode = 0;       // 0 = dwell, 1 = dwell + blink
    int blinkWindowMs = 2500;  // 候选等待眨眼的时间窗

    // 返回本次触发的格号 0~8，否则 -1。
    int update(int cell, bool blink, long long nowMs, float* progress, int* candidate) {
        blink_ = blink;
        if (cell < 0) {
            if (cur_ >= 0 && ++miss_ > missTol) { cur_ = -1; cand_ = false; start_ = 0; }
            emit(cell, nowMs, progress, candidate);
            return -1;
        }
        if (locked_ == cell && cur_ != cell) {   // 已触发过的格子：必须先离开
            emit(cell, nowMs, progress, candidate);
            return -1;
        }
        if (cell != cur_) {
            if (cell == pend_) pendCnt_++; else { pend_ = cell; pendCnt_ = 1; }
            if (pendCnt_ >= stableFrames) { cur_ = cell; start_ = nowMs; miss_ = 0; cand_ = false; }
            else { emit(cell, nowMs, progress, candidate); return -1; }
        }
        miss_ = 0;
        float p = std::min(1.f, (float)(nowMs - start_) / (float)dwellMs);
        if (progress) *progress = p;
        if (candidate) *candidate = cur_;
        if (p < 1.f) return -1;
        if (locked_ == cur_) return -1;            // 本格已触发/已取消，离开前不再触发

        if (confirmMode == 0) { locked_ = cur_; return cur_; }
        if (!cand_) { cand_ = true; candSince_ = nowMs; return -1; }        // 进入候选
        if (nowMs - candSince_ > blinkWindowMs) { locked_ = cur_; cand_ = false; return -1; }   // 超时取消
        if (blink_) { locked_ = cur_; cand_ = false; return cur_; }          // 眨眼确认
        return -1;
    }
    bool isCandidate() const { return cand_; }
    void reset() { cur_ = pend_ = locked_ = -1; pendCnt_ = miss_ = 0; start_ = candSince_ = 0; cand_ = false; }

private:
    void emit(int, long long nowMs, float* progress, int* candidate) {
        if (candidate) *candidate = cur_;
        if (progress) *progress = (cur_ >= 0) ? std::min(1.f, (float)(nowMs - start_) / (float)dwellMs) : 0.f;
    }
    int cur_ = -1, pend_ = -1, locked_ = -1;
    int pendCnt_ = 0, miss_ = 0;
    long long start_ = 0, candSince_ = 0;
    bool cand_ = false, blink_ = false;
};
