// With vertical sync, frames reach the screen at a steady beat, but the time measured between two
// turns of the loop wobbles by a millisecond or two around it. Moving the world by that wobble makes
// steady flight judder; moving it by whole beats of the display does not. When the frame time is
// near a whole number of beats it is taken as that, the beat itself is learned (a "60 Hz" screen may
// run at 59.94), and what was rounded away is paid back a little at a time, so the game's clock
// keeps to the real one. Anything off the beat (no vsync, a variable refresh rate) is taken as
// measured, with what is owed paid back at once, as is a stall of many beats.
#pragma once
#include <algorithm>
#include <cmath>

namespace wx {

class FramePacer {
public:
    // `period`: the display's beat in seconds, or 0 when the frames are not paced by it.
    explicit FramePacer(double period) : period_(period) {}

    // The time to move the world by, for a frame measured to have lasted `measured` seconds.
    double step(double measured) {
        if (period_ <= 0.0) return measured;
        const double beats = std::round(measured / period_);
        // A frame of many beats is a stall (loading, a window being dragged), not the display's pace,
        // even when it happens to end near a beat.
        if (beats < 1.0 || beats > 4.0 || std::fabs(measured - beats * period_) > 0.2 * period_) {
            // Never backwards: what cannot be paid back in this frame stays owed.
            const double dt = std::max(measured + debt_, 0.0);
            debt_ += measured - dt;
            return dt;
        }
        period_ += (measured / beats - period_) * 0.01;
        const double dt = beats * period_ + debt_ * 0.05;
        debt_ += measured - dt;
        return dt;
    }
    // After a pause (a minimised window): what was owed is forgotten, the beat is kept.
    void restart() { debt_ = 0.0; }

    double period() const { return period_; }
    // Real time not yet given to the world (negative: given ahead of time).
    double debt() const { return debt_; }

private:
    double period_, debt_ = 0.0;
};

}  // namespace wx
