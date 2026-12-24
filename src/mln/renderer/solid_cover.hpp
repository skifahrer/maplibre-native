#pragma once

#include <mln/tile/tile_id.hpp>
#include <mln/util/constants.hpp>
#include <mln/util/image.hpp>
#include <mln/util/mat4.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>

namespace mln {

/// Whether every pixel is opaque, so that the image hides whatever lies under it.
inline bool isSolid(const PremultipliedImage& image) {
    if (!image.valid()) {
        return false;
    }
    const uint8_t* pixel = image.data.get();
    const std::size_t rowBytes = image.stride();
    for (uint32_t y = 0; y < image.size.height; ++y, pixel += rowBytes) {
        uint8_t alpha = 0xff;
        for (std::size_t x = 3; x < rowBytes; x += 4) {
            alpha &= pixel[x];
        }
        if (alpha != 0xff) {
            return false;
        }
    }
    return true;
}

/// Whether some of the tile may be on the screen; `matrix` takes the tile's extent to clip space.
inline bool tileMayShow(const mat4& matrix) {
    std::array<vec4, 4> corners;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const vec4 corner = {{i % 2 ? util::EXTENT : 0.0, i / 2 ? util::EXTENT : 0.0, 0.0, 1.0}};
        matrix::transformMat4(corners[i], corner, matrix);
    }
    const auto allBeyond = [&](std::size_t axis, double side) {
        return std::ranges::all_of(corners, [&](const vec4& c) { return side * c[axis] > c[3]; });
    };
    return !allBeyond(0, 1) && !allBeyond(0, -1) && !allBeyond(1, 1) && !allBeyond(1, -1);
}

/// The tiles that the layers above draw without a transparent pixel.
class SolidCover {
public:
    void add(const UnwrappedTileID& id) {
        tiles.insert(id);
        deepest = std::max(deepest, id.canonical.z);
    }

    bool empty() const { return tiles.empty(); }

    /// Whether nothing of the tile can be seen under them. `mayShow` tells which parts are on the
    /// screen: the layers above have no tiles for the rest.
    template <typename Func /* bool(const UnwrappedTileID&) */>
    bool hides(const UnwrappedTileID& id, const Func& mayShow) const {
        for (uint8_t z = 0; z <= id.canonical.z; ++z) {
            if (tiles.contains(UnwrappedTileID(id.wrap, id.canonical.scaledTo(z)))) {
                return true;
            }
        }
        return hidesByParts(id, mayShow);
    }

private:
    template <typename Func>
    bool hidesByParts(const UnwrappedTileID& id, const Func& mayShow) const {
        if (tiles.contains(id)) {
            return true;
        }
        if (id.canonical.z >= deepest || id.canonical.z >= maxPartsZoom) {
            return false;
        }
        return std::ranges::all_of(id.children(), [&](const UnwrappedTileID& child) {
            return hidesByParts(child, mayShow) || !mayShow(child);
        });
    }

    static constexpr uint8_t maxPartsZoom = 30;
    std::set<UnwrappedTileID> tiles;
    uint8_t deepest = 0;
};

} // namespace mln
