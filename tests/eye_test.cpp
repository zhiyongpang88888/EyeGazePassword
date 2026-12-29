#include "../src/EyePosition.h"
#include "../src/GridMapping.h"
#include "../src/DwellSelector.h"
#include "../src/NinePointCalibration.h"
#include <cassert>
#include <iostream>

int main() {
    std::cout << "Testing grid" << std::endl;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            assert(eyeDirectionCell((col-1)*0.7f, (row-1)*0.7f) == row*3+col+1);
    assert(eyeDirectionCell(-0.05f, 0.26f) == 8);
    assert(eyeDirectionCell(-0.05f, 0.10f) == 5);
    // The supplied top-row screenshots reported x around -0.16, -0.03,
    // +0.16. Default FAST gain is 2; keep center distinct from both sides.
    assert(eyeDirectionCell(-0.16f*2, -0.41f*2) == 1);
    assert(eyeDirectionCell(-0.03f*2, -0.58f*2) == 2);
    assert(eyeDirectionCell( 0.16f*2, -0.35f*2) == 3);
    assert(eyeDirectionCell(-0.20f, -0.40f) == 1);
    assert(eyeDirectionCell( 0.20f, -0.40f) == 3);
    assert(eyeDirectionCell(-0.20f,  0.30f) == 7);
    assert(eyeDirectionCell( 0.20f,  0.30f) == 9);
    NinePointCalibration cal;
    assert(!cal.usable() && cal.classify({0,0}) == 0);
    for (int row=0; row<3; ++row) for (int col=0; col<3; ++col)
        assert(cal.set(row*3+col+1, EyeOffset{0.1f*col,0.1f*row}));
    assert(cal.usable());
    for (int row=0; row<3; ++row) for (int col=0; col<3; ++col)
        assert(cal.classify(EyeOffset{0.1f*col,0.1f*row}) == row*3+col+1);
    assert(cal.classify({0.105f,0.195f}) == 8);
    assert(cal.classify({0.11f,0.10f}, 1.0f) == 5);
    assert(cal.classify({0.11f,0.10f}, 8.0f) == 6);
    assert(cal.classify({0.10f,0.10f}, 8.0f) == 5);
    NinePointCalibration duplicate;
    for (int i=1; i<=9; ++i) duplicate.set(i, EyeOffset{0,0});
    assert(!duplicate.usable() && duplicate.classify({0,0}) == 0);
    std::cout << "Testing flat eye" << std::endl;
    cv::Mat flat(30, 50, CV_8UC1, cv::Scalar(170));
    cv::Point2f center;
    assert(!findDarkEyeCenter(flat, cv::Rect(0,0,50,30), center));
    for (int x : {14, 25, 36}) {
        cv::Mat eye(30, 50, CV_8UC1, cv::Scalar(210));
        cv::circle(eye, cv::Point(x, 15), 5, cv::Scalar(25), cv::FILLED);
        const bool found = findDarkEyeCenter(eye, cv::Rect(0,0,50,30), center);
        std::cout << "x=" << x << " found=" << found << " center=" << center << std::endl;
        assert(found);
        assert(std::abs(center.x-x) < 2.5 && std::abs(center.y-15) < 2.5);
    }
    // Exercise clipped dark circles close to the eye-box edges.
    for (int x : {4, 45}) {
        cv::Mat eye(30, 50, CV_8UC1, cv::Scalar(210));
        cv::circle(eye, cv::Point(x, 15), 4, cv::Scalar(25), cv::FILLED);
        assert(findDarkEyeCenter(eye, cv::Rect(0,0,50,30), center));
        assert(std::abs(center.x-x) < 3.0);
    }
    DwellSelector dwell;
    assert(dwell.update(5,0.0)==0 && dwell.stableCell()==0);
    assert(dwell.update(5,0.29)==0 && dwell.stableCell()==0);
    assert(dwell.update(5,0.31)==0 && dwell.stableCell()==5);
    assert(dwell.update(5,1.32)==5 && dwell.progress(1.32)==1.0);
    // A brief lost detection and brief boundary flicker cannot re-fire 5.
    assert(dwell.update(0,1.35)==0 && dwell.stableCell()==0);
    assert(dwell.update(5,1.45)==0);
    assert(dwell.update(6,1.50)==0 && dwell.stableCell()==5);
    assert(dwell.update(5,1.60)==0 && dwell.update(5,3.0)==0);
    // Confirmed transition re-arms selection for the new cell.
    assert(dwell.update(6,3.1)==0 && dwell.update(6,3.41)==0);
    assert(dwell.stableCell()==6 && dwell.update(6,4.42)==6);
    // Loss alone cannot prove the user looked away; keep the selected cell latched.
    assert(dwell.update(0,4.5)==0 && dwell.update(0,4.81)==0);
    assert(dwell.update(6,4.82)==0 && dwell.update(6,5.13)==0);
    assert(dwell.update(6,6.14)==0);
    assert(dwell.update(7,6.20)==0 && dwell.update(7,6.51)==0);
    assert(dwell.update(6,6.60)==0 && dwell.update(6,6.91)==0);
    assert(dwell.update(6,7.92)==6);
    DwellSelector interruption;
    assert(interruption.update(3,0.0)==0 && interruption.update(3,0.31)==0);
    assert(interruption.update(0,1.30)==0 && interruption.progress(1.30)==0);
    assert(interruption.update(3,1.34)==0 && interruption.update(3,2.33)==0);
    assert(interruption.update(3,2.36)==3);
    interruption.reset();
    assert(interruption.stableCell()==0 && interruption.update(3,0.0)==0);
    std::cout << "Nine-zone, synthetic eye and dwell tests passed\n";
}
