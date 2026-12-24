#pragma once
#include <opencv2/core.hpp>
#include <vector>

struct EyeInfo {
    cv::Rect box;
    cv::Point2f pupil;
    bool hasPupil = false;
    bool usedForGaze = false;
    cv::Mat pupilMask;
};

// 使用镜像画面的左右命名，避免把画面位置误写成人体左右眼。
enum class EyeInputMode { Both = 0, ScreenLeft = 1, ScreenRight = 2 };

struct EyeSignal {
    cv::Point2f raw{0.f, 0.f};
    int count = 0;
    int selected[2] = {-1, -1};
};

inline EyeSignal selectEyeSignal(const std::vector<EyeInfo>& eyes,
                                const cv::Rect& face, EyeInputMode mode)
{
    EyeSignal signal;
    if (face.width <= 0 || face.height <= 0) return signal;
    int best[2] = {-1, -1};
    const float mid = face.x + face.width * 0.5f;
    for (int i = 0; i < static_cast<int>(eyes.size()); ++i) {
        const EyeInfo& e = eyes[i];
        if (!e.hasPupil || e.box.width < 8 || e.box.height < 8) continue;
        const int side = e.box.x + e.box.width * 0.5f < mid ? 0 : 1;
        // 每侧至多用一个候选，避免把同一只眼的重复框当成双眼平均。
        if (best[side] < 0 || e.box.area() > eyes[best[side]].box.area()) best[side] = i;
    }
    for (int side = 0; side < 2; ++side) {
        if ((mode == EyeInputMode::ScreenLeft && side != 0)
            || (mode == EyeInputMode::ScreenRight && side != 1) || best[side] < 0) continue;
        const EyeInfo& e = eyes[best[side]];
        signal.raw.x += (e.pupil.x - (e.box.x + e.box.width * 0.5f)) / (e.box.width * 0.5f);
        signal.raw.y += (e.pupil.y - (e.box.y + e.box.height * 0.5f)) / (e.box.height * 0.5f);
        signal.selected[side] = best[side];
        ++signal.count;
    }
    if (signal.count) signal.raw *= 1.f / signal.count;
    return signal;
}
