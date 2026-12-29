#pragma once
// 轻量 UI 绘制工具：圆角面板、渐变背景、柔光、文字排版、状态芯片。
// 只用 OpenCV 基础绘图，不引第三方依赖；全部 inline，加进工程不用改 vcxproj。
#include <opencv2/opencv.hpp>
#include <string>
#include <algorithm>
#include <cmath>

namespace uitheme {

// ---------------- 配色（BGR） ----------------
// 深空蓝底 + 青绿主色，数字键冷色、删除键琥珀、确定键绿
struct Palette {
    cv::Scalar bgTop    {34, 23, 19};    // #131722
    cv::Scalar bgBottom {49, 36, 30};    // #1E2431
    cv::Scalar panel    {48, 33, 27};    // #1B2130
    cv::Scalar panelEdge{82, 58, 46};    // #2E3A52
    cv::Scalar key      {59, 42, 35};    // #232A3B
    cv::Scalar keyEdge  {100, 66, 54};   // #364264
    cv::Scalar text     {250, 240, 234};  // #EAF0FA
    cv::Scalar textDim  {172, 150, 139}; // #8B96AC
    cv::Scalar accent   {192, 229, 0};   // #00E5C0 青绿
    cv::Scalar accentDim{68, 74, 11};    // #0B4A44
    cv::Scalar amber    {32, 176, 255};  // #FFB020
    cv::Scalar red      {94, 77, 255};   // #FF4D5E
    cv::Scalar green    {122, 224, 53};  // #35E07A
};

inline const Palette& palette()
{
    static Palette p;
    return p;
}

inline cv::Scalar mix(const cv::Scalar& a, const cv::Scalar& b, double t)
{
    t = std::max(0.0, std::min(1.0, t));
    return cv::Scalar(a[0] + (b[0] - a[0]) * t,
                      a[1] + (b[1] - a[1]) * t,
                      a[2] + (b[2] - a[2]) * t, 255);
}

// ---------------- 圆角矩形 ----------------
// thickness == cv::FILLED 时填充，否则只描边（中心线在矩形内缩 1px 处）
inline void fillRound(cv::Mat& img, const cv::Rect& r, int rad,
                      const cv::Scalar& c, int thickness = cv::FILLED)
{
    if (r.width <= 1 || r.height <= 1) return;
    int rr = std::max(0, std::min(rad, std::min(r.width, r.height) / 2));
    if (thickness == cv::FILLED) {
        cv::rectangle(img, cv::Rect(r.x + rr, r.y, r.width - 2 * rr, r.height),
                      c, cv::FILLED, cv::LINE_AA);
        cv::rectangle(img, cv::Rect(r.x, r.y + rr, r.width, r.height - 2 * rr),
                      c, cv::FILLED, cv::LINE_AA);
        cv::circle(img, cv::Point(r.x + rr, r.y + rr), rr, c, cv::FILLED, cv::LINE_AA);
        cv::circle(img, cv::Point(r.x + r.width - rr - 1, r.y + rr), rr, c, cv::FILLED, cv::LINE_AA);
        cv::circle(img, cv::Point(r.x + rr, r.y + r.height - rr - 1), rr, c, cv::FILLED, cv::LINE_AA);
        cv::circle(img, cv::Point(r.x + r.width - rr - 1, r.y + r.height - rr - 1),
                   rr, c, cv::FILLED, cv::LINE_AA);
        return;
    }
    // 描边：四条直线 + 四段圆弧（cv 角度：0=右，顺时针，y 向下）
    cv::line(img, cv::Point(r.x + rr, r.y), cv::Point(r.x + r.width - rr, r.y),
             c, thickness, cv::LINE_AA);
    cv::line(img, cv::Point(r.x + rr, r.y + r.height - 1),
             cv::Point(r.x + r.width - rr, r.y + r.height - 1), c, thickness, cv::LINE_AA);
    cv::line(img, cv::Point(r.x, r.y + rr), cv::Point(r.x, r.y + r.height - rr),
             c, thickness, cv::LINE_AA);
    cv::line(img, cv::Point(r.x + r.width - 1, r.y + rr),
             cv::Point(r.x + r.width - 1, r.y + r.height - rr), c, thickness, cv::LINE_AA);
    cv::ellipse(img, cv::Point(r.x + rr, r.y + rr), cv::Size(rr, rr), 0, 180, 270, c, thickness, cv::LINE_AA);
    cv::ellipse(img, cv::Point(r.x + r.width - rr - 1, r.y + rr), cv::Size(rr, rr), 0, 270, 360, c, thickness, cv::LINE_AA);
    cv::ellipse(img, cv::Point(r.x + r.width - rr - 1, r.y + r.height - rr - 1),
                cv::Size(rr, rr), 0, 0, 90, c, thickness, cv::LINE_AA);
    cv::ellipse(img, cv::Point(r.x + rr, r.y + r.height - rr - 1), cv::Size(rr, rr), 0, 90, 180, c, thickness, cv::LINE_AA);
}

// 半透明圆角面板（"毛玻璃"效果：只混这一块，成本可控）
inline void blendRound(cv::Mat& img, const cv::Rect& r, int rad,
                       const cv::Scalar& c, double alpha)
{
    cv::Rect rr = r & cv::Rect(0, 0, img.cols, img.rows);
    if (rr.width <= 1 || rr.height <= 1) return;
    cv::Mat mask = cv::Mat::zeros(rr.size(), CV_8U);
    fillRound(mask, cv::Rect(r.x - rr.x, r.y - rr.y, r.width, r.height),
              rad, cv::Scalar(255), cv::FILLED);

    cv::Mat mf;
    mask.convertTo(mf, CV_32F, alpha / 255.0);
    cv::Mat m3;
    cv::cvtColor(mf, m3, cv::COLOR_GRAY2BGR);

    cv::Mat roi = img(rr), roiF;
    roi.convertTo(roiF, CV_32F);
    cv::Mat ones(m3.size(), CV_32FC3, cv::Scalar::all(1.0));
    cv::Mat colF(m3.size(), CV_32FC3, cv::Scalar(c[0], c[1], c[2]));
    cv::Mat out = roiF.mul(ones - m3) + colF.mul(m3);
    out.convertTo(roi, CV_8U);
}

// ---------------- 背景 ----------------
inline void gradient(cv::Mat& img, const cv::Scalar& top, const cv::Scalar& bot)
{
    for (int y = 0; y < img.rows; ++y) {
        double t = (double)y / std::max(1, img.rows - 1);
        img.row(y).setTo(cv::Scalar(top[0] + (bot[0] - top[0]) * t,
                                    top[1] + (bot[1] - top[1]) * t,
                                    top[2] + (bot[2] - top[2]) * t));
    }
}

// 柔和径向光斑（先把 64x64 的小图算好再放大混合，成本可忽略）
inline void glow(cv::Mat& img, const cv::Point& center, int radius,
                 const cv::Scalar& c, double alpha)
{
    cv::Rect r(center.x - radius, center.y - radius, radius * 2, radius * 2);
    r &= cv::Rect(0, 0, img.cols, img.rows);
    if (r.width <= 1 || r.height <= 1) return;

    const int N = 64;
    cv::Mat g(N, N, CV_32FC3);
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            double dx = (x + 0.5) / N * 2.0 - 1.0, dy = (y + 0.5) / N * 2.0 - 1.0;
            double d = std::sqrt(dx * dx + dy * dy);
            double k = (d >= 1.0) ? 0.0 : std::pow(1.0 - d, 2.2) * alpha;
            g.at<cv::Vec3f>(y, x) = cv::Vec3f((float)k, (float)k, (float)k);
        }
    }
    cv::Mat scaled;
    cv::resize(g, scaled, r.size(), 0, 0, cv::INTER_LINEAR);

    cv::Mat roi = img(r), roiF;
    roi.convertTo(roiF, CV_32F);
    cv::Mat ones(scaled.size(), CV_32FC3, cv::Scalar::all(1.0));
    cv::Mat colF(scaled.size(), CV_32FC3, cv::Scalar(c[0], c[1], c[2]));
    cv::Mat out = roiF.mul(ones - scaled) + colF.mul(scaled);
    out.convertTo(roi, CV_8U);
}

