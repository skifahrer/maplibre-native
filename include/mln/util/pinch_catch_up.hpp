#pragma once

#include <algorithm>
#include <cmath>

namespace mln {
namespace util {

/// The way two fingers went before the system saw a pinch, added evenly over its first steps,
/// or over as much way again where quick fingers make fewer.
class PinchCatchUp {
public:
    /// A pinch recognised 8 points late lacks a twentieth: under a hundredth a step is not seen.
    static constexpr int steps = 6;

    /// The fingers were `touched` apart when they came down and are `now` at the recognition.
    void begin(double touched, double now) {
        reset();
        if (touched > 0 && now > 0 && std::isfinite(now / touched)) {
            // Farther off it is no late recognition but a finger put down anew
            lead = std::clamp(now / touched, 0.5, 2.0);
            begun = now;
        }
    }

    /// The fingers moved and are `now` apart.
    void step(double now) {
        share = std::min(share + 1.0 / steps, 1.0);
        if (now > 0 && lead != 1) {
            share = std::clamp(std::log(now / begun) / std::log(lead), share, 1.0);
        }
    }

    /// What the system's own scale is multiplied by.
    double factor() const { return std::pow(lead, share); }

    void reset() {
        lead = 1;
        share = 0;
    }

private:
    double lead = 1;
    double begun = 1;
    double share = 0;
};

} // namespace util
} // namespace mln
