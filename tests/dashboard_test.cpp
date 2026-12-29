#include "../src/Dashboard.h"
#include <cassert>
#include <iostream>

int main() {
    DashboardState s;
    s.header1 = "STABLE  SENS=2x  EYES=2  CELL=5";
    s.header2 = "C center  |  K calibrate  |  +/- sensitivity  |  M password";
    s.header3 = "RAW=(0.0123,-0.0456)";
    s.footer1 = "Mode: GAZE DEMO";
    s.footer2 = "PIN: ____";
    s.cell = 5; s.progress = 0.65; s.calibrationTarget = 1;
    const cv::Mat testFrames[] = {
        cv::Mat(1, 1, CV_8UC3, cv::Scalar(30, 40, 90)),
        cv::Mat(1000, 100, CV_8UC1, cv::Scalar(145)),
        cv::Mat(10, 2000, CV_8UC3, cv::Scalar(60, 80, 130)),
        cv::Mat(720, 1280, CV_8UC3, cv::Scalar(80, 90, 105))
    };
    for (const auto& frame : testFrames) {
        const cv::Mat result = renderDashboard(frame, s);
        assert(result.size() == cv::Size(960, 600));
        assert(result.type() == CV_8UC3);
        for (int digit = 1; digit <= 9; ++digit) {
            const auto r = dashboard::cellRect(digit);
            assert(r.x >= 0 && r.y >= dashboard::headerHeight);
            assert(r.x + r.width <= result.cols && r.y + r.height <= result.rows-dashboard::footerHeight);
        }
    }
    std::cout << "Dashboard layout passed for four frame sizes\n";
}
