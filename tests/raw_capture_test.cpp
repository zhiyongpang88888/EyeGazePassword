#include "../src/RawCapture.h"
#include <cassert>
#include <iostream>

int main() {
    RawCapture capture("work/capture_test");
    cv::Mat frame(20, 30, CV_8UC3, cv::Scalar(35, 55, 80));
    cv::circle(frame, cv::Point(8, 12), 3, cv::Scalar(10, 20, 30), cv::FILLED);
    auto path1 = capture.save(frame, 1);
    auto path2 = capture.save(frame, 1);
    assert(path1 != path2);
    cv::Mat saved = cv::imread(path1);
    assert(saved.size() == frame.size() && cv::norm(saved, frame, cv::NORM_INF) == 0);
    bool rejected = false;
    try { capture.save(frame, 0); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    std::cout << "Raw capture test passed\n";
}