// ---------------- 文字 ----------------
inline cv::Size textSize(const std::string& s, double scale, int thick = 1,
                         int font = cv::FONT_HERSHEY_DUPLEX)
{
    int baseline = 0;
    return cv::getTextSize(s, font, scale, thick, &baseline);
}
// align: 0=左(org 为基线左端) 1=居中 2=右对齐
inline void text(cv::Mat& img, const std::string& s, const cv::Point& org, double scale,
                 const cv::Scalar& col, int thick = 1, int align = 0, bool shadow = false,
                 int font = cv::FONT_HERSHEY_DUPLEX)
{
    cv::Size ts = textSize(s, scale, thick, font);
    int x = org.x;
    if (align == 1) x -= ts.width / 2;
    else if (align == 2) x -= ts.width;
    if (shadow)
        cv::putText(img, s, cv::Point(x + 1, org.y + 2), font, scale,
                    cv::Scalar(0, 0, 0), thick + 2, cv::LINE_AA);
    cv::putText(img, s, cv::Point(x, org.y), font, scale, col, thick, cv::LINE_AA);
}

// ---------------- 状态芯片（顶栏右侧） ----------------
inline int chipWidth(const std::string& label, double scale = 0.44)
{
    return textSize(label, scale, 1).width + 42;
}

