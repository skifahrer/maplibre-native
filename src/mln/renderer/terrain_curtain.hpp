#pragma once

#include <mln/geometry/dem_data.hpp>
#include <mln/tile/tile_id.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace mln {
namespace terrain {

/// Edges whose curtain reaches the table, as the clay face: left, right, top, bottom.
enum CurtainlessEdge : uint8_t {
    LeftEdge = 1,
    RightEdge = 2,
    TopEdge = 4,
    BottomEdge = 8
};

/// Beside the edges: the tile has a place with no ground (the shaders' lacks_ground).
constexpr uint8_t LacksGround = 16;

/// The edges of `tile` with no ground just past them, by `groundAt` in world units.
template <typename GroundAt>
uint8_t curtainlessEdges(const CanonicalTileID& tile, const GroundAt& groundAt) {
    // Every mesh column's step, ends too: a short gap between samples kept its curtain
    constexpr int samples = 129;
    const double size = 1.0 / static_cast<double>(1u << tile.z);
    const double x0 = tile.x * size;
    const double y0 = tile.y * size;
    // A thousandth of the tile past the edge lies in the neighbour, whatever its zoom
    const double out = size / 1024.0;
    const auto bare = [&](double x, double y) {
        const std::optional<bool> ground = groundAt(x, y);
        return ground && !*ground;
    };
    uint8_t edges = 0;
    for (int i = 0; i < samples; ++i) {
        const double along = out + i / static_cast<double>(samples - 1) * (size - 2 * out);
        if (bare(x0 - out, y0 + along)) edges |= LeftEdge;
        if (bare(x0 + size + out, y0 + along)) edges |= RightEdge;
        if (bare(x0 + along, y0 - out)) edges |= TopEdge;
        if (bare(x0 + along, y0 + size + out)) edges |= BottomEdge;
    }
    return edges;
}

/// Which pixels of a DEM, its border among them, hold no ground.
class BarePixels {
public:
    BarePixels(const DEMData& dem, std::optional<float> plane_)
        : plane(plane_),
          stride(dem.dim + 4) {
        // No pixel lies below the lowest height, so a plane under it can only be in the border
        if (!plane) {
            return;
        }
        const bool inside = *plane >= static_cast<float>(dem.getMinElevation() - 1) &&
                            *plane <= static_cast<float>(dem.getMaxElevation() + 1);
        std::vector<float> row(static_cast<std::size_t>(stride));
        for (int32_t y = -2; y < dem.dim + 2; ++y) {
            if (inside || y < 0 || y >= dem.dim) {
                dem.readElevations(-2, y, stride, row.data());
                for (int32_t x = 0; x < stride; ++x) {
                    note(x, y + 2, row[static_cast<std::size_t>(x)]);
                }
            } else {
                for (const int32_t x : {-2, -1, dem.dim, dem.dim + 1}) {
                    note(x + 2, y + 2, dem.getElevation(x, y));
                }
            }
        }
    }

    /// Whether a 9 by 9 grid over the tile `demCoords` maps into the DEM meets a bare pixel.
    bool any(const std::array<float, 4>& demCoords) const {
        if (bare.empty()) {
            return false;
        }
        const float dim = std::floor(demCoords[3]);
        const auto pixel = [&](int step, float offset) {
            const float uv = static_cast<float>(step) * 1024.0f * demCoords[0] + offset;
            return std::clamp(static_cast<int32_t>(std::floor(uv * dim + 2.0f)), 0, stride - 1);
        };
        for (int y = 0; y <= 8; ++y) {
            for (int x = 0; x <= 8; ++x) {
                if (bare[index(pixel(x, demCoords[1]), pixel(y, demCoords[2]))]) {
                    return true;
                }
            }
        }
        return false;
    }

    /// The height these pixels were told by.
    std::optional<float> getPlane() const { return plane; }

private:
    std::size_t index(int32_t x, int32_t y) const { return static_cast<std::size_t>(y) * stride + x; }
    void note(int32_t x, int32_t y, float height) {
        // As the shaders' dem_has_ground
        if (std::abs(height - *plane) > 0.002f) {
            return;
        }
        if (bare.empty()) {
            bare.resize(static_cast<std::size_t>(stride) * stride);
        }
        bare[index(x, y)] = true;
    }

    std::optional<float> plane;
    int32_t stride;
    std::vector<bool> bare; // empty where every pixel has ground
};

/// The DEM size with what is known of the tile's ground in its fraction, for the shaders.
inline float withGroundFlags(float demDim, uint8_t flags) {
    return std::floor(demDim) + static_cast<float>(flags & 31) / 32.0f;
}

} // namespace terrain
} // namespace mln
