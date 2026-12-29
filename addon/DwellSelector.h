#pragma once
#include <algorithm>

// Confirmation is based on elapsed time, independent of camera frame rate.
// The user must leave a selected cell before it may be selected again.
class DwellSelector {
public:
    int update(int cell, double now) {
        if (initialized_ && now < lastTime_) reset();
        initialized_ = true;
        lastTime_ = now;

        if (cell < 1 || cell > 9) {
            visible_ = false;
            active_ = false;  // no accumulated dwell across an unknown frame
            candidate_ = 0;
            if (!missing_) { missing_ = true; missingSince_ = now; }
            if (!fired_ && now - missingSince_ >= kSwitchSeconds) clearStable();
            return 0;
        }

        if (missing_ && !fired_ && now - missingSince_ >= kSwitchSeconds) clearStable();
        missing_ = false;
        visible_ = true;
        if (cell != stable_) {
            active_ = false;
            if (candidate_ != cell) { candidate_ = cell; candidateSince_ = now; }
            if (now - candidateSince_ >= kSwitchSeconds) {
                stable_ = cell;
                fired_ = false;
                active_ = true;
                dwellStart_ = now;
            }
        } else {
            candidate_ = cell;
            if (!active_ && !fired_) { active_ = true; dwellStart_ = now; }
        }

        if (cell == stable_ && active_ && !fired_ && now - dwellStart_ >= kDwellSeconds) {
            fired_ = true;
            return stable_;
        }
        return 0;
    }

    // Zero while tracking is lost; otherwise the last confirmed target.
    int stableCell() const { return visible_ ? stable_ : 0; }

    double progress(double now) const {
        if (!visible_ || candidate_ != stable_ || stable_ == 0) return 0;
        if (fired_) return 1;
        if (!active_) return 0;
        return std::max(0.0, std::min(1.0, (now - dwellStart_) / kDwellSeconds));
    }

    void reset() {
        stable_ = candidate_ = 0;
        candidateSince_ = dwellStart_ = missingSince_ = lastTime_ = 0;
        fired_ = active_ = missing_ = visible_ = initialized_ = false;
    }
private:
    void clearStable() { stable_ = 0; fired_ = active_ = false; }
    static constexpr double kSwitchSeconds = 0.30;
    static constexpr double kDwellSeconds = 1.0;
    int stable_ = 0, candidate_ = 0;
    double candidateSince_ = 0, dwellStart_ = 0, missingSince_ = 0, lastTime_ = 0;
    bool fired_ = false, active_ = false, missing_ = false, visible_ = false, initialized_ = false;
};
