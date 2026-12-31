// tests/eyedebug.cpp —— 诊断：不同分辨率 / 放大 / 均衡化 / 几何兜底 下的眼睛与瞳孔检测
#include <opencv2/opencv.hpp>
#include <iostream>
using namespace cv;

static void findPupil(const Mat& eye, Point2f& pupil, double& darkRatio) {
    Mat g; resize(eye, g, Size(), 3.0, 3.0, INTER_CUBIC);
    GaussianBlur(g, g, Size(5, 5), 0);
    Mat mask; threshold(g, mask, 0, 255, THRESH_BINARY_INV | THRESH_OTSU);
    darkRatio = countNonZero(mask) / (double)mask.total();
    Mat labels, stats, cents; int n = connectedComponentsWithStats(mask, labels, stats, cents, 8);
    int best = -1; double bestScore = -1;
    for (int i = 1; i < n; i++) {
        double a = stats.at<int>(i, CC_STAT_AREA);
        double w = stats.at<int>(i, CC_STAT_WIDTH), h = stats.at<int>(i, CC_STAT_HEIGHT);
        bool border = stats.at<int>(i, CC_STAT_LEFT) <= 1 || stats.at<int>(i, CC_STAT_TOP) <= 1 ||
                      stats.at<int>(i, CC_STAT_LEFT) + w >= g.cols - 1 || stats.at<int>(i, CC_STAT_TOP) + h >= g.rows - 1;
        double ar = std::max(w, h) / std::max(1.0, std::min(w, h));
        double score = a * (border ? 0.2 : 1.0) * (ar > 4 ? 0.3 : 1.0);
        if (score > bestScore) { bestScore = score; best = i; }
    }
    if (best < 0) return;
    pupil = Point2f((float)(cents.at<double>(best, 0) / 3.0), (float)(cents.at<double>(best, 1) / 3.0));
}

int main(int argc, char** argv) {
    int cam = argc > 1 ? std::stoi(argv[1]) : 0;
    CascadeClassifier faceCas("data/haarcascades/haarcascade_frontalface_alt2.xml");
    CascadeClassifier eyeCas("data/haarcascades/haarcascade_eye_tree_eyeglasses.xml");
    CascadeClassifier openCas("data/haarcascades/haarcascade_eye.xml");
    for (Size res : {Size(640, 480)}) {
        Mat f;
        if (argc > 2) f = imread(argv[2]); else { VideoCapture cap(cam, CAP_DSHOW); cap.set(CAP_PROP_FRAME_WIDTH, res.width); cap.set(CAP_PROP_FRAME_HEIGHT, res.height); for (int i = 0; i < 12; i++) cap >> f; }
        std::cout << "\n== request " << res << " got " << f.cols << "x" << f.rows << " mean=" << cv::mean(f)[0] << " ==\n";
        flip(f, f, 1);
        Mat gray; cvtColor(f, gray, COLOR_BGR2GRAY);
        Mat eq; equalizeHist(gray, eq);
        std::vector<Rect> faces;
        faceCas.detectMultiScale(eq, faces, 1.1, 5, 0, Size(72, 72));
        if (faces.empty()) { std::cout << "no face\n"; continue; }
        Rect F = faces[0]; for (auto& x : faces) if (x.area() > F.area()) F = x;
        std::cout << "face " << F << "\n";
        Rect roi((int)(F.x + 0.08 * F.width), (int)(F.y + 0.10 * F.height), (int)(0.84 * F.width), (int)(0.40 * F.height));
        Size ms(std::max(8, (int)(0.08 * F.width)), std::max(6, (int)(0.05 * F.height)));
        std::vector<Rect> e;
        eyeCas.detectMultiScale(eq(roi), e, 1.05, 3, 0, ms); std::cout << "  glasses(eq) " << e.size() << "\n";
        Mat up; resize(eq(roi), up, Size(), 2, 2, INTER_CUBIC);
        std::vector<Rect> e2; eyeCas.detectMultiScale(up, e2, 1.05, 3, 0, Size(ms.width * 2, ms.height * 2));
        std::cout << "  glasses(eq,x2) " << e2.size() << "\n";
        for (auto& r : e2) std::cout << "     " << r << "\n";
        std::vector<Rect> e3; openCas.detectMultiScale(up, e3, 1.05, 3, 0, Size(ms.width * 2, ms.height * 2));
        std::cout << "  open(eq,x2) " << e3.size() << "\n";
        // 几何兜底：眼睛位于人脸框 37% 高度，左右各偏离中心 18%，宽 24%、高 13%
        Mat show = f.clone(); rectangle(show, F, Scalar(0, 255, 255), 2);
        Mat crops;
        for (int s = -1; s <= 1; s += 2) {
            float cx = F.x + F.width * (0.5f + 0.18f * s), cy = F.y + F.height * 0.37f;
            Rect eye((int)(cx - 0.12f * F.width), (int)(cy - 0.065f * F.height), (int)(0.24f * F.width), (int)(0.13f * F.height));
            Point2f p; double dr; findPupil(gray(eye), p, dr);
            std::cout << "  geom eye " << eye << " dark=" << dr << " pupil=" << p << "\n";
            rectangle(show, eye, Scalar(255, 200, 0), 2);
            circle(show, Point(eye.x + p.x, eye.y + p.y), 3, Scalar(0, 0, 255), -1);
            Mat c; resize(f(eye), c, Size(), 5, 5); crops.push_back(c);
        }
        imwrite("logs/debug_geom_" + std::to_string(F.width) + ".jpg", show);
        imwrite("logs/debug_crops_" + std::to_string(F.width) + ".jpg", crops);
    }
    return 0;
}
