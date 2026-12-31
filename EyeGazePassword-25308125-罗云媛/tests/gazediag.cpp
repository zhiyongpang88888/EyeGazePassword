// tests/gazediag.cpp —— 用正式的 GazeTracker 跑 6 秒，输出每帧检测状态与视线特征范围
#include "GazeTracker.h"
#include <iostream>
using namespace cv;

int main(int argc, char** argv) {
    int cam = argc > 1 ? std::stoi(argv[1]) : 0;
    VideoCapture cap(cam, CAP_DSHOW);
    if (!cap.isOpened()) { std::cout << "camera open failed\n"; return 1; }
    int W = argc > 2 ? std::stoi(argv[2]) : 1280, Hh = argc > 3 ? std::stoi(argv[3]) : 720; cap.set(CAP_PROP_FRAME_WIDTH, W); cap.set(CAP_PROP_FRAME_HEIGHT, Hh);
    GazeTracker tr; std::string err;
    if (!tr.load("data/haarcascades", err, "data/models/face_detection_yunet_2023mar.onnx")) { std::cout << err << "\n"; return 1; }
    int n = 0, face = 0, geom = 0, cas = 0, p0 = 0, p1 = 0, p2 = 0, gaze = 0, open[3] = {0, 0, 0};
    float gminx = 9, gmaxx = -9, gminy = 9, gmaxy = -9;
    Mat frame, saveShow, crops; bool saved = false;
    for (int k = 0; k < 90; k++) {
        cap >> frame; if (frame.empty()) break;
        flip(frame, frame, 1);
        TrackResult r = tr.process(frame);
        n++; face += r.faceValid; geom += r.eyesGeom; cas += (r.eyeCount == 2);
        (r.pupilCount == 0 ? p0 : r.pupilCount == 1 ? p1 : p2)++;
        open[r.openEyes]++; gaze += r.gazeValid;
        if (r.gazeValid) { gminx = std::min(gminx, r.gx); gmaxx = std::max(gmaxx, r.gx); gminy = std::min(gminy, r.gy); gmaxy = std::max(gmaxy, r.gy); }
        if (!saved && k == 20) { imwrite("logs/diag_raw.jpg", frame); std::cout << "raw mean=" << cv::mean(frame)[0] << "\n"; }
        if (!saved && k >= 20 && r.faceValid) {
            saveShow = frame.clone(); tr.draw(saveShow, r);
            imwrite("logs/diag_show.jpg", saveShow);
            for (int i = 0; i < 2; i++) { Rect e = Rect(r.eyes[i].box) & Rect(0, 0, frame.cols, frame.rows); Mat c; resize(frame(e), c, Size(), 4, 4); crops.push_back(c); }
            imwrite("logs/diag_crops.jpg", crops);
            Mat g; cvtColor(frame, g, COLOR_BGR2GRAY);
            for (int i = 0; i < 2; i++) { Rect e = Rect(r.eyes[i].box) & Rect(0, 0, frame.cols, frame.rows); Mat m; threshold(g(e), m, 0, 255, THRESH_BINARY_INV | THRESH_OTSU); std::cout << "eye " << i << " box=" << e << " dark=" << countNonZero(m) / (double)m.total() << "\n"; }
            saved = true;
        }
    }
    std::cout << "frames " << n << " face " << face << " cascade-eyes " << cas << " geom-eyes " << geom << " pupil0/1/2 " << p0 << "/" << p1 << "/" << p2
              << " open0/1/2 " << open[0] << "/" << open[1] << "/" << open[2] << " gaze " << gaze << "\n";
    std::cout << "gx range [" << gminx << "," << gmaxx << "] gy range [" << gminy << "," << gmaxy << "]\n";
    return 0;
}