inline void chip(cv::Mat& img, const cv::Rect& r, const std::string& label, bool on,
                 const cv::Scalar& accent)
{
    const Palette& P = palette();
    blendRound(img, r, r.height / 2, P.panel, 0.85);
    fillRound(img, r, r.height / 2, mix(P.panelEdge, accent, on ? 0.55 : 0.0), 1);
    cv::circle(img, cv::Point(r.x + 16, r.y + r.height / 2), 4,
               on ? accent : P.textDim, cv::FILLED, cv::LINE_AA);
    text(img, label, cv::Point(r.x + 28, r.y + r.height / 2 + 5), 0.44,
         on ? P.text : P.textDim, 1);
}

} // namespace uitheme

// ================= 中文文字 =================
// cv::putText 只有 Hershey 矢量字体，既画不了中文也画不了图标。
// 这里用 Windows GDI（微软雅黑）把一行字画成灰度覆盖图，再混到 Mat 上；
// 结果按 (文字, 字号) 缓存，所以每帧只是几次小图混合，不拼性能。
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <map>

namespace uitheme {

inline std::wstring utf8ToW(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

// 宇高：文字行高（px）→ 基线以上大概多高
inline int cjkAscent(int px) { return (int)(px * 0.86f); }

// 返回一张白字黑底的灰度覆盖图（带 3px 上边距、2px 左边距）
inline const cv::Mat& cjkMask(const std::string& utf8, int px)
{
    static std::map<std::string, cv::Mat> cache;
    static const std::string tag = "|cjk|";
    std::string key = std::to_string(px) + tag + utf8;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    std::wstring w = utf8ToW(utf8);
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    HFONT font = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             L"Microsoft YaHei");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(dc, w.c_str(), (int)w.size(), &sz);
    int tw = (std::max)(8, (int)sz.cx + 4);
    int th = (std::max)(8, (int)sz.cy + 6);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = tw;
    bi.bmiHeader.biHeight = -th;          // 负高度 = 自上而下，和 Mat 一致
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    RECT rc = {0, 0, tw, th};
    HBRUSH br = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(dc, &rc, br);
    DeleteObject(br);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    TextOutW(dc, 2, 3, w.c_str(), (int)w.size());
    GdiFlush();

    cv::Mat mask(th, tw, CV_8UC1);
    const unsigned char* src = (const unsigned char*)bits;
    for (int y = 0; y < th; ++y) {
        unsigned char* dst = mask.ptr<unsigned char>(y);
        const unsigned char* s = src + (size_t)y * tw * 4;
        for (int x = 0; x < tw; ++x) {
            // 白字黑底，取亮度当覆盖率（BGR 三通道一样，取 B 就行）
            dst[x] = s[x * 4];
        }
    }

    SelectObject(dc, oldBmp);
    SelectObject(dc, oldFont);
    DeleteObject(bmp);
    DeleteObject(font);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);

