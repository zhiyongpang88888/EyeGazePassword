#include "../src/GazeTracker.h"
#include "../src/GridMapping.h"
#include <iostream>

// Nine independent images in order 1..9; no temporal history/calibration.
// A candidate is not an input event: real selection needs continuous frames.
int main(int argc, char** argv) {
    if (argc != 11) {
        std::cerr << "Usage: photo_regression <cascade-dir> <image1> ... <image9>\n";
        return 2;
    }
    for (int i=2; i<argc; ++i) {
        GazeTracker tracker;
        if (!tracker.load(argv[1])) return 3;
        cv::Mat image = cv::imread(argv[i]);
        if (image.empty()) { std::cout << i-1 << " cannot_read\n"; continue; }
        const auto result = tracker.process(image);
        int valid = 0;
        for (const auto& eye : result.eyes) valid += eye.hasPupil ? 1 : 0;
        const int candidate = valid ? eyeDirectionCell(result.gaze.x*2, result.gaze.y*2) : 0;
        std::cout << "label=" << i-1 << " face=" << result.faceFound
                  << " eyes=" << result.eyes.size() << " dark=" << valid
                  << " candidate=" << candidate << "\n";
    }
}
