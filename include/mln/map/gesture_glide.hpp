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
    static constexpr GestureGlide pan(double speed) { return {speed, 0.65, 0.34, 0.06}; }
    /// In doublings a second.
    static constexpr GestureGlide zoom(double speed) { return {speed, 1.0, 0.14, 0.06}; }
    /// In degrees a second.
    static constexpr GestureGlide turn(double speed) { return {speed, 0.4, 0.34, 0.06}; }

    double travelled(double seconds) const {
        const double t = std::fmax(seconds, 0.0);
        return speed * (longShare * longFade * (1 - std::exp(-t / longFade)) +
                        (1 - longShare) * shortFade * (1 - std::exp(-t / shortFade)));
    }

    constexpr double distance() const { return speed * (longShare * longFade + (1 - longShare) * shortFade); }

    /// After five fades under a hundredth of the way is left.
    constexpr double duration() const { return 5 * longFade; }

    /// The pan's curve as an easing of its whole way over its whole time, within a hundredth.
    static constexpr util::UnitBezier panEasing() { return {0.13, 0.95, 0.52, 1}; }

private:
    double speed;
    double longShare;
    double longFade;
    double shortFade;
};

} // namespace mln
