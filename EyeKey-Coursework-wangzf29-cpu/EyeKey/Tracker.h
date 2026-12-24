#pragma once
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/objdetect.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <string>

using Vec = cv::Point2f;
struct Signal {
    bool valid = false;
    Vec gaze, nose, left, right;
    float opening = 0, span = 0;
};

class Tracker {
    cv::CascadeClassifier detector;
    cv::dnn::Net net;
    cv::Rect crop;
    int failed = 0;

    static cv::Rect square(Vec center, float size, cv::Size frame) {
        int side = std::min({int(size),frame.width,frame.height});
        int x = std::clamp(int(center.x)-side/2,0,frame.width-side);
        int y = std::clamp(int(center.y)-side/2,0,frame.height-side);
        return {x,y,side,side};
    }
public:
    bool load() {
        net = cv::dnn::readNetFromONNX("models/face.onnx");
        return !net.empty() && detector.load("models/front.xml");
    }

    Signal read(const cv::Mat& frame) {
        if (crop.empty() || (crop & cv::Rect(0,0,frame.cols,frame.rows))!=crop) {
            cv::Mat gray;
            cv::cvtColor(frame,gray,cv::COLOR_BGR2GRAY);
            cv::equalizeHist(gray,gray);
            std::vector<cv::Rect> faces;
            detector.detectMultiScale(gray,faces,1.12,4,cv::CASCADE_FIND_BIGGEST_OBJECT,{64,64});
            if (faces.empty()) return {};
            auto f=*std::max_element(faces.begin(),faces.end(),
                [](cv::Rect a,cv::Rect b){return a.area()<b.area();});
            crop=square(Vec(f.x+f.width*.5f,f.y+f.height*.50f),1.45f*f.width,frame.size());
        }
        net.setInput(cv::dnn::blobFromImage(frame(crop),1./255,{256,256},{},true));
        std::vector<cv::Mat> output;
        net.forward(output,std::vector<cv::String>{"v473","v472"});
        if (output[1].ptr<float>()[0]<1.5f) {
            if (++failed>=2) crop={};
            return {};
        }
        failed=0;
        const float* data=output[0].ptr<float>();
        auto pt=[&](int i) {
            return Vec(crop.x+data[3*i]*crop.width/256.f,crop.y+data[3*i+1]*crop.height/256.f);
        };
        Signal s;
        s.left=pt(468);
        s.right=pt(473);
        s.nose=pt(1);
        s.span=float(cv::norm(pt(33)-pt(263)));
        if (s.span<40 || !std::isfinite(s.span)) {crop={};return {};}
        // 通过眼角建立局部坐标，降低脸部在画面中平移和倾斜的影响。
        auto eye=[&](int a,int b,int top,int bottom,Vec iris) {
            Vec axis=pt(b)-pt(a);
            float length2=std::max(1.f,axis.dot(axis));
            Vec down(-axis.y,axis.x);
            Vec delta=iris-(pt(a)+pt(b))*.5f;
            float gap=(pt(bottom)-pt(top)).dot(down)/length2;
            s.opening+=gap*.5f;
            return Vec(delta.dot(axis)/length2,delta.dot(down)/length2);
        };
        s.gaze=(eye(33,133,159,145,s.left)+eye(362,263,386,374,s.right))*.5f;
        // 下一帧沿脸部轮廓跟踪，丢失后重新检测。
        Vec center=(pt(10)+pt(152)+pt(234)+pt(454))*.25f;
        float side=1.34f*float(std::max(cv::norm(pt(10)-pt(152)),cv::norm(pt(234)-pt(454))));
        if (!std::isfinite(side) || side<70) {crop={};return {};}
        crop=square(center,side,frame.size());
        s.valid=std::isfinite(s.opening) && std::abs(s.gaze.x)<.6f && std::abs(s.gaze.y)<.6f;
        return s;
    }
};
