#pragma once

#include <mln/tile/tile_id.hpp>
#include <mln/util/chrono.hpp>
#include <mln/util/hash.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <vector>

namespace mln {
namespace terrain {

/// The DEM a terrain mesh drawable was built on.
struct DEMBinding {
    /// 0 = flat placeholder, 1 = closest loaded ancestor DEM, 2 = the tile's own DEM
    uint8_t tier = 0;
    /// Zoom of the bound DEM tile (-1 for the placeholder)
    int8_t demZoom = -1;
};

/// Whether a terrain drawable built on `current` should be rebuilt now that `available` could be
/// bound instead. A better tier always wins. Within the ancestor tier a deeper ancestor wins as
/// well: a fresh wide view often builds its tiles on whatever coarse ancestor is loaded first (z6
/// under a z13 tile samples 1/128th of that DEM, which renders flat), and the deeper ancestors that
/// load moments later must replace it. maplibre-gl-js resolves the covering DEM tile every frame
/// (Terrain.getTerrainData -> TileManager.getSourceTile(tileID, true)), so it never keeps a
/// shallower one than it has.
inline bool shouldRebind(const DEMBinding& current, const DEMBinding& available) {
    if (available.tier != current.tier) {
        return available.tier > current.tier;
    }
    return available.tier == 1 && available.demZoom > current.demZoom;
}

/// The RGB texel a DEM decodes to 0 m, for its unpack vector (r * x + g * y + b * z - w):
/// (1, 134, 160) for Mapbox, (128, 0, 0) for Terrarium.
inline std::array<uint8_t, 3> seaLevelTexel(const std::array<float, 4>& unpack) {
    std::array<uint8_t, 3> texel{};
    double rest = unpack[3];
    for (std::size_t i = 0; i < 3; ++i) {
        if (unpack[i] <= 0.0f) {
            continue;
        }
        const double steps = i == 2 ? std::round(rest / unpack[i]) : std::floor(rest / unpack[i]);
        const double value = std::clamp(steps, 0.0, 255.0);
        texel[i] = static_cast<uint8_t>(value);
        rest -= value * unpack[i];
    }
    return texel;
}

/// How one draped layer group covers a drape target.
struct DrapeGroupFallback {
    int32_t layerIndex = 0;
    /// -1 = no usable tile, 0 = exact or deeper tiles, n > 0 = only an ancestor n zoom levels up
    int16_t deficit = -1;
};

/// Whether the content a drape target would render now (`now`) is strictly worse than what it
/// baked (`baked`): no layer group improved and at least one lost its content or fell back to a
/// coarser ancestor. The drape cache keeps its baked texture in that case, so a tile briefly
/// dropping out of the render set (eviction, reload) does not flash the drape empty.
///
/// Compared per layer group, not as a sum over groups: a sum lets one group's regression outweigh
/// another group's improvement, and the improvement - typically hillshade arriving from its real
/// DEM tile - is then discarded for as long as the target lives. Group sets that differ (style
/// change) are not comparable and never count as worse.
inline bool drapeFallbackStrictlyWorse(const std::vector<DrapeGroupFallback>& now,
                                       const std::vector<DrapeGroupFallback>& baked) {
    if (now.size() != baked.size()) {
        return false;
    }
    bool worse = false;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const auto& n = now[i];
        const auto& b = baked[i];
        if (n.layerIndex != b.layerIndex) {
            return false;
        }
        if (n.deficit == b.deficit) {
            continue;
        }
        const bool improved = (b.deficit < 0) || (n.deficit >= 0 && n.deficit < b.deficit);
        if (improved) {
            return false;
        }
        worse = true;
    }
    return worse;
}

/// 367 One draped layer over a drape target, by name: its position moves when layers come and go.
struct DrapeLayer {
    std::size_t name = 0;
    /// Its style's stamp, 0 for a layer not drawn at this zoom
    std::uintptr_t style = 0;
    /// It has tiles here, drawn or known to be empty
    bool covered = false;
};

/// 367 Whether painting `now` over a picture of `shown` would take a layer off the ground that is
/// still drawn and only waits for its tiles. Never true once a layer's style has changed.
inline bool drapeLosesALayer(const std::vector<DrapeLayer>& now, const std::vector<DrapeLayer>& shown) {
    bool loses = false;
    for (const auto& before : shown) {
        const auto found = std::ranges::find(now, before.name, &DrapeLayer::name);
        if (found == now.end() || found->style == 0) {
            continue;
        }
        if (before.style != 0 && before.style != found->style) {
            return false;
        }
        loses = loses || (before.covered && !found->covered);
    }
    return loses;
}

/// 367 How long a drape waits for a layer before it is painted without it.
constexpr Duration drapeWaitsForLayers = std::chrono::seconds(2);

/// A drape target's size this frame; `current` is 0 for a new one, `side` is what it gets.
struct DrapeGrowth {
    uint32_t wanted = 0;
    uint32_t current = 0;
    double edge = 0.0;
    bool heldBack = false;
    uint32_t side = 0;
};

/// Draws `budget` texels of new or resized drapes a frame, nearest first; the rest keep their
/// texture or start at `smallest`, held back to grow later. True when any were held back.
inline bool rationDrapeGrowth(std::vector<DrapeGrowth>& drapes, std::size_t budget, uint32_t smallest) {
    std::vector<std::size_t> order(drapes.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return drapes[a].edge > drapes[b].edge; });
    std::size_t left = budget;
    bool drewOne = false;
    bool heldAny = false;
    for (const auto i : order) {
        auto& drape = drapes[i];
        drape.side = drape.wanted;
        if (drape.wanted == drape.current) {
            drape.heldBack = false;
            continue;
        }
        const std::size_t cost = std::size_t{drape.wanted} * drape.wanted;
        // The nearest always goes, so held-back drapes keep growing frame by frame.
        if (budget == 0 || !drewOne || cost <= left) {
            left -= std::min(cost, left);
            drewOne = true;
            drape.heldBack = false;
            continue;
        }
        drape.side = drape.current ? drape.current : std::min(smallest, drape.wanted);
        drape.heldBack = true;
        heldAny = true;
        if (!drape.current) {
            left -= std::min(std::size_t{drape.side} * drape.side, left);
        }
    }
    return heldAny;
}