    cv::Mat& slot = cache[key];
    slot = mask;
    return slot;
}

inline int textWidthCN(const std::string& utf8, int px)
{
    return (std::max)(4, cjkMask(utf8, px).cols - 4);
}

// org.y 是基线（和 putText 一致）， org.x 按 align 解释
inline void textCN(cv::Mat& img, const std::string& utf8, const cv::Point& org, int px,
                   const cv::Scalar& col, int align = 0, bool shadow = false)
{
    if (utf8.empty()) return;
    const cv::Mat& m = cjkMask(utf8, px);
    int x = org.x - 2;
    if (align == 1) x = org.x - m.cols / 2 - 2;
    else if (align == 2) x = org.x - m.cols - 2;
    int y = org.y - cjkAscent(px) - 3;

    // 带阴影的版本：先在右下 2px 处盖一层黑色，再盖正文
    if (shadow) {
        for (int dy = 0; dy < m.rows; ++dy) {
            int iy = y + dy + 2;
            if (iy < 0 || iy >= img.rows) continue;
            const unsigned char* mp = m.ptr<unsigned char>(dy);
            unsigned char* ip = img.ptr<unsigned char>(iy);
            for (int dx = 0; dx < m.cols; ++dx) {
                int ix = x + dx + 2;
                if (ix < 0 || ix >= img.cols) continue;
                int a = mp[dx];
                if (!a) continue;
                unsigned char* p = ip + ix * 3;
                for (int k = 0; k < 3; ++k) p[k] = (unsigned char)(p[k] * (255 - a * 0.6) / 255);
            }
        }
    }
    for (int dy = 0; dy < m.rows; ++dy) {
        int iy = y + dy;
        if (iy < 0 || iy >= img.rows) continue;
        const unsigned char* mp = m.ptr<unsigned char>(dy);
        unsigned char* ip = img.ptr<unsigned char>(iy);
        for (int dx = 0; dx < m.cols; ++dx) {
            int ix = x + dx;
            if (ix < 0 || ix >= img.cols) continue;
            int a = mp[dx];
            if (!a) continue;
            unsigned char* p = ip + ix * 3;
            p[0] = (unsigned char)((p[0] * (255 - a) + col[0] * a) / 255);
            p[1] = (unsigned char)((p[1] * (255 - a) + col[1] * a) / 255);
            p[2] = (unsigned char)((p[2] * (255 - a) + col[2] * a) / 255);
        }
    }
}

// 中文版状态芯片（顶栏右上）
// px 是文字高度；圆点/内边距随 px 等比缩放，全屏放大时芯片不会头重脚轻。
inline int chipWidthCN(const std::string& label, int px = 15)
{
    return textWidthCN(label, px) + (int)std::lround(px * 2.8f);
}

inline void chipCN(cv::Mat& img, const cv::Rect& r, const std::string& label, bool on,
                   const cv::Scalar& accent, int px = 15)
{
    const Palette& P = palette();
    const float k = px / 15.0f;
    blendRound(img, r, r.height / 2, P.panel, 0.85);
    fillRound(img, r, r.height / 2, mix(P.panelEdge, accent, on ? 0.55 : 0.0), 1);
    cv::circle(img, cv::Point(r.x + (int)std::lround(16 * k), r.y + r.height / 2),
               std::max(2, (int)std::lround(4 * k)),
               on ? accent : P.textDim, cv::FILLED, cv::LINE_AA);
    textCN(img, label, cv::Point(r.x + (int)std::lround(28 * k), r.y + r.height / 2 + (int)std::lround(5 * k)),
           px, on ? P.text : P.textDim);
}

} // namespace uitheme
#endif // _WIN32
