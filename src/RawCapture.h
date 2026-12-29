#pragma once
#include <opencv2/opencv.hpp>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>

// Opt-in only: save the unannotated mirrored frame, without overwriting a prior image.
class RawCapture {
public:
    explicit RawCapture(std::filesystem::path root = "captures") : root_(std::move(root)) {}
    std::string save(const cv::Mat& frame, int digit) {
        if (digit < 1 || digit > 9 || frame.empty()) throw std::invalid_argument("invalid capture");
        if (session_.empty()) {
            const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
            session_ = root_ / ("session_" + std::to_string(stamp));
        }
        std::filesystem::create_directories(session_);
        std::filesystem::path path;
        do { path = session_ / (std::to_string(digit) + "_" + std::to_string(++sequence_) + ".png"); }
        while (std::filesystem::exists(path));
        if (!cv::imwrite(path.string(), frame)) throw std::runtime_error("could not save image");
        return path.string();
    }
private:
    std::filesystem::path root_, session_;
    unsigned sequence_ = 0;
};
