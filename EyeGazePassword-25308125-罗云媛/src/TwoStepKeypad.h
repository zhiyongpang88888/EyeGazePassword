// TwoStepKeypad.h —— 两步选择键盘（先选行、再选列）+ 时间投票
//
// 动机：实测发现普通摄像头下“左右”方向几乎分不开（相邻格视线位置重叠），
//       但“上下”方向可分。于是把 9 选 1 拆成两个 3 选 1：
//         第 1 步：3 条横条（占满画面宽度）→ 只用到 gaze 的 y 分量；
//         第 2 步：3 条竖条（占满画面高度）→ 只用到 gaze 的 x 分量。
//       目标面积比九宫格单格大 4 倍以上，且每一步只做一维 3 分类。
//       再叠加“最近 N 帧多数投票”，过滤单帧抖动。
#pragma once
#include <opencv2/opencv.hpp>
#include "GazeMapper.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <fstream>
#include <string>
#include <vector>

// ---------- 一维 3 类最近质心分类器（带“模糊区”拒识） ----------
class BandMapper {
public:
    struct AxisPoint {
        bool valid = false;
        int n = 0;
        float m = 0.f;      // 该条带对应的 gaze 分量均值
        double sd = 0.02;   // 标准差（含下限，防止方差过小导致距离爆炸）
    };
    double minMargin = 0.35;   // 归一化间隔低于此值判为“模糊”→ -1（不猜）
    double maxDist = 4.0;      // 距最近质心超过 maxDist 个标准差 → -1（视线不在任何条带）

    // —— 头动融合（仅列方向）：实测瞳孔 x 左右可分性差，转头引起的鼻尖平移信号更大 ——
    //   列特征 = (1-w)*gx/hxScale_g + w*hx/hxScale_h，两路各按标定期的全局标准差归一化后加权。
    //   权重 w 在条带标定时自动学习（Fisher 判别比最大化），也可用固定值。
    double headWeight = 0.0;      // 学到的头动权重 w（0=纯瞳孔，1=纯头动）
    double gxScale = 0.05;        // 标定期瞳孔 x 的全局标准差（归一化尺度）
    double hxScale = 0.05;        // 标定期头动特征的全局标准差
    bool   fusedCols = false;     // 是否已启用融合
    double fixedHeadWeight = -1;  // >=0 时使用固定权重（config: twostep.head_weight），<0 自动学习

    float colFeature(float gx, float hx) const {
        if (!fusedCols) return gx;
        float a = (float)(gx / std::max(gxScale, 1e-6));
        float b = (float)(hx / std::max(hxScale, 1e-6));
        return (float)((1.0 - headWeight) * a + headWeight * b);
    }

