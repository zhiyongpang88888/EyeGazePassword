// tests/make_testvideo.cpp —— 生成一段无人的灰度渐变测试视频，用于离线检查界面绘制
#include <opencv2/opencv.hpp>
int main() {
    cv::VideoWriter w("data/test_ui.avi", cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), 25, cv::Size(640, 480));
    if (!w.isOpened()) return 1;
    for (int f = 0; f < 40; f++) {
        cv::Mat m(480, 640, CV_8UC3);
        for (int y = 0; y < 480; y++) m.row(y).setTo(cv::Scalar(60 + y / 8, 80 + y / 8, 100 + y / 8));
        cv::putText(m, cv::format("test frame %d", f), {200, 240}, cv::FONT_HERSHEY_SIMPLEX, 1, {255, 255, 255}, 2);
        w << m;
    }
    return 0;
}
