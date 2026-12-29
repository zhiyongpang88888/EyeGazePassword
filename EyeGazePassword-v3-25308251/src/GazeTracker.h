#pragma once
#include <opencv2/opencv.hpp>

// 单只眼睛的检测结果（相对人脸框的坐标）
struct EyeInfo {
    cv::Rect box;        // 眼睛在整幅图像中的矩形
    cv::Point2f pupil;   // 瞳孔中心（整幅图像坐标）
    bool hasPupil = false;
};

// 控制模式：融合（头+眼）/ 只用眼睛 / 只用头部
enum class ControlMode { Fused = 0, EyeOnly = 1, HeadOnly = 2 };

// 引导式标定结果：把原始通道值直接映射到"键盘归一化坐标"。
// 键盘是 3 列 x 4 行：
//   x: 左/中/右列中心约为 -2/3, 0, +2/3，列分界 ±1/3
//   y: 四行中心约为 -3/4, -1/4, +1/4, +3/4，行分界 -1/2, 0, +1/2
// 其中键 "5"（第 2 行第 2 列）的中心定为 (0, -1/4)，这样视线落点与
// 屏幕上画出的键位置一致，而不是只按"中心/上下左右"做粗略归一化。
// 每个通道独立有效，某个通道标定失败时可以保留旧值或退回自动量程。
struct CalibData {
    bool eyeValid = false;
    bool headValid = false;

    // 原始特征中心（标定时键5位置的原始值）
    cv::Point2f eyeCenter{0.f, 0.f};
    cv::Point2f headCenter{0.f, 0.f};

    // 分段线性斜率：原始值落在中心左侧/右侧、上方/下方分别使用不同斜率。
    // 这样即使左右眼运动幅度不完全对称，也能把每个标定键的中心映射到正确位置。
    float eyeXL = 0.f, eyeXR = 0.f, eyeYU = 0.f, eyeYD = 0.f;
    float headXL = 0.f, headXR = 0.f, headYU = 0.f, headYD = 0.f;

    // 头部通道的参考点/结构偏置在标定时被冻结，保存后下次启动恢复，
    // 否则同一份标定在同一坐姿下也会因为参考点不同而整体偏移。
    cv::Point2f headRef{0.f, 0.f};
    cv::Point2f poseBias{0.f, 0.f};

    // 头部特征由“平移 + 转头”按 headTurnW 合成；标定后这几个权重/开关也固定下来，
    // 否则按 K 标定后再去拖 TURN 滑杆会改变特征定义，让已经标好的映射失准。
    // 这些值在重新标定后才会更新；界面会提示“重新标定后生效”。
    float headTurnW = 0.35f;
    bool  headPoseEnabled = true;
};

// 一帧的检测结果
struct TrackResult {
    bool faceFound = false;
    cv::Rect faceBox;
    std::vector<EyeInfo> eyes;
    cv::Point2f gazeEye  = {0.f, 0.f};  // 眼睛分量，[-1,1]
    cv::Point2f gazeHead = {0.f, 0.f};  // 头部分量，[-1,1]
    cv::Point2f rawEye   = {0.f, 0.f};  // 未扣结构偏置的原始眼动（标定/调试）
    cv::Point2f rawHead  = {0.f, 0.f};  // 未做自动量程的原始头动
    bool poseFresh = false;             // 本帧姿态项是新测的（false=丢检保持）
    float pupilConf = 0.f;              // 本帧瞳孔检出置信度 0..1
    bool geoRecentered = false;         // 本帧刚刚检测到相机-人脸几何变化并自动重取零位
    // 本帧融合权重（眼通道会按瞳孔置信度自动降权，界面上能看到）
    float eyeWeight = 0.f;
    float headWeight = 0.f;
    // 当前模式下的控制量，范围 [-1,1]，(0,0) 表示待机区 —— 九宫格只消费这一个
    cv::Point2f gaze = {0.f, 0.f};
    // true: gaze/gazeEye/gazeHead 已经是"键盘归一化坐标"（用引导式标定直接映射）
    // false: 旧的自动量程坐标，界面使用旧的格子分界
    bool keyCoords = false;
};

// 【任务2/3/4】人脸检测 + 人眼检测 + 视线估计（眼睛 + 头部双通道融合）
//
// 视线在人体上的真实分解是 world ≈ head + eye（小角度下头姿角与眼球角直接相加），
// 所以这里把两条通道分别估出来再融合：
//   眼通道：瞳孔在眼框中的相对位置（眼球相对头的转角）
//   头通道：脸框相对中立位的位移（头的平移）+ 眼中点在脸框内的相对位置（头的转角）
// 两条通道都按"镜像所见即所得"约定：向右/向下为正。
class GazeTracker {
public:
    // 融合权重：两者相关运动时约等于把眼睛量程原样保留，单独用某一通道时仍够得着边缘格
    static constexpr float kEyeWeight  = 0.55f;
    static constexpr float kHeadWeight = 0.55f;