    // 用条带标定期第 2 步（3 条竖条）的成对样本学习融合权重并重算列质心。
    // gbuf/hbuf 按列号给出；hbuf 中 >=1e6 为无效头动哨兵。失败则保持纯瞳孔列数据。
    bool fuseCols(const std::vector<std::vector<cv::Point2f>>& gbuf,
                  const std::vector<std::vector<float>>& hbuf) {
        std::vector<float> gx3[3], hx3[3];
        for (int k = 0; k < 3; k++)
            for (size_t i = 0; i < gbuf[k].size() && i < hbuf[k].size(); i++) {
                float h = hbuf[k][i];
                if (h >= 1e6f) continue;                      // 该帧无头动信号，丢弃成对样本
                gx3[k].push_back(gbuf[k][i].x);
                hx3[k].push_back(h);
            }
        int tot = (int)(gx3[0].size() + gx3[1].size() + gx3[2].size());
        if (tot < 15) return false;
        double sg = 0, sqg = 0, sh = 0, sqh = 0;
        for (int k = 0; k < 3; k++)
            for (size_t i = 0; i < gx3[k].size(); i++) {
                sg += gx3[k][i]; sqg += (double)gx3[k][i] * gx3[k][i];
                sh += hx3[k][i]; sqh += (double)hx3[k][i] * hx3[k][i];
            }
        double sdG = std::sqrt(std::max((sqg - tot * (sg / tot) * (sg / tot)) / std::max(1, tot - 1), 0.0) + 1e-8);
        double sdH = std::sqrt(std::max((sqh - tot * (sh / tot) * (sh / tot)) / std::max(1, tot - 1), 0.0) + 1e-8);
        if (sdG < 1e-4 && sdH < 1e-4) return false;
        // 网格搜索权重，最大化 Fisher 判别比 J = 类间方差 / 类内方差
        double bestW = 0, bestJ = -1;
        for (int step = 0; step <= 10; step++) {
            double w = (fixedHeadWeight >= 0) ? fixedHeadWeight : 0.1 * step;
            std::vector<float> feats[3];
            for (int k = 0; k < 3; k++) {
                feats[k].reserve(gx3[k].size());
                for (size_t i = 0; i < gx3[k].size(); i++)
                    feats[k].push_back((float)((1 - w) * gx3[k][i] / sdG + w * hx3[k][i] / sdH));
            }
            double mean[3] = {0, 0, 0}, var[3] = {0, 0, 0}, mAll = 0;
            int nAll = 0;
            for (int k = 0; k < 3; k++) {
                double s = 0, q = 0; int n = (int)feats[k].size();
                for (float v : feats[k]) { s += v; q += (double)v * v; }
                if (n == 0) { mean[k] = 0; var[k] = 0; continue; }
                mean[k] = s / n;
                var[k] = n > 1 ? std::max((q - n * mean[k] * mean[k]) / (n - 1), 0.0) : 0.0;
                mAll += s; nAll += n;
            }
            if (nAll == 0) continue;
            double mG = mAll / nAll, btw = 0;
            for (int k = 0; k < 3; k++) btw += (double)feats[k].size() * (mean[k] - mG) * (mean[k] - mG);
            double J = btw / ((var[0] + var[1] + var[2]) / 3 + 1e-9);
            if (fixedHeadWeight >= 0) { bestW = w; bestJ = J; break; }
            if (J > bestJ) { bestJ = J; bestW = w; }
        }
        if (fixedHeadWeight < 0 && bestJ <= 0) return false;   // 头动完全无判别力
        headWeight = bestW; gxScale = sdG; hxScale = sdH; fusedCols = true;
        for (int k = 0; k < 3; k++) {
            AxisPoint p;
            p.n = (int)gx3[k].size();
            if (p.n < 5) { p.valid = false; cols_[k] = p; continue; }
            double s = 0, q = 0;
            for (size_t i = 0; i < gx3[k].size(); i++) {
                float f = (float)((1 - headWeight) * gx3[k][i] / sdG + headWeight * hx3[k][i] / sdH);
                s += f; q += (double)f * f;
            }
            p.m = (float)(s / p.n);
            double vv = std::max((q - p.n * p.m * p.m) / std::max(1, p.n - 1), 0.0);
            p.sd = std::sqrt(vv + 1e-8) + 0.004;
            p.valid = true;
            cols_[k] = p;
        }
        return cols_[0].valid && cols_[1].valid && cols_[2].valid;
    }

    void clear() {
        for (auto& p : rows_) p = AxisPoint();
        for (auto& p : cols_) p = AxisPoint();
    }

    // isRow=true 记录行（用 y 分量），false 记录列（用 x 分量）
    bool setSamples(bool isRow, int idx, const std::vector<cv::Point2f>& s) {
        if (idx < 0 || idx > 2) return false;
        AxisPoint p;
        p.n = (int)s.size();
        if (p.n < 5) return false;
        double sum = 0, sq = 0;
        for (auto& q : s) { double v = isRow ? q.y : q.x; sum += v; sq += v * v; }
        double mean = sum / p.n;
        double var = std::max((sq - p.n * mean * mean) / std::max(1, p.n - 1), 0.0);
        p.m = (float)mean;
        p.sd = std::sqrt(var + 1e-8) + 0.004;
        p.valid = true;
        (isRow ? rows_ : cols_)[idx] = p;
        return true;
    }

