// GazeMapper.h —— 把视线特征 (gx, gy) 映射为九宫格编号 0~8（-1 表示不在任何格）
#pragma once
#include <opencv2/core.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

class GazeMapper {
public:
    virtual ~GazeMapper() = default;
    // 返回 0~8（行优先，0 = 左上，8 = 右下），-1 = 无。dist 可为 nullptr。
    virtual int cellOf(float gx, float gy, float* dist = nullptr) const = 0;
    virtual const char* name() const = 0;
};

// ---------- V1：固定阈值 + 自动量程（旧版设计） ----------
class FixedThresholdMapper : public GazeMapper {
public:
    double dead = 0.35;      // 死区阈值
    double forget = 2e-4;    // 极值缓慢遗忘
    void observe(float x, float y) {
        if (x < minx_) minx_ = x;
        if (x > maxx_) maxx_ = x;
        if (y < miny_) miny_ = y;
        if (y > maxy_) maxy_ = y;
        minx_ += (0 - minx_) * forget; maxx_ += (0 - maxx_) * forget;
        miny_ += (0 - miny_) * forget; maxy_ += (0 - maxy_) * forget;
    }
    int cellOf(float x, float y, float* dist = nullptr) const override {
        double cx = (minx_ + maxx_) / 2, hx = std::max((maxx_ - minx_) / 2, 0.05);
        double cy = (miny_ + maxy_) / 2, hy = std::max((maxy_ - miny_) / 2, 0.05);
        double rx = (x - cx) / hx, ry = (y - cy) / hy;
        int row = ry < -dead ? 0 : (ry > dead ? 2 : 1);
        int col = rx < -dead ? 0 : (rx > dead ? 2 : 1);
        if (dist) *dist = 0.f;
        return row * 3 + col;
    }
    const char* name() const override { return "FIXED"; }
private:
    double minx_ = -0.1, maxx_ = 0.1, miny_ = -0.1, maxy_ = 0.1;
};

// ---------- V2（E1）：引导式九点标定 + 马氏距离最近邻分类 ----------
// 思路：让用户逐格注视，记录每格的 gaze 样本，得到均值 μk 和协方差 Σk。
// 运行时对当前 gaze 求到每类的马氏距离 dk = sqrt((x-μk)^T Σk^-1 (x-μk))，取最小者；
// 若最小距离仍大于 maxDist，说明视线落在“格与格之间”，判为无目标（待机区）。
class CalibratedMapper : public GazeMapper {
public:
    struct Point {
        bool valid = false;
        int n = 0;
        float mx = 0.f, my = 0.f;
        double c00 = 1e-4, c01 = 0, c11 = 1e-4;   // 协方差（已正则化）
    };
    double maxDist = 3.5;

    bool setSamples(int cell, const std::vector<cv::Point2f>& s) {
        if (cell < 0 || cell >= 9) return false;
        samples_[cell] = s;
        Point& p = pts_[cell];
        p.n = (int)s.size();
        if (p.n < 3) { p.valid = false; return false; }
        double sx = 0, sy = 0;
        for (auto& q : s) { sx += q.x; sy += q.y; }
        p.mx = (float)(sx / p.n); p.my = (float)(sy / p.n);
        double a = 0, b = 0, c = 0;
        for (auto& q : s) {
            double dx = q.x - p.mx, dy = q.y - p.my;
            a += dx * dx; b += dx * dy; c += dy * dy;
        }
        a /= p.n - 1; b /= p.n - 1; c /= p.n - 1;
        double reg = 1e-4 + 0.02 * (a + c);          // 正则项：防止方差过小导致距离爆炸
        p.c00 = a + reg; p.c01 = b; p.c11 = c + reg;
        p.valid = true;
        return true;
    }
    int validCount() const { int k = 0; for (auto& p : pts_) if (p.valid) k++; return k; }
    const Point& point(int k) const { return pts_[k]; }

