// GazeTracker.h —— 人脸 / 人眼 / 瞳孔 / 视线特征提取（任务 2、3、4 的算法核心）
// 设计原则：只依赖 cv::Mat，不关心界面，方便以后移植或单独测试。
#pragma once
#include <opencv2/opencv.hpp>
#include <string>

struct EyeInfo {
    cv::Rect2f box;            // 平滑后的眼框（整幅图像坐标）
    cv::Point2f pupil;         // 瞳孔质心（整幅图像坐标）
    bool pupilValid = false;
    bool open = true;          // 睁眼检测（供眨眼检测使用）
    float nx = 0.f, ny = 0.f;  // 瞳孔相对眼框中心的归一化偏移
};

struct TrackResult {
    bool faceValid = false;
    cv::Rect2f face;
    int eyeCount = 0;          // 本帧实际检出的眼睛数
    bool eyesHeld = false;     // 眼睛短暂丢检时沿用历史眼框
    bool eyesGeom = false;     // 级联未检出眼睛，眼框由人脸框比例估计（几何兜底）
    bool eyesDnn = false;      // 眼框来自 YuNet 关键点
    EyeInfo eyes[2];
    int pupilCount = 0;
    int openEyes = 0;
    bool gazeValid = false;
    float gx = 0.f, gy = 0.f;  // 两眼平均后的视线特征，约 [-1,1]
    float hx = 0.f;            // 头动特征：鼻尖相对人脸框中心的横向偏移（按半脸宽归一化）
    bool headValid = false;    // YuNet 检出鼻尖时有效（Haar 路径无关键点，恒为 false）
    double procMs = 0;
};

class GazeTracker {
public:
    // cascadeDir: Haar xml 目录；yunetModel: YuNet ONNX 路径（文件存在且 OpenCV 带 dnn 模块时启用）
    bool load(const std::string& cascadeDir, std::string& err, const std::string& yunetModel = "");
    TrackResult process(const cv::Mat& frame);
    void draw(cv::Mat& canvas, const TrackResult& r) const;
    void reset();
    const char* detectorName() const { return useYunet_ ? "YuNet" : "Haar"; }

    // 可调参数
    double faceScaleFactor = 1.1;
    int    faceMinNeighbors = 5;
    int    faceMinSize = 72;
    double eyeScaleFactor = 1.08;
    int    eyeMinNeighbors = 4;
    double smoothAlpha = 0.35;   // 框的指数平滑系数
    int    holdFrames = 10;      // 眼睛丢检后最多沿用历史框的帧数

private:
    cv::CascadeClassifier faceCas_, eyeCas_, openCas_;
    cv::Ptr<cv::FaceDetectorYN> yunet_;
    bool useYunet_ = false;
    cv::Point2f eyeLm_[2];      // YuNet 给出的双眼中心
    cv::Point2f noseLm_;        // YuNet 给出的鼻尖关键点（头动特征来源）
    bool lmValid_ = false;
    float hxS_ = 0;             // 头动特征的指数平滑值
    bool hasHx_ = false;
    cv::Rect2f faceS_;
    bool hasFace_ = false;
    cv::Rect2f eyeS_[2];
    int hasEyes_ = 0;
    int hold_ = 0;
    bool findPupil(const cv::Mat& grayEye, cv::Point2f& pupil) const;
};