    // 没有单独做条带标定时，直接从九点标定推导（行取该行 3 格的 y 均值，列取该列 3 格的 x 均值）
    void deriveFrom(const CalibratedMapper& m) {
        for (int r = 0; r < 3; r++) {
            double sum = 0, sd = 0; int n = 0;
            for (int c = 0; c < 3; c++) {
                const auto& p = m.point(r * 3 + c);
                if (!p.valid) continue;
                sum += p.my; sd += std::sqrt(std::max(p.c11, 1e-8)); n++;
            }
            if (n) { rows_[r].valid = true; rows_[r].n = n; rows_[r].m = (float)(sum / n); rows_[r].sd = sd / n + 0.004; }
        }
        for (int c = 0; c < 3; c++) {
            double sum = 0, sd = 0; int n = 0;
            for (int r = 0; r < 3; r++) {
                const auto& p = m.point(r * 3 + c);
                if (!p.valid) continue;
                sum += p.mx; sd += std::sqrt(std::max(p.c00, 1e-8)); n++;
            }
            if (n) { cols_[c].valid = true; cols_[c].n = n; cols_[c].m = (float)(sum / n); cols_[c].sd = sd / n + 0.004; }
        }
    }

    int rowOf(float gx, float gy, float* margin = nullptr) const { (void)gx; return classify(rows_, gy, margin); }
    // 列分类：启用融合时用“瞳孔+头动”加权特征，否则退回纯瞳孔 x
    int colOf(float gx, float gy, float* margin = nullptr) const { (void)gy; return classify(cols_, gx, margin); }
    int colOf(float gx, float gy, float hx, float* margin) const { (void)gy; return classify(cols_, colFeature(gx, hx), margin); }

    bool rowsReady() const { return rows_[0].valid && rows_[1].valid && rows_[2].valid; }
    bool colsReady() const { return cols_[0].valid && cols_[1].valid && cols_[2].valid; }
    bool ready() const { return rowsReady() && colsReady(); }
    const AxisPoint& row(int k) const { return rows_[k]; }
    const AxisPoint& col(int k) const { return cols_[k]; }

    // 相邻条带可分度：|m1-m2| / (sd1+sd2)，>=2 视为可分。返回最小值。
    double separation(bool isRow, int* separable = nullptr, int* total = nullptr) const {
        const AxisPoint* p = isRow ? rows_ : cols_;
        double worst = 1e9; int sep = 0, tot = 0;
        for (int k = 0; k < 2; k++) {
            if (!p[k].valid || !p[k + 1].valid) continue;
            double r = std::fabs(p[k + 1].m - p[k].m) / std::max(p[k].sd + p[k + 1].sd, 1e-9);
            worst = std::min(worst, r); tot++;
            if (r >= 2.0) sep++;
        }
        if (separable) *separable = sep;
        if (total) *total = tot;
        return tot ? worst : 0;
    }

