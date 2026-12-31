// BlinkDetector.h —— 眨眼检测（E4）
// 原理：haarcascade_eye 只能检出睁开的眼睛；双眼同时“消失”一小段时间又重新出现即为一次眨眼。
// 过短（< minMs）视为检测抖动，过长（> maxMs）视为闭眼休息或丢检，都不算眨眼。
#pragma once

class BlinkDetector {
public:
    int minMs = 80, maxMs = 500;

    // faceValid: 本帧是否检出人脸；openEyes: 睁眼数 0~2。返回 true 表示检测到一次完整眨眼。
    bool update(bool faceValid, int openEyes, long long now) {
        if (!faceValid) { closed_ = false; return false; }
        if (openEyes == 0) {
            if (!closed_) { closed_ = true; since_ = now; }
            return false;
        }
        if (closed_) {
            closed_ = false;
            long long d = now - since_;
            return d >= minMs && d <= maxMs;
        }
        return false;
    }
private:
    bool closed_ = false;
    long long since_ = 0;
};