    // 键盘归一化坐标里，键 "5" 的中心位置（也是标定的中心目标点）
    static constexpr float kKeyCenterX = 0.0f;
    static constexpr float kKeyCenterY = -0.25f;

    // 头通道内部：平移是主力（信噪比高），转角项只有脸宽的百分之几，只当辅助
    static constexpr float kTransWeight = 0.70f;
    static constexpr float kPoseWeight  = 0.30f;

    // cascadeDir: haarcascade xml 文件所在目录
    bool load(const std::string& cascadeDir);

    // 输入 BGR 帧，输出检测结果
    TrackResult process(const cv::Mat& frame);

    void setControlMode(ControlMode m) { mode_ = m; }
    ControlMode controlMode() const { return mode_; }

    // 把当前姿态设为中立位/零位（按键 C 触发）：脸位置、眼中点结构偏置、瞳孔零位一起重取
    void resetHeadReference() { headRefInit_ = false; poseBiasInit_ = false; eyeCenterRefInit_ = false; }

    void setPoseEnabled(bool on) { poseEnabled_ = on; }
    bool poseEnabled() const { return poseEnabled_; }

    // ---------- 引导式标定（先眼通道 5 点，再头通道 5 点） ----------
    void startCalibration();                 // 按键 K / 菜单
    void cancelCalibration();                // 标定中按 ESC
    bool isCalibrating() const { return calibPhase_ != CalibPhase::Idle; }
    bool calibrationValid() const { return calib_.eyeValid || calib_.headValid; }
    bool hasEyeCalibration() const { return calib_.eyeValid; }
    bool hasHeadCalibration() const { return calib_.headValid; }
    bool calibLastEyeOk() const { return calibEyeOk_; }
    bool calibLastHeadOk() const { return calibHeadOk_; }
    bool calibHeadPhase() const { return calibIndex_ >= kCalibSteps; }
    bool calibPreparing() const { return calibPhase_ == CalibPhase::Prepare; }
    int calibStep() const { return calibIndex_ % kCalibSteps; }
    int calibTotal() const { return kCalibSteps; }
    float calibProgress() const;             // 当前点采集进度 0..1
    void calibTargetCell(int& r, int& c) const;
    bool consumeCalibFinished();

    void recenterCalibration();              // 按键 C：以当前姿态重取零位

    // ---------- 头部参考强度（界面上的 +/- 按钮可调）----------
    // headGain：头部通道总增益。眼通道单独不够准时把它调大，让头当"主力参考"。
    // turnWeight：头通道内部"转头"与"平移"的比例，其余（1-w）给平移。
    static constexpr float kHeadGainMin = 0.4f, kHeadGainMax = 2.4f;
    static constexpr float kTurnWMin    = 0.0f, kTurnWMax    = 0.8f;
    void  setHeadGain(float g);
    float headGain() const { return headGain_; }
    void  setTurnWeight(float w);
    float turnWeight() const { return turnW_; }
    // 自适应增益 / 瞳孔置信度（HUD 调试用）
    cv::Point2f autoGain() const { return cv::Point2f(autoGainX_, autoGainY_); }
    float pupilConfidence() const { return pupilConf_; }
    void clearCalibration();                 // 按键 X：回到自动量程
    bool loadCalibration(const std::string& path);
    bool saveCalibration(const std::string& path) const;
    const CalibData& calibration() const { return calib_; }

private:
    friend struct CalibTestAccess;   // 仅用于离线标定映射测试

    cv::CascadeClassifier faceCascade_;
    cv::CascadeClassifier eyeCascade_;

    // 在眼睛 ROI 内找瞳孔：CLAHE + 去高光 + 连通域形状筛选，prior 为上一帧位置先验
    bool findPupil(const cv::Mat& gray, const cv::Rect& eyeRoi,
                   const cv::Point2f& prior, bool hasPrior,
                   cv::Point2f& pupilOut, float& confOut);

    // 头部方向：平移 + 转角两个子项，rawOut 返回未量程的原始头动（供标定用）
    cv::Point2f estimateHead(const TrackResult& r, bool& poseFresh, cv::Point2f& rawOut);

    // 自动量程：用历史极值把实际范围拉伸到 [-1,1]（简化版标定）
    static float autoRange(float v, float& ext, float floorVal, float gain = 1.f);

    // 90 分位（自适应量程/增益用）：不受单帧突跳影响，比 max 稳得多
    static float percentile90(std::vector<float> v);

    // ---------- 引导式标定状态 ----------
    enum class CalibPhase { Idle, Prepare, Settle, Collect };
    static constexpr int kCalibSteps          = 5;
    static constexpr int kCalibPrepareFrames  = 30;
    static constexpr int kCalibSettleFrames   = 15;
    static constexpr int kCalibCollectFrames  = 40;
    static constexpr int kCalibMinSamples     = 15;
    static constexpr float kMinEyeScale       = 0.08f;
    static constexpr float kMinHeadScale      = 0.012f;