    bool save(const std::string& path) const {
        std::ofstream f(path);
        if (!f) return false;
        f << "# EyeGazePassword band calibration v2\n";
        for (int k = 0; k < 3; k++) f << "row " << k << ' ' << (rows_[k].valid ? 1 : 0) << ' ' << rows_[k].n << ' ' << rows_[k].m << ' ' << rows_[k].sd << '\n';
        for (int k = 0; k < 3; k++) f << "col " << k << ' ' << (cols_[k].valid ? 1 : 0) << ' ' << cols_[k].n << ' ' << cols_[k].m << ' ' << cols_[k].sd << '\n';
        if (fusedCols)
            f << "fuse " << headWeight << ' ' << gxScale << ' ' << hxScale << '\n';
        return true;
    }
    bool load(const std::string& path) {
        std::ifstream f(path);
        if (!f) return false;
        std::string tag;
        while (f >> tag) {
            if (tag[0] == '#') { std::string rest; std::getline(f, rest); continue; }
            if (tag == "fuse") {                       // v2：头动融合参数（缺省 = 旧版纯瞳孔）
                f >> headWeight >> gxScale >> hxScale;
                fusedCols = true;
                continue;
            }
            if (tag != "row" && tag != "col") break;
            int k, v, n; float m; double sd;
            f >> k >> v >> n >> m >> sd;
            if (!f || k < 0 || k > 2) return false;
            AxisPoint p; p.valid = (v == 1); p.n = n; p.m = m; p.sd = sd;
            (tag == "row" ? rows_ : cols_)[k] = p;
        }
        return ready();
    }

private:
    int classify(const AxisPoint* p, float v, float* margin) const {
        double d[3]; int id[3]; int n = 0;
        for (int k = 0; k < 3; k++) {
            if (!p[k].valid) continue;
            d[n] = std::fabs(v - p[k].m); id[n] = k; n++;
        }
        if (n == 0) return -1;
        int b = 0;
        for (int i = 1; i < n; i++) if (d[i] < d[b]) b = i;
        int s = -1; double sd2 = 1e9;
        for (int i = 0; i < n; i++) if (i != b && d[i] < sd2) { sd2 = d[i]; s = i; }
        double scale = p[id[b]].sd + (s >= 0 ? p[id[s]].sd : 0.0);
        double mg = (s >= 0) ? (sd2 - d[b]) / std::max(scale, 1e-9) : 1e9;
        if (margin) *margin = (float)mg;
        if (d[b] / p[id[b]].sd > maxDist) return -1;   // 视线离所有条带都远
        if (mg < minMargin) return -1;                 // 落在两条带之间，不猜
        return id[b];
    }

    AxisPoint rows_[3], cols_[3];
};

// ---------- 时间投票：最近 window 帧里出现最多的条带，过滤单帧抖动 ----------
class VoteFilter {
public:
    int window = 9;
    double minRatio = 0.6;    // 最高票占比不足此值 → -1（不稳定，不触发）

    void push(int v) {
        buf_.push_back(v);
        while ((int)buf_.size() > window) buf_.pop_front();
    }
    int value(float* ratio = nullptr) const {
        int cnt[3] = {0, 0, 0};
        int total = (int)buf_.size();
        for (int v : buf_) if (v >= 0 && v < 3) cnt[v]++;
        int best = 0;
        for (int k = 1; k < 3; k++) if (cnt[k] > cnt[best]) best = k;
        if (ratio) *ratio = total ? (float)cnt[best] / total : 0.f;
        if (total < 3) return -1;
        if (cnt[best] < (int)std::ceil(minRatio * total)) return -1;
        return best;
    }
    void clear() { buf_.clear(); }
    int size() const { return (int)buf_.size(); }

private:
    std::deque<int> buf_;
};

// ---------- 条带标定流程：3 条横条 + 3 条竖条，共 6 个目标 ----------
class BandCalibrator {
public:
    int leadMs = 700;       // 引导时间（不计样本）
    int collectMs = 1000;   // 采集时间
    int minSamples = 10;

    void start(long long now) { k_ = 0; t0_ = now; bad_.clear(); finished_ = false; }
    void cancel() { k_ = -1; finished_ = false; }
    bool active() const { return k_ >= 0 && !finished_; }
    int target() const { return k_; }             // 0~2 = 行条带，3~5 = 列条带
    bool targetIsRow() const { return k_ < 3; }
    int targetIndex() const { return k_ < 3 ? k_ : k_ - 3; }
    float progress(long long now) const {
        if (!active()) return 0.f;
        return std::min(1.f, (float)(now - t0_) / (float)(leadMs + collectMs));
    }
    const std::vector<int>& badTargets() const { return bad_; }

