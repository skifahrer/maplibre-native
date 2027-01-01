#pragma once

#include <mln/util/mat4.hpp>

#include <array>
#include <cmath>

namespace mln {

/// Clip z as a * w + b under one projection, so depth is a + b / distance.
/// Read along the axis the distance grows by most: at the horizon it does not grow with height,
/// and dividing by that difference left only rounding, which made names over terrain blink.
inline std::array<double, 2> clipDepthTerms(const mat4& projection) {
    size_t axis = 0;
    for (size_t i = 1; i < 3; ++i) {
        if (std::abs(projection[i * 4 + 3]) > std::abs(projection[axis * 4 + 3])) {
            axis = i;
        }
    }
    const double grows = projection[axis * 4 + 3];
    const double a = grows == 0.0 ? 0.0 : projection[axis * 4 + 2] / grows;
    return {{a, projection[14] - a * projection[15]}};
}

} // namespace mln
