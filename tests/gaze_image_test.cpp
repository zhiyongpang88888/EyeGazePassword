#include "../src/GazeTracker.h"
#include <cassert>
#include <iostream>
int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) return 2;
    GazeTracker tracker;
    cv::Mat image = cv::imread(argv[2]);
    if (image.empty() || !tracker.load(argv[1])) return 2;
    const auto result = tracker.process(image);
    int detected = 0;
    for (const auto& eye : result.eyes) detected += eye.hasPupil ? 1 : 0;
    for (const auto& eye : result.eyes) std::cout << "eye box=" << eye.box << " found=" << eye.hasPupil << "\n";
    for (const auto& eye : result.eyes) {
        cv::rectangle(image, eye.box, cv::Scalar(0,255,0), 1);
        if (eye.hasPupil) cv::circle(image, eye.pupil, 3, cv::Scalar(0,0,255), 2);
    }
    if (argc == 4) cv::imwrite(argv[3], image);
    std::cout << "face=" << result.faceFound << " eyes=" << result.eyes.size()
              << " dark_regions=" << detected << "\n";
    if (detected >= 2) {
        cv::Point2f offset;
        assert(tracker.rawOffset(offset, true));
        assert(tracker.lockEyeReference() && tracker.eyeReferenceLocked());
        const auto next = tracker.process(image);
        assert(next.faceFound && tracker.eyeReferenceLocked());
        tracker.releaseEyeReference();
        assert(!tracker.eyeReferenceLocked());
        assert(!tracker.rawOffset(offset, true));
    }
    return result.faceFound && detected ? 0 : 1;
}
