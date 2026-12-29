#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>

struct EyeOffset { float x = 0, y = 0; };

// Personal calibration is temporary and uses only valid two-eye measurements.
class NinePointCalibration {
public:
    bool set(int digit, EyeOffset p) {
        if (digit < 1 || digit > 9 || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
        points_[digit-1] = p;
        present_[digit-1] = true;
        return true;
    }
    bool complete() const {
        for (bool p : present_) if (!p) return false;
        return true;
    }
    bool usable() const {
        if (!complete()) return false;
        float minx=points_[0].x, maxx=minx, miny=points_[0].y, maxy=miny;
        for (auto p : points_) { minx=std::min(minx,p.x); maxx=std::max(maxx,p.x); miny=std::min(miny,p.y); maxy=std::max(maxy,p.y); }
        for (int i=0; i<9; ++i) for (int j=0; j<i; ++j) {
            const float dx=points_[i].x-points_[j].x, dy=points_[i].y-points_[j].y;
            if (dx*dx+dy*dy < 0.000001f) return false;
        }
        return maxx-minx >= 0.008f && maxy-miny >= 0.008f;
    }
    int classify(EyeOffset value, float sensitivity = 1.0f) const {
        if (!usable() || !std::isfinite(value.x) || !std::isfinite(value.y)) return 0;
        sensitivity = std::max(1.0f, std::min(8.0f, sensitivity));
        value.x = points_[4].x + (value.x - points_[4].x) * sensitivity;
        value.y = points_[4].y + (value.y - points_[4].y) * sensitivity;
        float minx=points_[0].x, maxx=minx, miny=points_[0].y, maxy=miny;
        for (auto p : points_) { minx=std::min(minx,p.x); maxx=std::max(maxx,p.x); miny=std::min(miny,p.y); maxy=std::max(maxy,p.y); }
        const float sx = maxx-minx, sy = maxy-miny;
        float best = std::numeric_limits<float>::max(); int digit = 0;
        for (int i=0; i<9; ++i) {
            const float dx=(value.x-points_[i].x)/sx, dy=(value.y-points_[i].y)/sy;
            const float dist=dx*dx+dy*dy;
            if (dist<best) { best=dist; digit=i+1; }
        }
        return digit;
    }
private:
    std::array<EyeOffset,9> points_{};
    std::array<bool,9> present_{};
};
