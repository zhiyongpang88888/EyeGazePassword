// tests/yunetdiag.cpp —— 测试 YuNet 人脸检测（含眼/鼻/嘴角 5 个关键点）在本机各分辨率下的表现
#include <opencv2/opencv.hpp>
#include <iostream>
using namespace cv;

int main(int argc, char** argv) {
    int cam = argc > 1 ? std::stoi(argv[1]) : 0;
    for (Size res : {Size(640, 480), Size(1280, 720), Size(1920, 1080)}) {
        VideoCapture cap(cam, CAP_DSHOW);
        if (!cap.isOpened()) { std::cout << "camera open failed\n"; return 1; }
        cap.set(CAP_PROP_FRAME_WIDTH, res.width); cap.set(CAP_PROP_FRAME_HEIGHT, res.height);
        Mat f; for (int i = 0; i < 10; i++) cap >> f;
        cap >> f; imwrite("logs/yunet_raw.jpg", f);
        std::cout << "\n== " << f.cols << "x" << f.rows << " ==\n";
        Ptr<FaceDetectorYN> det = FaceDetectorYN::create("data/models/face_detection_yunet_2023mar.onnx", "", f.size(), 0.3, 0.3, 5000);
        int hits = 0, n = 15; double ms = 0; Mat last;
        for (int k = 0; k < n; k++) {
            cap >> f; if (f.empty()) break;
            det->setInputSize(f.size());
            int64 t0 = getTickCount();
            Mat faces; det->detect(f, faces); Mat fc; det->detect(f, fc);
            ms += (getTickCount() - t0) / getTickFrequency() * 1000;
            if (!faces.empty()) { hits++; last = faces.clone(); }
        }
        std::cout << "detected " << hits << "/" << n << "  avg " << ms / n << " ms\n";
        if (!last.empty()) {
            for (int i = 0; i < last.rows; i++) {
                std::cout << "  face x=" << last.at<float>(i, 0) << " y=" << last.at<float>(i, 1) << " w=" << last.at<float>(i, 2) << " h=" << last.at<float>(i, 3)
                          << " score=" << last.at<float>(i, 14) << "\n";
                for (int j = 0; j < 5; j++) std::cout << "    lm" << j << " (" << last.at<float>(i, 4 + 2 * j) << "," << last.at<float>(i, 5 + 2 * j) << ")\n";
            }
        }
        cap.release();
    }
    return 0;
}