/// FTR-003C The side a drape takes while the camera moves: half the wanted side, in whole steps.
inline uint32_t movingDrapeSide(uint32_t wanted, uint32_t step) {
    if (step == 0) {
        return wanted;
    }
    const uint32_t half = (wanted / 2 + step - 1) / step * step;
    return std::clamp(half, std::min(step, wanted), wanted);
}

/// FTR-003C Whether the camera moved within the last `rest`, read once a frame.
class CameraMotion {
public:
    /// The camera as centre latitude and longitude, zoom, pitch and bearing.
    using Camera = std::array<double, 5>;

    bool moving(const Camera& camera, TimePoint now, Duration rest) {
        if (!last) {
            // the first frame shows where the map opened, not a move
            last = camera;
            movedAt = now - rest;
        } else if (camera != *last) {
            last = camera;
            movedAt = now;
        }
        return now - movedAt < rest;
    }

private:
    std::optional<Camera> last;
    TimePoint movedAt{};
};

/// Whether the style revision of a draped layer group differs between what a drape target would
/// render now and what it baked. A revision of 0 means the group has none or covers nothing there,
/// and is not a change: a layer whose tiles dropped out of the cover is a drop-out, which the
/// drape cache rides out, not a new look.
inline bool drapeRevisionChanged(const std::vector<std::size_t>& now, const std::vector<std::size_t>& baked) {
    if (now.size() != baked.size()) {
        return true;
    }
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (now[i] != 0 && baked[i] != 0 && now[i] != baked[i]) {
            return true;
        }
    }
    return false;
}

/// 230 Why a drape target is painted again.
enum class DrapeRepaint : uint8_t {
    New,      ///< never painted, or its texture was lost
    Zoom,     ///< the camera crossed an integer zoom
    Far,      ///< it turned far or near
    Revision, ///< a draped layer's style revision changed
    Upgrade,  ///< 236 a layer gained content or finer tiles under it
    Tiles,    ///< the tiles under it changed otherwise
    Data,     ///< 236 the same tiles carry new data
};

/// 236 Whether a layer group covers the drape better in `now` than in `baked`.
inline bool drapeFallbackImproved(const std::vector<DrapeGroupFallback>& now,
                                  const std::vector<DrapeGroupFallback>& baked) {
    if (now.size() != baked.size()) {
        return false;
    }
    for (std::size_t i = 0; i < now.size(); ++i) {
        const auto n = now[i].deficit;
        const auto b = baked[i].deficit;
        if (n >= 0 && (b < 0 || n < b)) {
            return true;
        }
    }
    return false;
}