    CalibData calib_;
    CalibPhase calibPhase_ = CalibPhase::Idle;
    int calibIndex_ = 0;                 // 0..2*kCalibSteps-1
    int calibPhaseFrames_ = 0;
    bool calibFinished_ = false;
    bool calibEyeOk_ = false;            // 本次标定的眼通道是否成功
    bool calibHeadOk_ = false;           // 本次标定的头通道是否成功
    bool calibFreezeRef_ = false;        // 头相位期间冻结中立位，保证幅度可测
    cv::Point2f rawEye_{0.f, 0.f};
    cv::Point2f rawHead_{0.f, 0.f};
    std::vector<cv::Point2f> calibEyeSamples_[kCalibSteps];
    std::vector<cv::Point2f> calibHeadSamples_[kCalibSteps];

    void updateCalibration(const cv::Point2f& eye, const cv::Point2f& head,
                           bool eyeOk, bool headOk);
    void finishCalibration();
    void resetUncalibratedRefs();   // 只重置未标定通道的零位，避免破坏已标定通道
    static float medianValue(std::vector<float>& v);
    static cv::Point2f medianPoint(std::vector<cv::Point2f>& v);

    // ---------- 人脸跟踪（减少 Haar 框逐帧抖动/误检） ----------
    cv::Rect lastFaceBox_{};
    bool lastFaceValid_ = false;
    int framesNoFace_ = 0;

    // ---------- 眼通道状态 ----------
    // 眼通道状态
    cv::Point2f smoothGaze_{0.f, 0.f};   // 指数滑动平均后的视线
    // 固定眼窗：尺寸只由脸宽决定，中心慢速跟随（带回差），瞳孔在窗内的偏移才是真实眼动。
    // 旧实现用 Haar 眼框做归一化基准，而 Haar 眼框会跟着虹膜一起动，信号被抵消。
    cv::Point2f eyeWinCenter_[2] = {{0.f, 0.f}, {0.f, 0.f}};
    bool eyeWinInit_ = false;
    cv::Point2f lastPupil_[2] = {{0.f, 0.f}, {0.f, 0.f}};
    bool lastPupilOk_[2] = {false, false};
    cv::Point2f eyeCenterRef_{0.f, 0.f}; // 眼通道中性零位（带回差，持续斜视不衰减）
    bool eyeCenterRefInit_ = false;
    int eyeRefN_ = 0;
    bool eyeRawInit_ = false;            // 是否已有上一帧眼原始值（单帧突跳抑制用）
    std::vector<float> eyeMagX_, eyeMagY_;  // 眼通道 |偏移| 历史（自适应量程）
    float eyeScaleX_ = 0.30f, eyeScaleY_ = 0.30f;
    int framesNoTarget_ = 0;             // 连续没有 Haar 眼框的帧数
    int geoCooldown_ = 0;                // 重取零位后的冷却帧数（防重复触发）
    int framesLostEyes_ = 0;             // 连续没检到眼睛的帧数
    float pupilConf_ = 0.f;              // 平滑后的瞳孔置信度

    // ---------- 头通道可调参数 ----------
    float headGain_ = 1.15f;     // 头部总增益（1.0 = 原设计；调大 = 更依赖头部参考）
    float turnW_    = 0.35f;     // 头通道里"转头"占比（kPoseWeight 的初值即 0.30）

    // ---------- 头通道状态 ----------
    ControlMode mode_ = ControlMode::Fused;
    bool poseEnabled_ = true;
    cv::Point2f headRef_{0.f, 0.f};      // 头部中立位（像素）
    bool headRefInit_ = false;
    int headRefN_ = 0;                   // 中立位收敛期计数
    cv::Point2f poseBias_{0.f, 0.f};     // 眼中点在脸框内的结构偏置
    bool poseBiasInit_ = false;
    int poseBiasN_ = 0;                  // 结构偏置收敛期计数
    cv::Point2f lastPose_{0.f, 0.f};     // 姿态项保持值（丢检时用）
    int framesNoPose_ = 0;
    cv::Point2f smoothHead_{0.f, 0.f};
    float extTx_ = 0.10f, extTy_ = 0.10f;   // 平移量程（脸宽的 10% 起步）
    float extPx_ = 0.006f, extPy_ = 0.006f; // 转角量程（脸宽的 0.6% 起步）

    // ---------- 输出 ----------
    // 自适应增益：把最近十几秒里用到的最远一眼拉到 ±1
    std::vector<float> magX_, magY_;
    float autoGainX_ = 1.f, autoGainY_ = 1.f;

    // ---------- 几何变化检测（换坐姿 / 折叠角度变化） ----------
    float geoRefW_ = 0.f, geoRefPitch_ = 0.f;
    bool geoInit_ = false;
    int geoMismatch_ = 0;

    cv::Point2f lastCtl_{0.f, 0.f};
};
