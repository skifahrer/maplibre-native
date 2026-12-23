#pragma once

#include <mln/map/mode.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace mln {

/// The texels all drapes may hold; `forced`, in millions, stands in for the mode's own.
inline std::size_t drapeTexelBudget(TerrainLoadMode mode, const char* forced) {
    if (forced && std::isdigit(static_cast<unsigned char>(forced[0]))) {
        char* end = nullptr;
        const unsigned long millions = std::strtoul(forced, &end, 10);
        if (end != forced && *end == '\0' && millions > 0) {
            return static_cast<std::size_t>(millions) << 20;
        }
    }
    return terrainLoadBudget(mode).drapeTexels;
}

/// 203 Whether a drape of a tile at `tileZoom` is far: `levels` or more below the nearest tile's.
inline bool isFarDrape(uint8_t tileZoom, uint8_t nearestZoom, uint8_t levels) {
    return levels > 0 && tileZoom + levels <= nearestZoom;
}

/// 203 The far drapes' levels: the map's, or `forced` while the map leaves them at 0.
inline uint8_t farDrapeLevels(uint8_t set, const char* forced) {
    if (set == 0 && forced && std::isdigit(static_cast<unsigned char>(forced[0]))) {
        char* end = nullptr;
        const unsigned long levels = std::strtoul(forced, &end, 10);
        if (end != forced && *end == '\0' && levels <= 22) {
            return static_cast<uint8_t>(levels);
        }
    }
    return set;
}

/// 203: `MLN_FAR_DRAPE_LEVELS=2` sets them for a run, to measure them before the app does.
inline uint8_t farDrapeLevels(uint8_t set) {
    static const char* const forced = std::getenv("MLN_FAR_DRAPE_LEVELS");
    return farDrapeLevels(set, forced);
}

/// 306 FTR-013C How the ground of a tile shows, 1 from above to 0 edge-on: a circle's height
/// against its width on screen, at the steepest place in view. `clip` takes the ground to clip
/// space; a tile nowhere before the camera counts as seen from above.
inline double groundFlatness(
    const std::array<double, 16>& clip, double west, double north, double side, double z, double width, double height) {
    constexpr int cells = 4;
    double inView = -1.0;
    double before = -1.0;
    for (int row = 0; row <= cells; ++row) {
        for (int column = 0; column <= cells; ++column) {
            const double x = west + side * column / cells;
            const double y = north + side * row / cells;
            const auto at = [&](std::size_t i) {
                return clip[i] * x + clip[4 + i] * y + clip[8 + i] * z + clip[12 + i];
            };
            const double across = at(0);
            const double up = at(1);
            const double w = at(3);
            if (w <= 0) {
                continue;
            }
            // how the place on screen moves with the ground, east and south
            const double xe = (clip[0] * w - across * clip[3]) * width;
            const double xs = (clip[4] * w - across * clip[7]) * width;
            const double ye = (clip[1] * w - up * clip[3]) * height;
            const double ys = (clip[5] * w - up * clip[7]) * height;
            const double sum = xe * xe + xs * xs + ye * ye + ys * ys;
            const double area = std::abs(xe * ys - xs * ye);
            const double long2 = (sum + std::sqrt(std::max(sum * sum - 4 * area * area, 0.0))) / 2;
            const double flatness = long2 > 0 ? std::min(area / long2, 1.0) : 1.0;
            before = std::max(before, flatness);
            if (std::abs(across) <= w && std::abs(up) <= w) {
                inView = std::max(inView, flatness);
            }
        }
    }
    if (inView >= 0) {
        return inView;
    }
    return before >= 0 ? before : 1.0;
}

/// 306 The share of its longest edge a drape is sized by: whole down to a flatness of a quarter,
/// then falling with its root, never under half.
inline double drapeEdgeShare(double flatness) {
    return std::clamp(2.0 * std::sqrt(std::max(flatness, 0.0)), 0.5, 1.0);
}

/// 204 Texels kept for drapes whose tile left the cover: what the cover leaves of the budget,
/// and never under an eighth of it, so a cover that fills the budget still keeps some.
inline std::size_t keptDrapeTexels(std::size_t budget, std::size_t coverTexels) {
    const std::size_t left = budget > coverTexels ? budget - coverTexels : 0;
    return std::max(left, budget / 8);
}

/// 158: `MLN_DRAPE_MEGATEXELS=32` sets it for a run, to weigh memory against sharpness.
inline std::size_t drapeTexelBudget(TerrainLoadMode mode) {
    static const char* const forced = std::getenv("MLN_DRAPE_MEGATEXELS");
    return drapeTexelBudget(mode, forced);
}

/// The smallest budget a share leaves: one drape target at the pool's tile size, 1024².
constexpr std::size_t leastDrapeTexels = std::size_t{1} << 20;

/// 262 What `share` of `budget` the drapes may hold; a share outside (0, 1) keeps it whole.
inline std::size_t sharedDrapeTexels(std::size_t budget, double share) {
    if (!(share > 0.0 && share < 1.0)) {
        return budget;
    }
    const auto shared = static_cast<std::size_t>(static_cast<double>(budget) * share);
    return std::max(std::min(shared, budget), std::min(leastDrapeTexels, budget));
}

/// 262 The mode's budget, or a run's, cut to the share the map asks for while memory is short.
inline std::size_t drapeTexelBudget(TerrainLoadMode mode, double share) {
    return sharedDrapeTexels(drapeTexelBudget(mode), share);
}

} // namespace mln