/// The first change that tells `now` from `baked`, in the order of DrapeRepaint.
inline DrapeRepaint drapeRepaintCause(bool painted,
                                      double zoomNow,
                                      double zoomBaked,
                                      bool farNow,
                                      bool farBaked,
                                      bool revisionChanged,
                                      bool sameTiles = false,
                                      bool improved = false) {
    if (!painted) return DrapeRepaint::New;
    if (zoomNow != zoomBaked) return DrapeRepaint::Zoom;
    if (farNow != farBaked) return DrapeRepaint::Far;
    if (revisionChanged) return DrapeRepaint::Revision;
    if (sameTiles) return DrapeRepaint::Data;
    return improved ? DrapeRepaint::Upgrade : DrapeRepaint::Tiles;
}

/// What one draped layer group would render into a drape target, gathered tile by tile from the
/// tiles the group draws on and the tiles its layer has no data on. Tiles that do not overlap the
/// target are ignored.
///
/// `contentHash` identifies the content, so the drape re-renders when it changes. It is keyed on
/// the tiles and the data drawn on them, NOT on drawable instances: those are rebuilt with fresh
/// ids on every bucket update and fade transition, and a drawable-id hash churned every frame
/// while panning and re-rendered every drape (~4x overdraw). Summed, so the order tiles are added
/// in does not matter. Matches maplibre-gl-js, which keys its terrain render cache on tile coverage.
///
/// `fallback` tells drapeFallbackStrictlyWorse whether the content got worse. A tile the layer has
/// no data on is content, empty content: a GeoJSON source updated to have no features there must
/// clear the drape too. A tile neither drawn nor empty - still loading, or with its drawables
/// deferred by the tile build budget - is missing, and meanwhile the drape keeps its bake.
class DrapeGroupCoverage {
public:
    DrapeGroupCoverage(const UnwrappedTileID& target_, int32_t layerIndex_)
        : target(target_),
          layerIndex(layerIndex_) {}

    /// A tile the group draws on, once per drawable. `dataID` identifies the data drawn there (the
    /// source bucket's id, 0 when unknown), so new data under the same tile - a GeoJSON source
    /// updated with setGeoJson - is new content.
    void addDrawn(const UnwrappedTileID& tile, std::size_t dataID) { add(tile, /*drawn=*/true, dataID); }

    /// A tile the group's layer covers but has no data on
    void addEmpty(const UnwrappedTileID& tile) { add(tile, /*drawn=*/false, 0); }

    /// Ancestors count only while the target's own tile is not drawn: the tile masks clip them away.
    std::size_t contentHash() const { return exactDrawn ? hash : hash + ancestorHash; }
    /// 236 contentHash without the data drawn on the tiles: which tiles, drawn or empty.
    std::size_t tilesHash() const { return exactDrawn ? tiles : tiles + ancestorTiles; }

    DrapeGroupFallback fallback() const {
        // Only the coarsest standalone fallback counts as lost detail; when an exact or deeper
        // tile is present the ancestor is clipped away by the tile masks and costs nothing.
        if (exactOrDescendant) {
            return {.layerIndex = layerIndex, .deficit = 0};
        }
        if (bestAncestorZoom) {
            return {.layerIndex = layerIndex, .deficit = static_cast<int16_t>(target.canonical.z - *bestAncestorZoom)};
        }
        return {.layerIndex = layerIndex, .deficit = -1};
    }

private:
    void add(const UnwrappedTileID& tile, bool drawn, std::size_t dataID) {
        bool ancestor = false;
        if (tile == target || tile.isChildOf(target)) {
            exactOrDescendant = true;
            exactDrawn = exactDrawn || (drawn && tile == target);
        } else if (target.isChildOf(tile)) {
            ancestor = true;
            if (!bestAncestorZoom || tile.canonical.z > *bestAncestorZoom) {
                bestAncestorZoom = tile.canonical.z;
            }
        } else {
            return;
        }
        std::size_t tileHash = 0;
        util::hash_combine(tileHash, tile.wrap);
        util::hash_combine(tileHash, tile.canonical.z);
        util::hash_combine(tileHash, tile.canonical.x);
        util::hash_combine(tileHash, tile.canonical.y);
        util::hash_combine(tileHash, drawn);
        (ancestor ? ancestorTiles : tiles) += tileHash;
        util::hash_combine(tileHash, dataID);
        (ancestor ? ancestorHash : hash) += tileHash;
    }

    UnwrappedTileID target;
    int32_t layerIndex;
    bool exactOrDescendant = false;
    bool exactDrawn = false;
    std::optional<uint8_t> bestAncestorZoom;
    std::size_t hash = 0;
    std::size_t ancestorHash = 0;
    std::size_t tiles = 0;
    std::size_t ancestorTiles = 0;
};

} // namespace terrain
} // namespace mln