    // 返回值：-1 进行中；0 完成且全部有效；1 完成但有无效目标
    // hx/headValid：本帧头动特征（鼻尖偏移）；无效帧写入哨兵值 1e6
    int update(long long now, bool gazeValid, float gx, float gy, BandMapper& out,
               float hx = 0.f, bool headValid = false) {
        if (!active()) return -1;
        if (now - t0_ > leadMs && gazeValid) {
            buf_[k_].push_back(cv::Point2f(gx, gy));
            hbuf_[k_].push_back(headValid ? hx : 1e6f);
        }
        if (now - t0_ < leadMs + collectMs) return -1;
        if ((int)buf_[k_].size() >= minSamples) out.setSamples(k_ < 3, k_ < 3 ? k_ : k_ - 3, buf_[k_]);
        else bad_.push_back(k_);
        k_++;
        if (k_ >= 6) {
            out.fuseCols({buf_[3], buf_[4], buf_[5]}, {hbuf_[3], hbuf_[4], hbuf_[5]});   // 失败则列保持纯瞳孔
            finished_ = true; k_ = -1; return bad_.empty() ? 0 : 1;
        }
        t0_ = now;
        return -1;
    }

private:
    int k_ = -1;
    long long t0_ = 0;
    bool finished_ = false;
    std::vector<cv::Point2f> buf_[6];
    std::vector<float> hbuf_[6];    // 与 buf_ 逐帧配对的头动特征
    std::vector<int> bad_;
};

// ---------- 两步键盘的布局与绘制 ----------
class TwoStepKeypad {
public:
    enum Step { ROW = 0, COL = 1 };
    int topMargin = 34;      // 给 HUD 留位置
    int bottomMargin = 44;   // 给状态栏留位置
    double textScale = 1.0;  // 文字随窗口放大倍数

    cv::Rect region(const cv::Size& f) const {
        return cv::Rect(0, topMargin, f.width, std::max(30, f.height - topMargin - bottomMargin));
    }
    cv::Rect bandRect(const cv::Size& f, int step, int k) const {
        cv::Rect R = region(f);
        if (step == ROW) { int h = R.height / 3; return cv::Rect(R.x, R.y + k * h, R.width, h); }
        int w = R.width / 3;
        return cv::Rect(R.x + k * w, R.y, w, R.height);
    }

    // 鼠标/键盘对照输入：屏幕坐标 → 条带号（-1 = 在条带区外）
    int bandAt(const cv::Size& f, int step, const cv::Point& p) const {
        cv::Rect R = region(f);
        if (!R.contains(p)) return -1;
        if (step == ROW) return std::min(2, std::max(0, (p.y - R.y) / std::max(1, R.height / 3)));
        return std::min(2, std::max(0, (p.x - R.x) / std::max(1, R.width / 3)));
    }

