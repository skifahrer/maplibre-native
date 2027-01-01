#pragma once

#include <algorithm>
#include <cmath>

namespace mln {
namespace util {

/// The way two fingers went before the system saw a pinch, added evenly over its first steps.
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
        }
    }

    /// One more movement of the fingers.
    void step() { taken = std::min(taken + 1, steps); }

    /// What the system's own scale is multiplied by.
    double factor() const { return std::pow(lead, static_cast<double>(taken) / steps); }

    void reset() {
        lead = 1;
        taken = 0;
    }

private:
    double lead = 1;
    int taken = 0;
};

} // namespace util
} // namespace mln
