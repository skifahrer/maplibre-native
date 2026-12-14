#pragma once

#include <mln/util/geo.hpp>

namespace mln {

/// A point on the drawn terrain: where it is, and its exaggerated height in metres.
struct TerrainPoint {
    LatLng latLng;
    double elevation = 0.0;
};

} // namespace mln
