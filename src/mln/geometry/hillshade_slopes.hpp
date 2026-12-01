#pragma once

#include <mln/util/image.hpp>

#include <cstdint>

namespace mln {

class DEMData;

/// The slope image the hillshade prepare shader draws, made on the CPU from a tile's heights.
class HillshadeSlopes {
public:
    /// The image's first row: the tile's north, or its south as a Metal render target has it.
    enum class Rows : uint8_t { NorthFirst, SouthFirst };

    /// Pixel (i, j) holds the slope at height pixel (i - 1, j - 1): the tile and a one-pixel ring.
    static PremultipliedImage make(const DEMData& dem, uint8_t zoom, Rows rows = Rows::NorthFirst);

    /// Redraws the two outer pixels on every side, the ones a backfilled border changes.
    static void remakeEdges(PremultipliedImage& slopes,
                            const DEMData& dem,
                            uint8_t zoom,
                            Rows rows = Rows::NorthFirst);
};

} // namespace mln