    double mahalanobis(const Point& p, float x, float y) const {
        double dx = x - p.mx, dy = y - p.my;
        double det = p.c00 * p.c11 - p.c01 * p.c01;
        double i00 = p.c11 / det, i01 = -p.c01 / det, i11 = p.c00 / det;
        double d2 = i00 * dx * dx + 2 * i01 * dx * dy + i11 * dy * dy;
        return std::sqrt(std::max(d2, 0.0));
    }
    int cellOf(float x, float y, float* dist = nullptr) const override {
        int best = -1; double bd = 1e9;
        for (int k = 0; k < 9; k++) {
            if (!pts_[k].valid) continue;
            double d = mahalanobis(pts_[k], x, y);
            if (d < bd) { bd = d; best = k; }
        }
        if (dist) *dist = (float)bd;
        return (best >= 0 && bd <= maxDist) ? best : -1;
    }
    const char* name() const override { return "CALIB"; }

    // 留一法自检：用标定样本自身评估分类器，得到正确率
    double leaveOneOutAccuracy(int* total = nullptr) const {
        int ok = 0, n = 0;
        for (int k = 0; k < 9; k++) {
            if (!pts_[k].valid) continue;
            for (size_t i = 0; i < samples_[k].size(); i++) {
                std::vector<cv::Point2f> s;
                for (size_t j = 0; j < samples_[k].size(); j++) if (j != i) s.push_back(samples_[k][j]);
                CalibratedMapper tmp;
                for (int m = 0; m < 9; m++) if (m != k && pts_[m].valid) tmp.setSamples(m, samples_[m]);
                tmp.maxDist = maxDist;
                tmp.setSamples(k, s);
                n++;
                if (tmp.cellOf(samples_[k][i].x, samples_[k][i].y) == k) ok++;
            }
        }
        if (total) *total = n;
        return n ? (double)ok / n : 0;
    }
    // 可分度：相邻两格均值距离 / (各自沿连线方向的 std 之和)，>=2 认为可分。返回相邻对中的最小值。
    double separationRatio(int* separablePairs = nullptr, int* totalPairs = nullptr) const {
        double worst = 1e9; int sep = 0, tot = 0;
        for (int k = 0; k < 9; k++) {
            if (!pts_[k].valid) continue;
            for (int m : {k + 1, k + 3}) {            // 右邻、下邻
                if (m > 8 || (m == k + 1 && m % 3 == 0) || !pts_[m].valid) continue;
                double dx = pts_[m].mx - pts_[k].mx, dy = pts_[m].my - pts_[k].my;
                double L = std::sqrt(dx * dx + dy * dy);
                if (L < 1e-9) { worst = 0; tot++; continue; }
                double ux = dx / L, uy = dy / L;
                auto proj = [&](const Point& p) { return std::sqrt(std::max(ux*ux*p.c00 + 2*ux*uy*p.c01 + uy*uy*p.c11, 1e-12)); };
                double r = L / (proj(pts_[k]) + proj(pts_[m]));
                worst = std::min(worst, r); tot++;
                if (r >= 2.0) sep++;
            }
        }
        if (separablePairs) *separablePairs = sep;
        if (totalPairs) *totalPairs = tot;
        return tot ? worst : 0;
    }
    bool save(const std::string& path) const {
        std::ofstream f(path);
        if (!f) return false;
        f << "# EyeGazePassword calibration v2\n";
        for (int k = 0; k < 9; k++) {
            const Point& p = pts_[k];
            f << "cell " << k << ' ' << (p.valid ? 1 : 0) << ' ' << p.n << ' ' << p.mx << ' ' << p.my << ' '
              << p.c00 << ' ' << p.c01 << ' ' << p.c11 << '\n';
        }
        return true;
    }
    bool load(const std::string& path) {
        std::ifstream f(path);
        if (!f) return false;
        std::string tag;
        while (f >> tag) {
            if (tag[0] == '#') { std::string rest; std::getline(f, rest); continue; }
            if (tag != "cell") break;
            int k, v, n; Point p;
            f >> k >> v >> n >> p.mx >> p.my >> p.c00 >> p.c01 >> p.c11;
            if (!f || k < 0 || k > 8) return false;
            p.valid = (v == 1); p.n = n;
            pts_[k] = p;
        }
        return validCount() > 0;
    }

private:
    Point pts_[9];
    std::vector<cv::Point2f> samples_[9];
};
