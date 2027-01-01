#pragma once

#include <mln/geometry/dem_data.hpp>
#include <mln/tile/tile_id.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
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

/// Each mesh tile's edges with no ground past them, worked out again only where a DEM tile changed.
class CurtainlessTiles {
public:
    /// `groundAt(tile, x, y)` answers for the mesh tile in world units, as curtainlessEdges asks.
    template <typename GroundAt>
    void update(const std::set<UnwrappedTileID>& meshTiles,
                std::vector<UnwrappedTileID> demTiles,
                std::optional<float> plane,
                const GroundAt& groundAt) {
        std::sort(demTiles.begin(), demTiles.end());
        if (plane != knownPlane) {
            edges.clear();
            knownPlane = plane;
        }
        std::vector<UnwrappedTileID> changed;
        std::set_symmetric_difference(
            demTiles.begin(), demTiles.end(), known.begin(), known.end(), std::back_inserter(changed));
        std::erase_if(edges, [&](const auto& entry) {
            return !meshTiles.contains(entry.first) ||
                   std::any_of(changed.begin(), changed.end(), [&](const UnwrappedTileID& dem) {
                       return readsFrom(entry.first.canonical, dem.canonical);
                   });
        });
        known = std::move(demTiles);
        for (const auto& id : meshTiles) {
            if (!edges.contains(id)) {
                edges.emplace(id, curtainlessEdges(id.canonical, [&](double x, double y) {
                                  return groundAt(id.canonical, x, y);
                              }));
            }
        }
    }

    uint8_t of(const UnwrappedTileID& id) const {
        const auto found = edges.find(id);
        return found != edges.end() ? found->second : uint8_t{0};
    }

private:
    /// Whether the samples just past the edges of `tile` can lie in `dem`.
    static bool readsFrom(const CanonicalTileID& tile, const CanonicalTileID& dem) {
        const double size = 1.0 / static_cast<double>(1u << tile.z);
        const double demSize = 1.0 / static_cast<double>(1u << dem.z);
        const double out = size / 512.0;
        const auto meets = [&](uint32_t at, uint32_t demAt) {
            return at * size - out <= (demAt + 1.0) * demSize && demAt * demSize <= (at + 1.0) * size + out;
        };
        return meets(tile.x, dem.x) && meets(tile.y, dem.y);
    }

    std::unordered_map<UnwrappedTileID, uint8_t> edges;
    std::vector<UnwrappedTileID> known;
    std::optional<float> knownPlane;
};

/// The DEM size with what is known of the tile's ground in its fraction, for the shaders.
inline float withGroundFlags(float demDim, uint8_t flags) {
    return std::floor(demDim) + static_cast<float>(flags & 31) / 32.0f;
}

} // namespace terrain
} // namespace mln