    // candidate: 当前凝视的条带；progress: 凝视进度；flashBand: 刚选中的条带；
    // target: 标定目标（0~5，-1 无）；info: 第 3 行状态文字（条带/间隔/投票）；selectedRow: 第 2 步时已选中的行
    void draw(cv::Mat& canvas, int step, int selectedRow, const std::array<int, 9>& digitAt,
              int candidate, float progress, int flashBand, int target = -1, const std::string& info = "") const {
        static const cv::Scalar base(40, 40, 40), cand(60, 200, 60), hit(0, 220, 255), tgt(255, 120, 0);
        const cv::Size fs = canvas.size();
        for (int k = 0; k < 3; k++) {
            cv::Rect r = bandRect(fs, step, k);
            cv::Scalar col = base;
            if (k == flashBand) col = hit;
            else if (target >= 0 && ((step == ROW && target == k) || (step == COL && target == k + 3))) col = tgt;
            else if (k == candidate) col = cand;
            cv::Mat roi = canvas(r);
            cv::Mat overlay(r.size(), canvas.type(), col);
            cv::addWeighted(roi, 0.55, overlay, 0.45, 0, roi);
            cv::rectangle(canvas, r, cv::Scalar(255, 255, 255), 2);

            // 条带内的 3 个数字：第 1 步横排（该行的 3 格），第 2 步竖排（该列的 3 格）
            for (int j = 0; j < 3; j++) {
                int cell = (step == ROW) ? k * 3 + j : j * 3 + k;
                bool emphasize = (step == COL && j == selectedRow);
                double fx = (step == ROW) ? (j + 0.5) / 3.0 : 0.5;
                double fy = (step == ROW) ? 0.5 : (j + 0.5) / 3.0;
                cv::Point c(r.x + (int)(r.width * fx), r.y + (int)(r.height * fy));
                std::string t = std::to_string(digitAt[cell]);
                double scale = std::max(1.0, std::min(r.width, r.height) / 110.0);
                int thick = 3;
                int bl;
                cv::Size ts = cv::getTextSize(t, cv::FONT_HERSHEY_SIMPLEX, scale, thick, &bl);
                if (emphasize) {
                    cv::Rect hl(c.x - ts.width / 2 - 12, c.y - ts.height / 2 - 12, ts.width + 24, ts.height + 24);
                    cv::rectangle(canvas, hl, cv::Scalar(0, 255, 255), -1);
                    cv::putText(canvas, t, {c.x - ts.width / 2, c.y + ts.height / 2}, cv::FONT_HERSHEY_SIMPLEX, scale, cv::Scalar(0, 0, 0), thick, cv::LINE_AA);
                } else {
                    cv::putText(canvas, t, {c.x - ts.width / 2, c.y + ts.height / 2}, cv::FONT_HERSHEY_SIMPLEX, scale, cv::Scalar(255, 255, 255), thick, cv::LINE_AA);
                }
            }

            if (target >= 0 && ((step == ROW && target == k) || (step == COL && target == k + 3))) {   // 标定目标画十字
                cv::Point c(r.x + r.width / 2, r.y + r.height / 2);
                cv::line(canvas, {c.x - 22, c.y}, {c.x + 22, c.y}, cv::Scalar(0, 0, 255), 3);
                cv::line(canvas, {c.x, c.y - 22}, {c.x, c.y + 22}, cv::Scalar(0, 0, 255), 3);
            }
            if (k == candidate && progress > 0.f) {
                cv::Rect bar(r.x + 6, r.y + 6, (int)((r.width - 12) * progress), 12);
                cv::rectangle(canvas, bar, cv::Scalar(0, 255, 255), -1);
            }
        }
        // 第 2 步：用绿框标出第 1 步已选中的行
        if (step == COL && selectedRow >= 0) {
            cv::Rect rr = bandRect(fs, ROW, selectedRow);
            cv::rectangle(canvas, rr, cv::Scalar(0, 255, 0), 2);
        }
        std::string hint = (step == ROW) ? "STEP 1/2: look at the ROW band" : "STEP 2/2: look at the COLUMN band";
        const double ts = std::max(0.5, textScale);
        cv::putText(canvas, hint, {10, (int)(50 * ts)}, cv::FONT_HERSHEY_SIMPLEX, 0.55 * ts, cv::Scalar(0, 0, 0), (int)std::max(3.0, 3 * ts));
        cv::putText(canvas, hint, {10, (int)(50 * ts)}, cv::FONT_HERSHEY_SIMPLEX, 0.55 * ts, cv::Scalar(0, 255, 255), (int)std::max(1.0, ts));
        if (!info.empty()) {
            cv::putText(canvas, info, {10, (int)(72 * ts)}, cv::FONT_HERSHEY_SIMPLEX, 0.5 * ts, cv::Scalar(0, 0, 0), (int)std::max(3.0, 3 * ts));
            cv::putText(canvas, info, {10, (int)(72 * ts)}, cv::FONT_HERSHEY_SIMPLEX, 0.5 * ts, cv::Scalar(255, 255, 255), (int)std::max(1.0, ts));
        }
    }
};
