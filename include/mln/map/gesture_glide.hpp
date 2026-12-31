#pragma once

#include <mln/util/unitbezier.hpp>

#include <cmath>

namespace mln {

/// How far a camera glides on after a gesture: it starts at the fingers' speed and fades out.
class GestureGlide {
public:
    /// `longShare` of the speed fades over `longFade` seconds, the rest over `shortFade`.
    constexpr GestureGlide(double speed_, double longShare_, double longFade_, double shortFade_)
        : speed(speed_),
          longShare(longShare_),
          longFade(longFade_),
          shortFade(shortFade_) {}

    /// In pixels a second; the constants are what Google Earth's glides measured on an iPhone 13.
    static constexpr GestureGlide pan(double speed) { return {speed, 0.85, 0.34, 0.06}; }
    /// The soft stop of a drag too slow to be a flick, over in a tenth of a second.
    static constexpr GestureGlide settle(double speed) { return {speed, 1.0, 0.04, 0.06}; }
    /// What a pan does as the finger lifts at `speed`.
    static constexpr GestureGlide afterPan(double speed) { return speed < flickSpeed ? settle(speed) : pan(speed); }
    /// In doublings a second.
    static constexpr GestureGlide zoom(double speed) { return {speed, 1.0, 0.14, 0.06}; }
    /// In degrees a second.
    static constexpr GestureGlide turn(double speed) { return {speed, 0.4, 0.34, 0.06}; }

    /// From here a lifted finger flicked the map; below, it put it down. In pixels a second.
    static constexpr double flickSpeed = 100;
    /// Below this a settling map moves less than half a pixel.
    static constexpr double restSpeed = 12;

    double travelled(double seconds) const {
        const double t = std::fmax(seconds, 0.0);
        return speed * (longShare * longFade * (1 - std::exp(-t / longFade)) +
                        (1 - longShare) * shortFade * (1 - std::exp(-t / shortFade)));
    }

    constexpr double distance() const { return speed * (longShare * longFade + (1 - longShare) * shortFade); }

    /// After five fades under a hundredth of the way is left.
    constexpr double duration() const { return 5 * longFade; }

    /// The pan's curve as an easing of its whole way over its whole time, within a hundredth.
    static constexpr util::UnitBezier panEasing() { return {0.15, 0.86, 0.42, 1}; }
    static constexpr util::UnitBezier settleEasing() { return {0.16, 0.78, 0.34, 1}; }
    static constexpr util::UnitBezier afterPanEasing(double speed) {
        return speed < flickSpeed ? settleEasing() : panEasing();
    }

private:
    double speed;
    double longShare;
    double longFade;
    double shortFade;
};

} // namespace mln
