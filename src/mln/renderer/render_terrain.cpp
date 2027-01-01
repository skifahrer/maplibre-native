#include <mln/renderer/render_terrain.hpp>
#include <mln/renderer/drape_budget.hpp>
#include <mln/gfx/cull_face_mode.hpp>
#include <mln/renderer/sources/render_tile_source.hpp>
#include <mln/renderer/tile_pyramid.hpp>
#include <mln/renderer/update_parameters.hpp>
#include <mln/renderer/render_source.hpp>
#include <mln/style/sources/tile_source_impl.hpp>
#include <mln/renderer/sources/render_tile_source.hpp>
#include <mln/renderer/render_tile.hpp>
#include <mln/renderer/render_pass.hpp>
#include <mln/renderer/render_tree.hpp>
#include <mln/renderer/render_static_data.hpp>
#include <mln/renderer/render_orchestrator.hpp>
#include <mln/renderer/render_target.hpp>
#include <mln/renderer/dem_elevation_provider.hpp>
#include <mln/renderer/sources/render_raster_dem_source.hpp>
#include <mln/renderer/paint_parameters.hpp>
#include <mln/renderer/change_request.hpp>
#include <mln/renderer/layer_group.hpp>
#include <mln/renderer/layers/terrain_layer_tweaker.hpp>
#include <mln/renderer/buckets/hillshade_bucket.hpp>
#include <mln/geometry/dem_data.hpp>
#include <mln/util/tile_cover.hpp>
#include <mln/tile/raster_dem_tile.hpp>
#include <mln/tile/tile.hpp>
#if MLN_RENDER_BACKEND_OPENGL
#include <mln/gl/context.hpp>
#include <mln/gl/texture_2d_array.hpp>
#include <mln/gl/drawable_gl.hpp> // gl::DrawableGL::setArrayTexture for the instanced depth DEM
#endif
#include <mln/gfx/context.hpp>
#include <mln/gfx/renderable.hpp>
#include <mln/gfx/renderer_backend.hpp>
#include <mln/gfx/drawable.hpp>
#include <mln/gfx/drawable_impl.hpp>
#include <mln/gfx/drawable_builder.hpp>
#include <mln/gfx/shader_registry.hpp>
#include <mln/gfx/color_mode.hpp>
#include <mln/gfx/texture2d.hpp>
#include <mln/shaders/shader_source.hpp>
#include <mln/shaders/terrain_layer_ubo.hpp>
#include <mln/shaders/shader_defines.hpp>
#include <mln/shaders/segment.hpp>
#include <mln/util/constants.hpp>
#include <mln/util/geo.hpp>
#include <mln/util/projection.hpp>
#include <mln/math/angles.hpp>
#include <mln/math/log2.hpp>
#include <mln/util/logging.hpp>
#include <mln/util/image.hpp>
#include <mln/util/mat4.hpp>
#include <mln/util/monotonic_timer.hpp>
#include <mln/map/transform_state.hpp>
#include <mln/map/camera.hpp>
#include <mln/util/convert.hpp>         // util::cast for the instanced depth UBO matrix
#include <mln/util/hash.hpp>            // util::hash_combine for the depth-instance set signature
#include <mln/gfx/vertex_attribute.hpp> // VertexAttributeArray for the a_instance attribute

#include <algorithm>
#include <deque>
#include <queue>
#include <iterator>
#include <array>
#include <limits>
#include <atomic>
#include <numbers>
#include <cmath>
#include <cstring>
#include <functional>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mln {

namespace {

// Scale and x/y offset mapping a child tile's local space into the (possibly
// ancestor) DEM tile that covers it: a child dz levels deeper occupies the
// 1/scale sub-square at (dx, dy) of the ancestor.
struct DEMSubTileOffset {
    float scale;
    float dx;
    float dy;
};

// Squared distance from `origin` (normalized web-mercator) to the tile's centre.
double tileCentreDistance2(const UnwrappedTileID& id, const std::array<double, 2>& origin) {
    const double scale = static_cast<double>(1u << id.canonical.z);
    const double dx = (static_cast<double>(id.canonical.x) + 0.5) / scale + id.wrap - origin[0];
    const double dy = (static_cast<double>(id.canonical.y) + 0.5) / scale - origin[1];
    return dx * dx + dy * dy;
}

DEMSubTileOffset demSubTileOffset(const CanonicalTileID& child, const CanonicalTileID& ancestor) {
    const int dz = child.z - ancestor.z;
    return {.scale = static_cast<float>(1u << dz),
            .dx = static_cast<float>(child.x - (ancestor.x << dz)),
            .dy = static_cast<float>(child.y - (ancestor.y << dz))};
}

/// Bilinear interpolation of a DEM tile's texels at a point given in a (possibly descendant) tile's
/// local space, as maplibre-gl-js Terrain.getDEMElevation. Unexaggerated metres.
/// Pixel i holds the height of its cell, centred at (i + 0.5) / dim, where hillshade and
/// color-relief draw it (gl-js #8420), so a point maps to pixel coordinate uv * dim - 0.5.
/// Within half a pixel of the tile's edge that reaches into the backfilled border.
float sampleDEM(
    const DEMData& demData, const DEMSubTileOffset& off, float x, float y, std::optional<float> plane = std::nullopt) {
    const float xInDem = (off.dx * util::EXTENT + x) / off.scale;
    const float yInDem = (off.dy * util::EXTENT + y) / off.scale;
    const auto dim = static_cast<float>(demData.dim);
    const float px = util::clamp(xInDem / util::EXTENT * dim - 0.5f, -0.5f, dim - 0.5f);
    const float py = util::clamp(yInDem / util::EXTENT * dim - 0.5f, -0.5f, dim - 0.5f);
    const auto x0 = static_cast<int32_t>(std::floor(px));
    const auto y0 = static_cast<int32_t>(std::floor(py));
    const float fx = px - static_cast<float>(x0);
    const float fy = py - static_cast<float>(y0);
    // As the terrain shader: the ground texels alone, and sea level where there are none
    const std::array<double, 4> heights{static_cast<double>(demData.getElevation(x0, y0)),
                                        static_cast<double>(demData.getElevation(x0 + 1, y0)),
                                        static_cast<double>(demData.getElevation(x0, y0 + 1)),
                                        static_cast<double>(demData.getElevation(x0 + 1, y0 + 1))};
    return static_cast<float>(groundBilinear(heights, fx, fy, plane));
}

/// Every DEM tile the source currently holds with decoded data - rendered ones and the
/// ancestors retained for elevation lookups - keyed by unwrapped tile.
struct LoadedDEMTile {
    UnwrappedTileID id;
    const DEMData* data;
};

std::vector<LoadedDEMTile> loadedDEMTiles(const RenderSource* demSource) {
    std::vector<LoadedDEMTile> out;
    std::unordered_set<UnwrappedTileID> seen;
    // Core builds without RTTI; a raster-dem render source is always a RenderTileSource.
    if (!demSource || demSource->baseImpl->type != style::SourceType::RasterDEM) {
        return out;
    }
    const auto* tileSource = static_cast<const RenderTileSource*>(demSource);
    for (const auto& [id, tile] : tileSource->getTilePyramid().getTiles()) {
        if (!tile || tile->kind != Tile::Kind::RasterDEM) {
            continue;
        }
        auto* demTile = static_cast<RasterDEMTile*>(tile.get());
        auto* bucket = demTile->getBucket();
        if (!bucket) {
            continue;
        }
        const auto& demData = bucket->getDEMData();
        if (!demData.getImagePtr() || demData.getImagePtr()->size.isEmpty() || demData.dim <= 0) {
            continue;
        }
        // Overscaled ids can share an unwrapped tile; the first one wins
        const UnwrappedTileID unwrapped = id.toUnwrapped();
        if (!seen.insert(unwrapped).second) {
            continue;
        }
        out.push_back({.id = unwrapped, .data = &demData});
    }
    return out;
}

// Set by tests only (RenderTerrain::setMaxDEMTexturesForTesting); 0 keeps the default cap
std::atomic<size_t> demTextureCapOverride{0};

} // namespace

RenderTerrain::RenderTerrain(Immutable<style::Terrain::Impl> impl_)
    : impl(std::move(impl_)) {}

RenderTerrain::~RenderTerrain() = default;

bool RenderTerrain::takeExaggeration(const Immutable<style::Terrain::Impl>& changed) {
    if (changed->sourceID != impl->sourceID || changed->plane != impl->plane) {
        return false;
    }
    // the ground stands higher or lower under a still camera: what hides labels moved
    if (changed->exaggeration != impl->exaggeration) {
        depthDirty = true;
    }
    impl = changed;
    return true;
}

namespace {
std::set<UnwrappedTileID> dilatedCover(const util::TileCoverParameters& coverParams, std::set<UnwrappedTileID> out) {
    // One-ring cover dilation. tileCover is a top-down DFS that only descends into tiles
    // whose (sea-level) ancestor intersects the frustum, so a frontier tile whose terrain
    // rises into view but whose flat ancestor was culled is never even visited - it stays
    // out of the cover, and the terrain draws a skirt with nothing behind it, until a
    // camera nudge shifts the frustum and pulls it in. Add every 8-neighbour of the cover,
    // then keep only those whose elevation-extended bounds still intersect the frustum
    // (frustumCull, using the DEM provider's conservative fallback range for the
    // not-yet-loaded neighbours). The elevation sign decides which neighbours survive, so
    // this is correct for terrain above OR below sea level (bathymetry) without hardcoding
    // a direction; the frustum trim stops it from tripling the cover like a blind ring
    // would. Drop the frustumCull line to fall back to a pure uniform 1-ring dilation.
    // The cover's own tiles passed tileCover's stricter test: only the new neighbours are culled.
    // RenderTerrain::dilateCover leaves out ground a tile of another zoom already covers.
    std::set<UnwrappedTileID> neighbours;
    const auto ring = RenderTerrain::dilateCover(out);
    std::set_difference(ring.begin(), ring.end(), out.begin(), out.end(), std::inserter(neighbours, neighbours.end()));
    if (!neighbours.empty()) {
        const auto kept = util::frustumCull(coverParams, neighbours);
        out.insert(kept.begin(), kept.end());
    }
    return out;
}
} // namespace

void RenderTerrain::setMaxDEMTexturesForTesting(size_t cap) {
    demTextureCapOverride = cap;
}

std::set<UnwrappedTileID> RenderTerrain::computeMeshCover(
    const TransformState& state, const std::shared_ptr<UpdateParameters>& updateParameters) const {
    std::set<UnwrappedTileID> out;
    if (!demSource) {
        return out;
    }

    // Elevation-aware visibility: terrain leaning towards the camera occupies
    // screen space its flat footprint does not, so the cover is tested against the
    // DEM height rather than the z=0 plane (as util::tileCover / gl-js do).
    DEMElevationProvider elevationProvider(demSource, getExaggeration(), getPlane());

    // Cover at the tile size the DEM source selects tiles with, so the mesh lands on the zoom its
    // DEM tiles are on. Meshing shallower than the DEM leaves its tiles descendants, which the
    // per-tile lookup cannot match, so the mesh renders flat off the placeholder; it also
    // undersamples the DEM, aliasing the relief into waves on the fixed 128x128 mesh. Still the
    // elevation-aware ideal cover from the view, not the DEM's loaded tile set.
    const uint16_t terrainCoverTileSize = demSource->getTileSize();
    // Deeper than the DEM goes, as maplibre-gl-js does: a tile past its maxzoom samples its DEM
    // ancestor through a sub-tile offset (the ancestor fallback in update()), and its drape
    // target covers a smaller area. Capped at the DEM's maxzoom, a close-up at z16 over a
    // z12 DEM stretched each target 8x (dotted roads, blocky imagery). How deep depends on the
    // load mode (meshMaxZoom): Quality follows the view as gl-js does; Balanced and Performance
    // stop sooner, since each level deeper adds tiles, and drape memory with them.
    const TerrainLoadMode loadMode = updateParameters ? updateParameters->terrainLoadMode : TerrainLoadMode::Quality;
    const Range<uint8_t> zoomRange{0, meshMaxZoom(loadMode, demSource->getMaxZoom())};

    // LOD parameters from the frame drive the same near-high/far-low zoom
    // selection every other source uses, so the near field drapes at a higher
    // zoom (smaller ground area per drape target = sharper draped content).
    util::TileCoverParameters coverParams{
        .transformState = state, .detailFromTheEye = true, .elevationProvider = &elevationProvider};
    // The finest tiles go under the camera (where the screen is densest), as the mesh-tile cap below
    // keeps the tiles nearest it; measured from the map centre, a steep pitch gives the ground at the
    // bottom of the screen the coarsest tiles of the cover.
    coverParams.tileLodOrigin = meshTileCapOrigin(state);
    coverParams.heldEye = heldEye;
    double zoomShift = 0.0;
    if (updateParameters) {
        coverParams.tileLodMinRadius = updateParameters->tileLodMinRadius;
        coverParams.tileLodScale = updateParameters->tileLodScale;
        coverParams.tileLodPitchThreshold = updateParameters->tileLodPitchThreshold;
        coverParams.tileLodMode = updateParameters->tileLodMode;
        zoomShift = updateParameters->tileLodZoomShift;
    }

    // Tipped level over high ground the walk split tens of thousands of tiles to the horizon,
    // which the cap then merged back into a few dozen: it stops well short of that.
    util::TileCoverParameters walk = coverParams;
    if (updateParameters) {
        walk.tileLimit = meshCoverWalkLimit(updateParameters->terrainLoadMode);
        walk.tileLimitOrigin = meshTileCapOrigin(state);
        walk.coarserPastTheLimit = true;
    }
    // The adaptive rule's zoom at the centre, before rounding (GL JS's requestedCenterZoom)
    walk.requestedCenterZoom = util::clamp<double>(
                                   state.getZoom() + zoomShift, state.getMinZoom(), state.getMaxZoom()) +
                               util::log2(util::tileSize_D / terrainCoverTileSize);
    const auto viewCover = [&]() {
        std::set<UnwrappedTileID> cover;
        const double zoom = util::clamp<double>(state.getZoom() + zoomShift, state.getMinZoom(), state.getMaxZoom());
        const int32_t overscaledZoom = util::coveringZoomLevel(
            zoom, style::SourceType::RasterDEM, terrainCoverTileSize);
        if (overscaledZoom < static_cast<int32_t>(zoomRange.min)) {
            return cover;
        }
        const int32_t idealZoom = std::min<int32_t>(zoomRange.max, overscaledZoom);
        for (const auto& id :
             util::tileCover(walk, static_cast<uint8_t>(idealZoom), zoomRange, static_cast<uint8_t>(overscaledZoom))) {
            cover.insert(id.toUnwrapped());
        }
        return dilatedCover(coverParams, std::move(cover));
    };
    const auto* demWithRanges = demSource->baseImpl->type == style::SourceType::RasterDEM
                                    ? static_cast<const RenderRasterDEMSource*>(demSource)
                                    : nullptr;
    const auto key = MeshCoverKey::of(walk,
                                      zoomShift,
                                      demSource,
                                      demWithRanges ? demWithRanges->getElevationGeneration() : 0,
                                      getExaggeration(),
                                      getPlane(),
                                      terrainCoverTileSize,
                                      zoomRange);
    if (!meshCoverMemo || meshCoverMemo->first != key) {
        meshCoverMemo.emplace(key, viewCover());
    }
    out = meshCoverMemo->second;
    // 296: past the height model the map lies flat at sea level on the placeholder DEM, as the
    // plane does within it; cut off there, the view past the model showed only the sky.
    // Standing low, a nearer ridge hides the ground behind it: that ground gets no mesh or drape.
    // Only a loaded DEM's range counts, its own or an ancestor's: the nearby guess may stand higher.
    if (demWithRanges) {
        if (const auto eye = state.getFreeCameraOptions().getLocation()) {
            const double latRad = util::deg2rad(eye->location.latitude());
            const std::array<double, 2> at{eye->location.longitude() / 360.0 + 0.5,
                                           0.5 - std::log(std::tan(M_PI / 4.0 + latRad / 2.0)) / (2.0 * M_PI)};
            const double metresPerUnit = util::M2PI * util::EARTH_RADIUS_M * std::cos(latRad);
            const double exaggeration = getExaggeration();
            const auto plane = getPlane();
            const auto heights = [&](const CanonicalTileID& id) -> std::optional<Range<double>> {
                const auto range = demWithRanges->getCellElevationRange(id);
                if (!range) {
                    return std::nullopt;
                }
                const double low = plane && range->min <= *plane + 1 ? std::min(range->min, 0) : range->min;
                return Range<double>{low * exaggeration, range->max * exaggeration};
            };
            for (const auto& id : hiddenBehindNearer(out, at, eye->altitude, metresPerUnit, heights)) {
                out.erase(id);
            }
        }
    }
    // Over the budget, the farthest tiles merge into their parents until it fits: the ground
    // reaches the horizon, coarser the farther it is, and the near ground keeps its detail. The
    // whole mesh one level coarser blurred the ground in front of the camera, and dropping the
    // far tiles pulled the haze in front of the cut; both snapped as a zoom crossed the budget.
    if (updateParameters) {
        std::vector<OverscaledTileID> merged;
        merged.reserve(out.size());
        for (const auto& id : out) {
            merged.emplace_back(id.canonical.z, id.wrap, id.canonical);
        }
        util::mergeFarthestTiles(merged,
                                 terrainLoadBudget(updateParameters->terrainLoadMode).maxMeshTiles,
                                 meshTileCapOrigin(state),
                                 zoomRange.min);
        out.clear();
        for (const auto& id : merged) {
            out.insert(id.toUnwrapped());
        }
    }

    // Whatever the merge could not fit (parents stop at the DEM's minzoom): keep those nearest the
    // camera, drop the farthest (the horizon tiles a high tilt pulls in). Nearest the camera, not the map centre: at a
    // steep tilt the centre is far ahead, and the tiles right under the camera - the bottom corners of the screen, the
    // biggest on it - would rank as far and be dropped, showing the skirts of the tiles behind
    // them as streaks. Per-mode cap (TerrainLoadBudget::maxMeshTiles): Quality keeps
    // a generous cap so terrain render distance stays long; Balanced/Performance trade distance
    // for frame time. It caps the cover, not just the mesh: the drape-target pool allocates a
    // drape target per cover tile, so a cap on the mesh alone still allocated one for every
    // tile it dropped.
    if (updateParameters) {
        const auto origin = meshTileCapOrigin(state);
        // Up to the pitch threshold the cover has one zoom: at the threshold on a phone, 67 tiles
        // of the DEM's own zoom, which cannot merge. Dropping the farthest of them left the far
        // corners of the view to the sky.
        const bool oneZoom = coverParams.tileLodMode != TileLodMode::Adaptive &&
                             state.getPitch() <= coverParams.tileLodPitchThreshold;
        const size_t cap = meshTileCap(terrainLoadBudget(updateParameters->terrainLoadMode).maxMeshTiles,
                                       state.getPitch(),
                                       state.getFieldOfView(),
                                       oneZoom);
        auto kept = nearestMeshTiles(out, cap, origin);
        // Where the first dropped tile begins, so the fog can be full before the cover ends.
        double nearestDropped2 = std::numeric_limits<double>::infinity();
        for (const auto& id : out) {
            if (!kept.count(id)) {
                nearestDropped2 = std::min(nearestDropped2, nearestPointDist2(id, origin));
            }
        }
        double reach = std::numeric_limits<double>::infinity();
        if (std::isfinite(nearestDropped2)) {
            const double metresPerUnit = util::M2PI * util::EARTH_RADIUS_M *
                                         std::cos(util::deg2rad(state.getLatLng().latitude()));
            reach = std::sqrt(nearestDropped2) * metresPerUnit;
        }
        coverReach.update(reach, util::MonotonicTimer::now().count(), state.getFogEnd());
        out = std::move(kept);
    }
    return out;
}

void RenderTerrain::updateCurtainlessEdges(const std::set<UnwrappedTileID>& meshTiles) {
    const auto loaded = loadedDEMTiles(demSource);
    std::size_t inputs = std::hash<std::size_t>{}(meshTiles.size() * 31 + loaded.size());
    for (const auto& id : meshTiles) {
        inputs = inputs * 1099511628211u ^ std::hash<UnwrappedTileID>{}(id);
    }
    for (const auto& tile : loaded) {
        inputs = inputs * 1099511628211u ^ std::hash<UnwrappedTileID>{}(tile.id);
    }
    if (inputs == curtainInputs) {
        return;
    }
    curtainInputs = inputs;

    std::unordered_map<UnwrappedTileID, const DEMData*> dems;
    uint8_t deepest = 0;
    for (const auto& tile : loaded) {
        dems.emplace(tile.id, tile.data);
        deepest = std::max(deepest, tile.id.canonical.z);
    }
    const auto plane = getPlane();
    // A neighbour's DEM lies within a few zooms of the tile's own
    int from = deepest;
    // Ground in the deepest DEM tile holding the point; nothing known where none is loaded
    const auto groundAt = [&](double x, double y) -> std::optional<bool> {
        if (x < 0.0 || y < 0.0 || x >= 1.0 || y >= 1.0) {
            return std::nullopt;
        }
        for (int z = from; z >= 0; --z) {
            const double scale = static_cast<double>(1u << z);
            const auto tx = static_cast<uint32_t>(x * scale);
            const auto ty = static_cast<uint32_t>(y * scale);
            const auto found = dems.find(UnwrappedTileID(static_cast<uint8_t>(z), tx, ty));
            if (found == dems.end()) {
                continue;
            }
            const DEMData& dem = *found->second;
            const auto px = std::clamp(static_cast<int32_t>((x * scale - tx) * dem.dim), 0, dem.dim - 1);
            const auto py = std::clamp(static_cast<int32_t>((y * scale - ty) * dem.dim), 0, dem.dim - 1);
            return !plane || dem.get(px, py) != static_cast<int32_t>(std::trunc(*plane));
        }
        return std::nullopt;
    };
    curtainlessByTile.clear();
    for (const auto& id : meshTiles) {
        from = std::min<int>(deepest, id.canonical.z + 3);
        if (const auto edges = terrain::curtainlessEdges(id.canonical, groundAt)) {
            curtainlessByTile.emplace(OverscaledTileID(id.canonical.z, id.wrap, id.canonical), edges);
        }
    }
}

RenderTerrain::MeshCoverKey RenderTerrain::MeshCoverKey::of(const util::TileCoverParameters& view,
                                                            double zoomShift,
                                                            const RenderSource* source,
                                                            uint64_t elevationGeneration,
                                                            double exaggeration,
                                                            std::optional<float> plane,
                                                            uint16_t tileSize,
                                                            Range<uint8_t> zoomRange) {
    const auto& state = view.transformState;
    const LatLng centre = state.getLatLng();
    return {.source = source,
            .elevationGeneration = elevationGeneration,
            .exaggeration = exaggeration,
            .plane = plane,
            .tileSize = tileSize,
            .minZoom = zoomRange.min,
            .maxZoom = zoomRange.max,
            .projection = state.getProjectionMatrix(),
            .camera = {{state.getZoom(),
                        centre.latitude(),
                        centre.longitude(),
                        state.getCenterAltitude(),
                        state.getPitch(),
                        state.getMinZoom(),
                        state.getMaxZoom()}},
            .size = {{static_cast<double>(state.getSize().width), static_cast<double>(state.getSize().height)}},
            .viewportMode = static_cast<int>(state.getViewportMode()),
            .lod = {{view.tileLodMinRadius, view.tileLodScale, view.tileLodPitchThreshold, zoomShift}},
            .heldEye = view.heldEye,
            .lodMode = static_cast<int>(view.tileLodMode),
            .walkLimit = view.tileLimit};
}

std::array<float, 3> RenderTerrain::demTileMapping(const CanonicalTileID& tile, const CanonicalTileID& demTile) {
    const auto off = demSubTileOffset(tile, demTile);
    return {{1.0f / (util::EXTENT * off.scale), off.dx / off.scale, off.dy / off.scale}};
}

std::set<UnwrappedTileID> RenderTerrain::dilateCover(const std::set<UnwrappedTileID>& cover) {
    // Every tile kept (true) and every ancestor of one (false): a neighbour in it lies over a tile
    // kept. Hashed: a wide cover asks it for every ancestor of every neighbour.
    std::unordered_map<UnwrappedTileID, bool> kept;
    kept.reserve(cover.size() * 3);
    const auto keep = [&](const UnwrappedTileID& id) {
        kept[id] = true;
        for (int z = id.canonical.z - 1; z >= 0; --z) {
            // Once an ancestor is in, so are all of its own.
            if (!kept.try_emplace(UnwrappedTileID(id.wrap, id.canonical.scaledTo(static_cast<uint8_t>(z))), false)
                     .second) {
                break;
            }
        }
    };
    for (const auto& id : cover) keep(id);
    // Whether a tile kept lies over this tile (an ancestor of it), or under it.
    const auto coveredAlready = [&](const UnwrappedTileID& tile) {
        if (kept.contains(tile)) return true;
        for (int z = tile.canonical.z - 1; z >= 0; --z) {
            const auto found = kept.find(UnwrappedTileID(tile.wrap, tile.canonical.scaledTo(static_cast<uint8_t>(z))));
            if (found != kept.end() && found->second) {
                return true;
            }
        }
        return false;
    };

    std::vector<UnwrappedTileID> added;
    for (const auto& id : cover) {
        const int32_t numTiles = 1 << id.canonical.z;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                const int ny = static_cast<int>(id.canonical.y) + dy;
                if (ny < 0 || ny >= numTiles) continue; // nothing past the poles
                int nx = static_cast<int>(id.canonical.x) + dx;
                int nwrap = id.wrap;
                if (nx < 0) {
                    nx += numTiles;
                    --nwrap;
                } else if (nx >= numTiles) {
                    nx -= numTiles;
                    ++nwrap;
                }
                const UnwrappedTileID neighbour(
                    static_cast<int16_t>(nwrap),
                    CanonicalTileID(id.canonical.z, static_cast<uint32_t>(nx), static_cast<uint32_t>(ny)));
                // The neighbour at this tile's zoom may sit over ground a tile of another zoom
                // already covers (the cover mixes zooms, a finer tile beside a coarser one): meshing
                // it would add a second surface over that ground, sampled from a coarser or finer
                // DEM, and a drape target and its texture to hold it. Only ground the cover
                // leaves out is worth a tile.
                if (coveredAlready(neighbour)) continue;
                added.push_back(neighbour);
                keep(neighbour);
            }
        }
    }
    std::set<UnwrappedTileID> dilated = cover;
    dilated.insert(added.begin(), added.end());
    return dilated;
}

double RenderTerrain::screenEdge(const UnwrappedTileID& id, const TransformState& state) const {
    const double tiles = std::exp2(id.canonical.z);
    const double worldSize = Projection::worldSize(state.getScale());
    const double west = (id.canonical.x / tiles + id.wrap) * worldSize;
    const double north = id.canonical.y / tiles * worldSize;
    const double side = worldSize / tiles;
    const LatLng middle = Projection::unproject({west + side / 2, north + side / 2}, state.getScale());
    const double height = getElevationForLatLng(middle).value_or(0.0) /
                          Projection::getMetersPerPixelAtLatitude(middle.latitude(), state.getZoom());
    const auto& projection = state.getProjectionMatrix();
    const auto size = state.getSize();
    const auto onScreen = [&](double x, double y) {
        vec4 clip;
        matrix::transformMat4(clip, vec4{{x, y, height, 1.0}}, projection);
        const double w = std::max(clip[3], 1.0);
        return std::array<double, 2>{{(clip[0] / w + 1) / 2 * size.width, (1 - clip[1] / w) / 2 * size.height}};
    };
    const std::array<std::array<double, 2>, 4> corners{{onScreen(west, north),
                                                        onScreen(west + side, north),
                                                        onScreen(west + side, north + side),
                                                        onScreen(west, north + side)}};
    double longest = 0.0;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& a = corners[i];
        const auto& b = corners[(i + 1) % 4];
        longest = std::max(longest, std::hypot(b[0] - a[0], b[1] - a[1]));
    }
    return longest;
}

double RenderTerrain::screenFlatness(const UnwrappedTileID& id, const TransformState& state) const {
    const double tiles = std::exp2(id.canonical.z);
    const double worldSize = Projection::worldSize(state.getScale());
    const double west = (id.canonical.x / tiles + id.wrap) * worldSize;
    const double north = id.canonical.y / tiles * worldSize;
    const double side = worldSize / tiles;
    const LatLng middle = Projection::unproject({west + side / 2, north + side / 2}, state.getScale());
    const double height = getElevationForLatLng(middle).value_or(0.0) /
                          Projection::getMetersPerPixelAtLatitude(middle.latitude(), state.getZoom());
    const auto size = state.getSize();
    return groundFlatness(state.getProjectionMatrix(), west, north, side, height, size.width, size.height);
}

bool RenderTerrain::sightBlocked(const TransformState& state) const {
    const auto eye = state.getFreeCameraOptions().getLocation();
    if (!demSource || !eye) {
        cutting = false;
        return false;
    }
    const LatLng centre = state.getLatLng();
    const double centreAltitude = state.getCenterAltitude();
    const double dLat = eye->location.latitude() - centre.latitude();
    const double dLng = eye->location.longitude() - centre.longitude();
    // The last tenth before the centre is the slope it stands on, not a mountain in the way.
    constexpr int samples = 32;
    double highest = -std::numeric_limits<double>::infinity();
    for (int i = 2; i < samples; ++i) {
        const double f = static_cast<double>(i) / samples;
        const LatLng along(centre.latitude() + f * dLat, centre.longitude() + f * dLng);
        const double ground = getElevationForLatLng(along).value_or(0.0);
        if (ground != 0.0) {
            highest = std::max(highest, ground - (centreAltitude + f * (eye->altitude - centreAltitude)));
        }
    }
    // On once the ground rises above the line, off only once it is well clear: a ridge that
    // grazes the line would otherwise switch the cut on and off from one frame to the next.
    cutting = cutting ? highest > -kCutReleaseM : highest > 0.0;
    return cutting;
}

void RenderTerrain::holdDetailFrom(const TransformState& state) {
    if (const auto eye = state.getFreeCameraOptions().position) {
        heldEye = util::heldEye(heldEye, *eye);
    }
}

std::array<double, 2> RenderTerrain::meshTileCapOrigin(const TransformState& state) {
    // The ground under the camera in normalized web-mercator [0,1] (standard projection): the
    // map centre, moved back along the view by the camera's horizontal distance from it.
    const LatLng center = state.getLatLng();
    const double latRad = util::deg2rad(center.latitude());
    const double back = state.getCameraToCenterDistance() * std::sin(state.getPitch()) /
                        Projection::worldSize(state.getScale());
    const double compass = -state.getBearing(); // radians, clockwise from north
    return {center.longitude() / 360.0 + 0.5 - back * std::sin(compass),
            0.5 - std::log(std::tan(M_PI / 4.0 + latRad / 2.0)) / (2.0 * M_PI) + back * std::cos(compass)};
}

std::set<UnwrappedTileID> RenderTerrain::hiddenBehindNearer(
    const std::set<UnwrappedTileID>& cover,
    const std::array<double, 2>& eye,
    double eyeAltitude,
    double metresPerUnit,
    const std::function<std::optional<Range<double>>(const CanonicalTileID&)>& heights) {
    // The horizon by quarter degrees of compass: the steepest slope, rise over run, under which
    // the ground already passed hides everything farther.
    constexpr int kBuckets = 1440;
    constexpr double kStep = 2.0 * M_PI / kBuckets;
    // A tile has to be this much under the horizon, so one grazing it never flickers.
    constexpr double kSlack = 0.002;
    // A tile hides by quarters of its side: one spanning a valley and a ridge still hides by the
    // ridge. The mesh's rows run along those lines, so nothing drawn dips below a quarter's range.
    constexpr uint8_t kCellLevels = 2;
    struct Ground {
        UnwrappedTileID id;
        double nearest;
        double farthest;
        double start;
        double end;
        Range<double> height;
        bool holdsEye;
    };
    struct Corner {
        double distance;
        double angle;
    };
    const auto corner = [&](double x, double y) {
        const double dx = x - eye[0];
        const double dy = y - eye[1];
        return Corner{std::hypot(dx, dy), std::atan2(dx, -dy)};
    };
    // Corners in the order NW, NE, SW, SE; the first one's compass angle is the arc's reference.
    const auto fromCorners = [&](const UnwrappedTileID& id,
                                 const Range<double>& height,
                                 double x0,
                                 double y0,
                                 double x1,
                                 double y1,
                                 const std::array<Corner, 4>& corners) {
        const bool holdsEye = eye[0] >= x0 && eye[0] <= x1 && eye[1] >= y0 && eye[1] <= y1;
        const double nx = std::clamp(eye[0], x0, x1) - eye[0];
        const double ny = std::clamp(eye[1], y0, y1) - eye[1];
        const double first = corners[0].angle;
        double farthest = corners[0].distance;
        double low = 0.0;
        double high = 0.0;
        for (size_t i = 1; i < corners.size(); ++i) {
            farthest = std::max(farthest, corners[i].distance);
            // Both angles lie in [-pi, pi], so one turn brings the difference into it as
            // std::remainder would; subtracting the nearby 2 pi is exact (Sterbenz).
            double turn = corners[i].angle - first;
            if (turn > M_PI) {
                turn -= 2.0 * M_PI;
            } else if (turn < -M_PI) {
                turn += 2.0 * M_PI;
            }
            low = std::min(low, turn);
            high = std::max(high, turn);
        }
        const double start = first + low + 2.0 * M_PI;
        return Ground{id,
                      std::hypot(nx, ny) * metresPerUnit,
                      farthest * metresPerUnit,
                      start / kStep,
                      (start + high - low) / kStep,
                      height,
                      holdsEye};
    };
    const auto ground = [&](const UnwrappedTileID& id, const Range<double>& height) {
        const double scale = static_cast<double>(1u << id.canonical.z);
        const double x0 = static_cast<double>(id.canonical.x) / scale + id.wrap;
        const double y0 = static_cast<double>(id.canonical.y) / scale;
        const double x1 = x0 + 1.0 / scale;
        const double y1 = y0 + 1.0 / scale;
        return fromCorners(
            id, height, x0, y0, x1, y1, {corner(x0, y0), corner(x1, y0), corner(x0, y1), corner(x1, y1)});
    };

    std::vector<Ground> tiles;
    for (const auto& id : cover) {
        if (const auto height = heights(id.canonical)) {
            tiles.push_back(ground(id, *height));
        }
    }
    std::sort(tiles.begin(), tiles.end(), [](const Ground& a, const Ground& b) {
        return a.nearest < b.nearest || (a.nearest == b.nearest && a.id < b.id);
    });

    std::vector<double> horizon(kBuckets, -std::numeric_limits<double>::infinity());
    const auto line = [&](int bucket) -> double& {
        return horizon[((bucket % kBuckets) + kBuckets) % kBuckets];
    };
    // Shown ground, farthest last, waiting until a tile wholly beyond it is asked about.
    std::deque<Ground> cells;
    const auto later = [](const Ground* a, const Ground* b) {
        return a->farthest > b->farthest;
    };
    std::priority_queue<const Ground*, std::vector<const Ground*>, decltype(later)> waiting(later);
    const auto hides = [&](const Ground& shown) {
        constexpr uint32_t side = 1u << kCellLevels;
        const auto& parent = shown.id.canonical;
        const auto z = static_cast<uint8_t>(parent.z + kCellLevels);
        const double scale = static_cast<double>(1u << z);
        // Neighbouring cells share corners. These dyadic coordinates are exact, so each is the
        // corner the cell's own x0 + 1 / scale would reach.
        std::array<double, side + 1> xs;
        std::array<double, side + 1> ys;
        for (uint32_t i = 0; i <= side; ++i) {
            xs[i] = static_cast<double>((parent.x << kCellLevels) + i) / scale + shown.id.wrap;
            ys[i] = static_cast<double>((parent.y << kCellLevels) + i) / scale;
        }
        std::array<std::array<Corner, side + 1>, side + 1> grid;
        for (uint32_t y = 0; y <= side; ++y) {
            for (uint32_t x = 0; x <= side; ++x) {
                grid[y][x] = corner(xs[x], ys[y]);
            }
        }
        for (uint32_t y = 0; y < side; ++y) {
            for (uint32_t x = 0; x < side; ++x) {
                const CanonicalTileID cell(z, (parent.x << kCellLevels) + x, (parent.y << kCellLevels) + y);
                auto part = fromCorners(UnwrappedTileID(shown.id.wrap, cell),
                                        heights(cell).value_or(shown.height),
                                        xs[x],
                                        ys[y],
                                        xs[x + 1],
                                        ys[y + 1],
                                        {grid[y][x], grid[y][x + 1], grid[y + 1][x], grid[y + 1][x + 1]});
                if (!part.holdsEye) {
                    cells.push_back(part);
                    waiting.push(&cells.back());
                }
            }
        }
    };
    std::set<UnwrappedTileID> hidden;
    for (const auto& tile : tiles) {
        while (!waiting.empty() && waiting.top()->farthest <= tile.nearest) {
            const Ground& near = *waiting.top();
            waiting.pop();
            // A sight line past it crosses it somewhere between its nearest and farthest point.
            const double rise = near.height.min - eyeAltitude;
            const double slope = rise / (rise >= 0.0 ? near.farthest : std::max(near.nearest, 1.0));
            // It holds the buckets whose middle it spans, so ground abutting it holds the rest.
            const int last = static_cast<int>(std::floor(near.end - 0.5));
            for (int b = static_cast<int>(std::ceil(near.start - 0.5)); b <= last; ++b) {
                line(b) = std::max(line(b), slope);
            }
        }
        if (tile.holdsEye) {
            hides(tile);
            continue;
        }
        const double rise = tile.height.max - eyeAltitude;
        const double top = rise / (rise >= 0.0 ? std::max(tile.nearest, 1.0) : tile.farthest);
        bool shown = false;
        const int last = static_cast<int>(std::floor(tile.end));
        for (int b = static_cast<int>(std::floor(tile.start)); b <= last && !shown; ++b) {
            shown = top >= line(b) - kSlack;
        }
        if (shown) {
            hides(tile);
        } else {
            hidden.insert(tile.id);
        }
    }
    return hidden;
}

double RenderTerrain::nearestPointDist2(const UnwrappedTileID& id, const std::array<double, 2>& origin) {
    const double scale = static_cast<double>(1u << id.canonical.z);
    const double x0 = static_cast<double>(id.canonical.x) / scale + id.wrap;
    const double y0 = static_cast<double>(id.canonical.y) / scale;
    const double dx = std::max({0.0, x0 - origin[0], origin[0] - (x0 + 1.0 / scale)});
    const double dy = std::max({0.0, y0 - origin[1], origin[1] - (y0 + 1.0 / scale)});
    return dx * dx + dy * dy;
}

size_t RenderTerrain::meshTileCap(const size_t modeCap,
                                  const double pitch,
                                  const double fieldOfView,
                                  const bool oneZoom) {
    const bool topEdgeOnTheGround = pitch + fieldOfView / 2.0 < std::numbers::pi / 2.0;
    return oneZoom && topEdgeOnTheGround ? modeCap * 2 : modeCap;
}

std::set<UnwrappedTileID> RenderTerrain::nearestMeshTiles(std::set<UnwrappedTileID> tiles,
                                                          size_t maxTiles,
                                                          const std::array<double, 2>& origin) {
    if (maxTiles == 0 || tiles.size() <= maxTiles) {
        return tiles;
    }
    // Ranked by the tile's nearest point, not its centre: every tile that begins within some
    // distance is kept, so the ground is whole out to there and the cover grows outwards from
    // the camera. By centre, a big far tile could outrank smaller ones in front of it, which
    // left a hole with a ridge behind it.
    const auto tileDist2 = [&](const UnwrappedTileID& id) {
        return nearestPointDist2(id, origin);
    };

    // Ties go by tile ID, so the same view keeps the same tiles from one call to the next.
    std::vector<UnwrappedTileID> sorted(tiles.begin(), tiles.end());
    std::partial_sort(sorted.begin(),
                      sorted.begin() + static_cast<std::ptrdiff_t>(maxTiles),
                      sorted.end(),
                      [&](const UnwrappedTileID& a, const UnwrappedTileID& b) {
                          const double da = tileDist2(a);
                          const double db = tileDist2(b);
                          return da < db || (da == db && a < b);
                      });
    return {sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(maxTiles)};
}

uint8_t RenderTerrain::meshZoomForEveryDEMPixel(const uint8_t demMaxZoom,
                                                const uint16_t demTileSize,
                                                const uint8_t meshMaxZoom) {
    // Levels past the DEM until 128 cells * 2^levels reach its pixels: one for 256 px, two for 512
    const auto levels = std::bit_width(static_cast<size_t>(std::max<uint16_t>(demTileSize, 1) - 1) / MESH_SIZE);
    return static_cast<uint8_t>(std::min<int>(meshMaxZoom, demMaxZoom + levels));
}

std::set<UnwrappedTileID> RenderTerrain::coarsenFarMeshTiles(std::set<UnwrappedTileID> tiles,
                                                             size_t maxTiles,
                                                             uint8_t minZoom,
                                                             const std::array<double, 2>& origin,
                                                             uint8_t originMinZoom) {
    if (maxTiles == 0 || tiles.size() <= maxTiles) {
        return tiles;
    }

    // A parent can take its children's place when they are leaves: no tile inside it goes deeper
    // than its children, so the merge never swallows finer tiles nearer the camera and drops at
    // most three tiles. Parents of tiles at minZoom are not candidates. Each parent counts the
    // tiles directly inside it and those deeper, kept up to date as tiles merge, so a round
    // costs the depth of the tiles it touches, not the size of the cover.
    struct Count {
        int children = 0;
        int deeper = 0;
        bool queued = false;
    };
    std::unordered_map<UnwrappedTileID, Count> counts;

    // The zoom the cover asked for in each tile: its own, and for a tile merged from children the
    // deepest of theirs. While the cover holds tiles at or below minZoom, which cannot merge, a
    // parent may take its children's place only within maxCoarseningLevels of that zoom; past it
    // the cap drops the farthest tiles instead. Those are the ones that cannot merge, the far
    // ground a wide view pulls in, where a tile covers least of the screen.
    std::unordered_map<UnwrappedTileID, uint8_t> asked;
    for (const auto& id : tiles) {
        asked.emplace(id, id.canonical.z);
    }
    const bool limited = std::ranges::any_of(tiles,
                                             [&](const UnwrappedTileID& id) { return id.canonical.z <= minZoom; });
    const auto withinLimit = [&](const UnwrappedTileID& parent) {
        if (!limited) {
            return true;
        }
        uint8_t deepest = parent.canonical.z;
        for (const auto& child : parent.children()) {
            if (const auto found = asked.find(child); found != asked.end() && tiles.contains(child)) {
                deepest = std::max(deepest, found->second);
            }
        }
        return deepest <= parent.canonical.z + maxCoarseningLevels;
    };

    // The parents ready to merge, farthest first. Ties go by tile ID, as in nearestMeshTiles.
    struct Candidate {
        double dist2;
        UnwrappedTileID id;
        bool operator<(const Candidate& other) const {
            return dist2 > other.dist2 || (dist2 == other.dist2 && id < other.id);
        }
    };
    std::set<Candidate> ready;

    // A parent that holds the origin and is shallower than originMinZoom never takes its
    // children's place: the tile under the camera keeps its mesh fine enough for the DEM.
    const auto holdsOrigin = [&](const UnwrappedTileID& id) {
        const double across = std::exp2(static_cast<double>(id.canonical.z));
        const double x = (origin[0] - id.wrap) * across - id.canonical.x;
        const double y = origin[1] * across - id.canonical.y;
        return x >= 0.0 && x < 1.0 && y >= 0.0 && y < 1.0;
    };
    const auto refresh = [&](const UnwrappedTileID& id, Count& count) {
        const bool isReady = count.children > 0 && count.deeper == 0 &&
                             (id.canonical.z >= originMinZoom || !holdsOrigin(id)) && withinLimit(id);
        if (isReady == count.queued) {
            return;
        }
        const Candidate candidate{.dist2 = tileCentreDistance2(id, origin), .id = id};
        if (isReady) {
            ready.insert(candidate);
        } else {
            ready.erase(candidate);
        }
        count.queued = isReady;
    };

    // Adds (+1) or removes (-1) a tile in the counts of the parents it lies in; with `update`,
    // also refreshes them.
    const auto account = [&](const UnwrappedTileID& tile, int change, bool update) {
        if (tile.canonical.z <= minZoom) {
            return;
        }
        for (int z = tile.canonical.z - 1; std::cmp_greater_equal(z, minZoom); --z) {
            const UnwrappedTileID parent(tile.wrap, tile.canonical.scaledTo(static_cast<uint8_t>(z)));
            Count& count = counts[parent];
            (z == tile.canonical.z - 1 ? count.children : count.deeper) += change;
            if (update) {
                refresh(parent, count);
            }
        }
    };

    for (const auto& id : tiles) {
        account(id, 1, false);
    }
    for (auto& [id, count] : counts) {
        refresh(id, count);
    }

    // Each round takes tiles away or makes one shallower, so the loop ends by minZoom at the
    // latest.
    while (tiles.size() > maxTiles && !ready.empty()) {
        const UnwrappedTileID farthest = ready.begin()->id;
        uint8_t& farthestAsked = asked.try_emplace(farthest, farthest.canonical.z).first->second;
        for (const auto& child : farthest.children()) {
            if (const auto found = asked.find(child); found != asked.end() && tiles.contains(child)) {
                farthestAsked = std::max(farthestAsked, found->second);
            }
            if (tiles.erase(child) > 0) {
                account(child, -1, true);
            }
        }
        if (tiles.insert(farthest).second) {
            account(farthest, 1, true);
        }
    }
    return tiles;
}

void RenderTerrain::prepareSource(RenderOrchestrator& orchestrator) {
    // Find the DEM source if we haven't already (see header: must happen before
    // the frame's drape-target pool is built, or the first frame renders no terrain)
    if (!demSource && !impl->sourceID.empty()) {
        demSource = orchestrator.getRenderSource(impl->sourceID);
        if (!demSource) {
            Log::Warning(Event::Render, "Terrain could not find DEM source: " + impl->sourceID);
        }
    }
}

void RenderTerrain::update(RenderOrchestrator& orchestrator,
                           gfx::ShaderRegistry& shaders,
                           gfx::Context& context,
                           const TexturePool& texturePool,
                           const TransformState& state,
                           const std::shared_ptr<UpdateParameters>& updateParameters,
                           const RenderTree& /*renderTree*/,
                           UniqueChangeRequestVec& changes) {
    prepareSource(orchestrator);

    // Create layer group if we don't have one (including after rebuild)
    if (!layerGroup) {
        if (auto layerGroup_ = context.createLayerGroup(TERRAIN_LAYER_INDEX, /*initialCapacity=*/1, "terrain", false)) {
            layerGroup = std::move(layerGroup_);
            activateLayerGroup(true, changes);
        } else {
            Log::Error(Event::Render, "Failed to create terrain layer group");
            return;
        }
    }

    // Depth-pass twin of the terrain layer group; not activated in the
    // orchestrator, rendered only by renderDepth into the depth target
    if (!depthLayerGroup) {
        depthLayerGroup = context.createLayerGroup(TERRAIN_LAYER_INDEX, /*initialCapacity=*/1, "terrain-depth", false);
    }

    // Create tweaker if we don't have one
    if (!tweaker) {
        tweaker = std::make_unique<TerrainLayerTweaker>(this);
    }

    // The skirts are baked into the shared mesh, so a change of setting has to drop the mesh
    // and every tile drawable holding a buffer built from it.
    if (updateParameters && updateParameters->terrainSkirtLength != meshSkirtLength) {
        meshSkirtLength = updateParameters->terrainSkirtLength;
        mesh.reset();
        depthMesh.reset();
        coarserMeshes.clear();
        if (layerGroup) {
            layerGroup->clearDrawables();
        }
        if (depthLayerGroup) {
            depthLayerGroup->clearDrawables();
            depthDirty = true;
        }
        tilesWithDrawables.clear();
        boundDrapes.clear();
        boundGrids.clear();
    }

    // If we don't have a DEM source, we can't create terrain drawables
    if (!demSource) {
        return;
    }

    // Get tiles from the DEM source. None in view still builds the mesh, flat on the
    // placeholder, or nothing draped is drawn until a DEM tile arrives.
    auto renderTiles = demSource->getRawRenderTiles();

    // Cast to LayerGroup for addDrawable
    auto* lg = static_cast<LayerGroup*>(layerGroup.get());
    if (!lg) {
        return;
    }

    // The mesh (and drape) tile set: an elevation-aware, LOD-based ideal cover
    // taken straight from the view, not from the DEM source's loaded tiles - so a
    // sparse DEM's low-zoom fallback tiles don't drag the drape resolution down
    // (blurry roads) or leave uncovered areas as skirt. DEM/drape textures fall
    // back to ancestors per tile below while exact tiles load. tileCover already
    // limits to the frustum (elevation included), so no extra cull is needed.
    // Use the cover Renderer::Impl already computed for this frame when available: it is
    // the set the drape-target pool was built from (see setFrameMeshCover), and computing
    // it again here would repeat the work.
    // The cover is already capped per load mode (computeMeshCover).
    std::set<UnwrappedTileID> meshTiles = frameMeshCover ? std::move(*frameMeshCover)
                                                         : computeMeshCover(state, updateParameters);
    frameMeshCover.reset();
    // The map's heights are the drawn ground's (updateElevationIndex)
    drawnMeshTiles.assign(meshTiles.begin(), meshTiles.end());

    // A loaded DEM tile worth a texture: a mesh tile itself; an ancestor of one, which the mesh
    // falls back to while its own tile loads; or a descendant, which an elevated layer's tile
    // deeper than the mesh tile samples (getTerrainData).
    const auto relatedToMesh = [&](const UnwrappedTileID& id) {
        return std::any_of(meshTiles.begin(), meshTiles.end(), [&](const UnwrappedTileID& meshTile) {
            return meshTile == id || meshTile.isChildOf(id) || id.isChildOf(meshTile);
        });
    };

    // Make a texture for each loaded DEM tile related to the mesh tile set; a loaded tile
    // unrelated to it gets none. The DEM source's cover is not capped where the mesh is, so it
    // holds such tiles.
    ++demUpdateCounter;
#if MLN_RENDER_BACKEND_OPENGL
    // This frame's DEM data by tile, for packing a tile into the GL array once a mesh tile binds it
    std::unordered_map<UnwrappedTileID, const DEMData*> frameDEMData;
#endif
    for (const auto& loaded : loadedDEMTiles(demSource)) {
        const DEMData* demData = loaded.data;
#if MLN_RENDER_BACKEND_OPENGL
        frameDEMData.emplace(loaded.id, demData);
#endif
        {
            // All tiles come from the same raster-dem source, so they share one
            // encoding and DEM dimension
            demUnpackVector = demData->getUnpackVector();
            demDim = demData->dim;
            if (auto existing = demTextures.find(loaded.id); existing != demTextures.end()) {
                existing->second.lastUsed = demUpdateCounter;
                if (existing->second.borderRevision != demData->getBorderRevision() ||
                    existing->second.barePixels->getPlane() != getPlane()) {
                    *existing->second.barePixels = terrain::BarePixels(*demData, getPlane());
                }
                // A neighbour that loaded after the texture was made has backfilled the border
                // (RenderRasterDEMSource::onTileChanged), which the tile's edge samples. The
                // image is shared and already changed; the copy on the GPU is not. Send it
                // again, as gl-js does (needsDEMTextureUpload), or the edge keeps the stand-in
                // border and steps against its neighbour.
                if (existing->second.borderRevision != demData->getBorderRevision()) {
                    existing->second.borderRevision = demData->getBorderRevision();
                    existing->second.texture->setImage(demData->getImagePtr());
#if MLN_RENDER_BACKEND_OPENGL
                    // OpenGL uploads at once; Metal does it when the texture is next bound
                    existing->second.texture->upload();
                    // A tile already packed into the array is packed again; one not yet bound is
                    // packed from this frame's data when it is
                    if (demArrayLayer.contains(loaded.id)) {
                        packDEMArrayLayer(context, loaded.id, *demData);
                    }
#endif
                    context.renderingStats().numDEMTexturesRefreshed++;
                }
            } else if (relatedToMesh(loaded.id)) {
                if (auto texture = createDEMTexture(context, *demData)) {
                    context.renderingStats().numDEMTexturesCreated++;
                    // Keep the texture available for elevation sampling by non-draped layers
                    demTextures[loaded.id] = {.texture = texture,
                                              .dim = demData->dim,
                                              .lastUsed = demUpdateCounter,
                                              .borderRevision = demData->getBorderRevision(),
                                              .barePixels = std::make_shared<terrain::BarePixels>(*demData,
                                                                                                  getPlane())};
                }
            }
        }
    }

    // Drop drawables and cached DEM textures for tiles that left the mesh tile
    // set, keeping everything else intact between frames
    std::unordered_set<OverscaledTileID> currentTiles;
    for (const auto& id : meshTiles) {
        currentTiles.emplace(id.canonical.z, id.wrap, id.canonical);
    }
    lg->removeDrawablesIf(
        [&](gfx::Drawable& drawable) { return drawable.getTileID() && !currentTiles.contains(*drawable.getTileID()); });
    auto* depthLg = static_cast<LayerGroup*>(depthLayerGroup.get());
    if (depthLg) {
        if (depthLg->removeDrawablesIf([&](gfx::Drawable& drawable) {
                return drawable.getTileID() && !currentTiles.contains(*drawable.getTileID());
            }) > 0) {
            depthDirty = true;
        }
    }
    for (auto it = tilesWithDrawables.begin(); it != tilesWithDrawables.end();) {
        if (!currentTiles.contains(it->first)) {
            drawableDemCoords.erase(it->first);
            drawableBarePixels.erase(it->first);
            boundDrapes.erase(it->first);
            boundGrids.erase(it->first);
            it = tilesWithDrawables.erase(it);
        } else {
            ++it;
        }
    }
    // Retain cached DEM textures that are related to the current tile set so they
    // can serve as ancestor fallbacks while exact tiles load (as maplibre-gl-js
    // retains terrain tiles in its source cache); drop unrelated ones
    for (auto it = demTextures.begin(); it != demTextures.end();) {
        if (relatedToMesh(it->first)) {
            it = std::next(it);
        } else {
#if MLN_RENDER_BACKEND_OPENGL
            freeDEMArrayLayer(it->first);
#endif
            it = demTextures.erase(it);
        }
    }
    // Cap the cache: ancestor/descendant relations accumulate while browsing
    // (zooming makes whole chains "related"), which previously grew past 2GB
    // of DEM textures and overflowed/OOMed. Evict least-recently-used entries
    // that were not used this frame until the cache is back under budget. A texture an
    // elevated layer bound in the previous frame's draw (getTerrainData) is in use as well: an
    // ancestor DEM that only symbols still sample has no loaded DEM tile to remake it from.
    const size_t capOverride = demTextureCapOverride.load();
    const size_t maxDEMTextures = capOverride ? capOverride : defaultMaxDEMTextures;
    if (demTextures.size() > maxDEMTextures) {
        std::vector<std::pair<uint64_t, UnwrappedTileID>> evictable;
        for (const auto& [id, entry] : demTextures) {
            if (entry.lastUsed != demUpdateCounter && entry.sampledAt + 1 < demUpdateCounter) {
                evictable.emplace_back(entry.lastUsed, id);
            }
        }
        std::sort(evictable.begin(), evictable.end());
        for (const auto& [lastUsed, id] : evictable) {
            if (demTextures.size() <= maxDEMTextures) {
                break;
            }
#if MLN_RENDER_BACKEND_OPENGL
            freeDEMArrayLayer(id);
#endif
            demTextures.erase(id);
        }
    }

    // Create terrain drawables for each mesh tile
    for (const auto& unwrapped : meshTiles) {
        const OverscaledTileID tileID(unwrapped.canonical.z, unwrapped.wrap, unwrapped.canonical);

        const auto bound = boundGrids.find(tileID);
        const size_t boundGrid = bound == boundGrids.end() ? 0 : bound->second;
        const size_t grid = meshGridFor(screenEdge(unwrapped, state), boundGrid);

        // A drape target remade at another size leaves the drawable sampling the old texture.
        if (const auto target = texturePool.getRenderTarget(unwrapped);
            target && tilesWithDrawables.contains(tileID) &&
            (boundDrapes[tileID] != target->getTexture().get() || boundGrid != grid)) {
            const auto ofTile = [&](gfx::Drawable& drawable) {
                return drawable.getTileID() && *drawable.getTileID() == tileID;
            };
            lg->removeDrawablesIf(ofTile);
            if (depthLg) {
                depthLg->removeDrawablesIf(ofTile);
                depthDirty = true;
            }
            tilesWithDrawables.erase(tileID);
        }

        // Skip if the tile already has a drawable bound to its own DEM, but mark that DEM used:
        // this early-out is a tier-2 tile's only path, so the LRU could otherwise evict the
        // texture from under the drawable still sampling it.
        if (const auto existing = tilesWithDrawables.find(tileID);
            existing != tilesWithDrawables.end() && existing->second.tier == 2) {
            if (auto cached = demTextures.find(unwrapped); cached != demTextures.end()) {
                cached->second.lastUsed = demUpdateCounter;
            }
            continue;
        }

        // Resolve the DEM texture: the tile's own decoded DEM if available,
        // otherwise the closest cached ancestor as a fallback so the terrain
        // mesh stays up while the tile loads (as maplibre-gl-js does),
        // otherwise the flat placeholder
        std::shared_ptr<gfx::Texture2D> demTexture;
        // {scale, x offset, y offset, DEM dim}: maps tile-local coords (0..EXTENT)
        // into the bound DEM tile's normalized space, matching getTerrainData so
        // the terrain mesh and the elevated layers sample identically. The DEM
        // dimension rides in .w for the shader's get_elevation() call.
        std::array<float, 4> demCoords{{1.0f / util::EXTENT, 0.0f, 0.0f, static_cast<float>(demDim)}};
        uint8_t demTier = 0;
        // DEM tile whose texture / array-layer this tile uses: its zoom decides whether an
        // existing drawable is rebound, and the GL instanced-depth block reads its array layer.
        const UnwrappedTileID* demTileUsed = nullptr;

        if (auto cached = demTextures.find(unwrapped); cached != demTextures.end()) {
            cached->second.lastUsed = demUpdateCounter;
            demTexture = cached->second.texture;
            demTier = 2;
            demTileUsed = &unwrapped;
        } else {
            // Fall back to the closest cached ancestor DEM
            const UnwrappedTileID* ancestorID = nullptr;
            DEMTextureEntry* ancestorEntry = nullptr;
            int bestZoom = -1;
            for (auto& [candidate, entry] : demTextures) {
                if (candidate != unwrapped && unwrapped.isChildOf(candidate) &&
                    std::cmp_greater(candidate.canonical.z, bestZoom)) {
                    bestZoom = candidate.canonical.z;
                    ancestorID = &candidate;
                    ancestorEntry = &entry;
                    demTexture = entry.texture;
                }
            }
            if (!demTexture) {
                // No DEM at all yet: render the mesh flat with the placeholder
                // DEM so the draped map still shows (a briefly flat area is
                // less jarring than a hole in the terrain)
                demTexture = getPlaceholderDEMTexture(context);
                if (!demTexture) {
                    continue;
                }
            } else {
                ancestorEntry->lastUsed = demUpdateCounter;
                demTier = 1;
                demTileUsed = ancestorID;
                const auto mapping = demTileMapping(unwrapped.canonical, ancestorID->canonical);
                demCoords = {{mapping[0], mapping[1], mapping[2], static_cast<float>(demDim)}};
            }
        }

        // If a drawable already exists for this tile, keep it until a better DEM can be
        // bound - a higher tier, or a deeper ancestor while the tile's own DEM is missing (a
        // z13 tile first built on a z6 ancestor renders flat until z12 replaces it) - then
        // replace it
        const terrain::DEMBinding binding{
            .tier = demTier,
            .demZoom = static_cast<int8_t>(demTileUsed ? static_cast<int>(demTileUsed->canonical.z) : -1)};
        if (const auto existing = tilesWithDrawables.find(tileID); existing != tilesWithDrawables.end()) {
            if (!terrain::shouldRebind(existing->second, binding)) {
                continue;
            }
            lg->removeDrawablesIf(
                [&](gfx::Drawable& drawable) { return drawable.getTileID() && *drawable.getTileID() == tileID; });
            if (depthLg) {
                depthLg->removeDrawablesIf(
                    [&](gfx::Drawable& drawable) { return drawable.getTileID() && *drawable.getTileID() == tileID; });
                depthDirty = true;
            }
            tilesWithDrawables.erase(existing);
        }
        drawableDemCoords[tileID] = demCoords;
        if (demTileUsed) {
            drawableBarePixels[tileID] = demTextures.at(*demTileUsed).barePixels;
        } else {
            drawableBarePixels.erase(tileID);
        }
#if MLN_RENDER_BACKEND_OPENGL
        {
            float layer = -1.0f;
            if (demTileUsed) {
                // Pack the DEM into the array for the instanced depth pass only once a mesh tile
                // binds it: packing every loaded DEM tile let the retained ancestors fill the 64
                // layers, and mesh tiles left without one drop out of the depth pass (no occlusion
                // over them). A texture is bound the frame it is made, while its DEM is loaded.
                if (!demArrayLayer.contains(*demTileUsed)) {
                    if (const auto data = frameDEMData.find(*demTileUsed); data != frameDEMData.end()) {
                        packDEMArrayLayer(context, *demTileUsed, *data->second);
                    }
                }
                if (const auto la = demArrayLayer.find(*demTileUsed); la != demArrayLayer.end()) {
                    layer = static_cast<float>(la->second);
                }
            }
            drawableDemLayer[tileID] = layer;
        }
#endif

        // Create terrain drawable for this tile
        const auto renderTarget = texturePool.getRenderTarget(unwrapped);
        if (!renderTarget) {
            continue;
        }
        auto drawable = createDrawableForTile(
            context, shaders, tileID, demTexture, renderTarget->getTexture(), /*depthPass=*/false, grid);
        if (drawable) {
            lg->addDrawable(std::move(drawable));
            tilesWithDrawables[tileID] = binding;
            boundDrapes[tileID] = renderTarget->getTexture().get();
            boundGrids[tileID] = grid;
#if !MLN_RENDER_BACKEND_OPENGL
            // Non-GL backends: one depth drawable per tile (no instancing path there).
            if (depthLg) {
                if (auto depthDrawable = createDrawableForTile(
                        context, shaders, tileID, demTexture, nullptr, /*depthPass=*/true)) {
                    depthLg->addDrawable(std::move(depthDrawable));
                    depthDirty = true;
                }
            }
#endif
        }
    }

    updateCurtainlessEdges(meshTiles);

    // Debug-only, off by default: gate the whole above-ground check (per-frame free-camera +
    // elevation sampling) on the flag so it costs nothing unless explicitly enabled.
    if (updateParameters && updateParameters->debugAboveGroundLog) {
        logAboveGroundMargin(state);
    }

#if MLN_RENDER_BACKEND_OPENGL
    // GL: collect the per-instance (tile, dem_coords, dem_layer) list for the whole mesh tile
    // set and rebuild the single instanced depth drawable only when that set changes (its
    // transforms refresh every frame in updateInstancedDepthUBO). Tiles without a packed DEM
    // array layer (-1) are skipped - they briefly miss depth occlusion, the same tolerance the
    // old ancestor/placeholder fallback had.
    {
        std::vector<DepthInstance> instances;
        instances.reserve(meshTiles.size());
        std::size_t sig = 0;
        for (const auto& unwrapped : meshTiles) {
            const OverscaledTileID tileID(unwrapped.canonical.z, unwrapped.wrap, unwrapped.canonical);
            const auto lc = drawableDemLayer.find(tileID);
            if (lc == drawableDemLayer.end() || lc->second < 0.0f || instances.size() >= maxDepthInstances) {
                continue;
            }
            const auto coords = getDrawableDemCoords(tileID);
            instances.push_back({tileID, coords, lc->second});
            util::hash_combine(sig, std::hash<OverscaledTileID>{}(tileID));
            util::hash_combine(sig, static_cast<int>(lc->second));
            util::hash_combine(sig, coords[3]);
        }
        depthInstances = std::move(instances);
        if (sig != depthInstanceSignature) {
            depthInstanceSignature = sig;
            rebuildInstancedDepthDrawable(context, shaders);
            depthDirty = true;
        }
    }
#endif
}

void RenderTerrain::logAboveGroundMargin(const TransformState& state) {
    // Log the camera eye's clearance over the *rendered* terrain surface each frame (throttled),
    // so the flight/interaction tests can report when the sea-level-anchored camera dips below
    // terrain - the FPV underground/white artifact (TERRAIN.md Phase 4). Groundwork for a future
    // terrain-anchored camera: a concrete, measurable "how far under, and where" signal.
    if (!demSource) {
        return;
    }
    const auto fco = state.getFreeCameraOptions();
    const auto loc = fco.getLocation(); // eye Lat/Lng + altitude in metres (engine's own conversion)
    if (!fco.position || !loc) {
        return;
    }
    const double now = util::MonotonicTimer::now().count();
    if (now - lastAboveGroundLog < kAboveGroundLogInterval) {
        return;
    }
    lastAboveGroundLog = now;

    // Sample the rendered (exaggerated) terrain height directly under the eye. The eye's
    // horizontal position is the free-camera mercator x/y (0..1); getElevation walks to the best
    // loaded DEM ancestor, so a deep sample zoom just picks the finest tile available there.
    const auto& p = *fco.position;
    constexpr int sampleZoom = 14;
    const double n = std::pow(2.0, sampleZoom);
    const double fx = p[0] * n;
    const double fy = p[1] * n;
    const auto tx = static_cast<int64_t>(std::floor(fx));
    const auto ty = static_cast<int64_t>(std::floor(fy));
    const UnwrappedTileID sampleTile(static_cast<uint8_t>(sampleZoom), tx, ty);
    const auto localX = static_cast<float>((fx - static_cast<double>(tx)) * util::EXTENT);
    const auto localY = static_cast<float>((fy - static_cast<double>(ty)) * util::EXTENT);

    const double groundM = getElevationWithExaggeration(sampleTile, localX, localY);
    const double marginM = loc->altitude - groundM;
    // Only log when the camera is near or below the terrain - the interesting case, and low
    // noise (normal viewing sits km above). A DEM miss reads as groundM==0 -> large positive
    // margin, so it also stays below this gate and is not mistaken for real clearance.
    if (marginM >= kAboveGroundAlertM) {
        return;
    }
    std::ostringstream os;
    os << std::fixed << std::setprecision(1) << "ABOVE-GROUND marginM=" << marginM << " camAltM=" << loc->altitude
       << " groundM=" << groundM << " under=" << (marginM < 0.0 ? 1 : 0) << std::setprecision(4)
       << " zoom=" << state.getZoom() << " pitch=" << state.getPitch() << " lng=" << loc->location.longitude()
       << " lat=" << loc->location.latitude();
    Log::Info(Event::Render, os.str());
}

bool RenderTerrain::normalizeTileCoordinates(UnwrappedTileID& tileID, float& x, float& y) {
    constexpr float extent = static_cast<float>(util::EXTENT);
    if (x >= 0.0f && x < extent && y >= 0.0f && y < extent) {
        return true;
    }

    const auto offsetX = static_cast<int64_t>(std::floor(x / extent));
    const auto offsetY = static_cast<int64_t>(std::floor(y / extent));

    const int64_t dim = int64_t{1} << tileID.canonical.z;
    const int64_t tileY = static_cast<int64_t>(tileID.canonical.y) + offsetY;
    if (tileY < 0 || tileY >= dim) {
        // Past a pole. The tile grid does not continue, so there is nothing to sample.
        return false;
    }

    // Rounding can leave the shifted coordinate exactly on the far edge, which belongs to
    // the next tile over; keep it inside the tile we just resolved.
    x = util::clamp(x - static_cast<float>(offsetX) * extent, 0.0f, std::nextafter(extent, 0.0f));
    y = util::clamp(y - static_cast<float>(offsetY) * extent, 0.0f, std::nextafter(extent, 0.0f));

    // x wraps around the world rather than ending: hand the constructor a global tile x and
    // let it derive the wrap.
    const int64_t globalX = static_cast<int64_t>(tileID.wrap) * dim + static_cast<int64_t>(tileID.canonical.x) +
                            offsetX;
    tileID = UnwrappedTileID(tileID.canonical.z, globalX, tileY);
    return true;
}

float RenderTerrain::getElevation(const UnwrappedTileID& tileID_, float x, float y) const {
    if (!demSource) {
        return 0.0f;
    }

    UnwrappedTileID tileID = tileID_;
    if (!normalizeTileCoordinates(tileID, x, y)) {
        return 0.0f;
    }

    // Deepest loaded DEM tile (with data) matching the requested tile or an ancestor of it
    const LoadedDEMTile* best = nullptr;
    const auto loaded = loadedDEMTiles(demSource);
    for (const auto& candidate : loaded) {
        if ((candidate.id == tileID || tileID.isChildOf(candidate.id)) &&
            (!best || candidate.id.canonical.z > best->id.canonical.z)) {
            best = &candidate;
        }
    }
    if (!best) {
        return 0.0f;
    }
    // Map the tile-local coordinate into the (possibly ancestor) DEM tile
    return sampleDEM(*best->data, demSubTileOffset(tileID.canonical, best->id.canonical), x, y, getPlane());
}

float RenderTerrain::getElevationWithExaggeration(const UnwrappedTileID& tileID, float x, float y) const {
    return getElevation(tileID, x, y) * getExaggeration();
}

int RenderTerrain::elevationSampleZoom() const {
    if (!demSource) {
        return -1;
    }

    // Sample as deep as the finest DEM tile loaded: getElevation walks up to the closest
    // covering ancestor, but never down, so sampling shallower than the DEM reads nothing.
    int sampleZoom = -1;
    const auto renderTiles = demSource->getRawRenderTiles();
    for (const auto& renderTile : *renderTiles) {
        if (renderTile.getTile().kind == Tile::Kind::RasterDEM) {
            sampleZoom = std::max(sampleZoom, static_cast<int>(renderTile.id.canonical.z));
        }
    }
    return sampleZoom;
}

double RenderTerrain::elevationAt(const LatLng& latLng, int sampleZoom) const {
    if (sampleZoom < 0) {
        return 0.0;
    }

    const double n = std::pow(2.0, sampleZoom);
    // The int-zoom overload of project() returns tile units directly (0..2^zoom); the
    // same-named double-scale overload returns pixels. Do not divide by the tile size.
    const auto point = Projection::project(latLng, sampleZoom);
    const double fx = point.x;
    const double fy = point.y;
    const auto tx = static_cast<int64_t>(std::floor(fx));
    const auto ty = static_cast<int64_t>(std::floor(fy));
    if (ty < 0 || static_cast<double>(ty) >= n) {
        return 0.0; // past a pole
    }

    const UnwrappedTileID sampleTile(static_cast<uint8_t>(sampleZoom), tx, ty);
    const auto localX = static_cast<float>((fx - static_cast<double>(tx)) * util::EXTENT);
    const auto localY = static_cast<float>((fy - static_cast<double>(ty)) * util::EXTENT);
    return getElevationWithExaggeration(sampleTile, localX, localY);
}

std::optional<std::function<float(const Point<float>&)>> RenderTerrain::elevationSampler(
    const UnwrappedTileID& tileID) const {
    if (!demSource || !isEnabled()) {
        return std::nullopt;
    }
    const LoadedDEMTile* best = nullptr;
    const auto loaded = loadedDEMTiles(demSource);
    for (const auto& candidate : loaded) {
        if ((candidate.id == tileID || tileID.isChildOf(candidate.id)) &&
            (!best || candidate.id.canonical.z > best->id.canonical.z)) {
            best = &candidate;
        }
    }
    if (!best) {
        // No DEM tile covers the whole tile, as for a tile shallower than the DEM cover when no
        // ancestor has loaded: read the deepest loaded tile under each point from the height copy
        // (one frame old here, and it owns its data)
        const auto index = elevationIndex;
        if (!index) {
            return std::nullopt;
        }
        return [index, tileID](const Point<float>& p) -> float {
            const double tiles = static_cast<double>(1u << tileID.canonical.z);
            const double worldX = static_cast<double>(tileID.canonical.x) + tileID.wrap * tiles + p.x / util::EXTENT;
            const double worldY = static_cast<double>(tileID.canonical.y) + p.y / util::EXTENT;
            const LatLng latLng = Projection::unproject(
                {worldX / tiles * util::tileSize_D, worldY / tiles * util::tileSize_D}, 1.0, LatLng::Unwrapped);
            return static_cast<float>(index->getElevation(latLng).value_or(0.0));
        };
    }
    const DEMData* demData = best->data;
    const auto off = demSubTileOffset(tileID.canonical, best->id.canonical);
    const float exaggeration = getExaggeration();
    const auto plane = getPlane();
    return [this, tileID, demData, off, exaggeration, plane](const Point<float>& p) -> float {
        // Line-label anchors and collision circles reach past the tile edge (the symbol buffer).
        // Inside the DEM tile, sample it; past it, find the neighbouring tile's height
        // (getElevation normalises the point into it) rather than clamp to this tile's edge.
        const float xInDem = (off.dx * util::EXTENT + p.x) / off.scale;
        const float yInDem = (off.dy * util::EXTENT + p.y) / off.scale;
        if (xInDem < 0.0f || xInDem >= util::EXTENT || yInDem < 0.0f || yInDem >= util::EXTENT) {
            return getElevationWithExaggeration(tileID, p.x, p.y);
        }
        return sampleDEM(*demData, off, p.x, p.y, plane) * exaggeration;
    };
}

std::optional<LatLng> RenderTerrain::pickLatLng(const TransformState& state, const ScreenCoordinate& pixel) const {
    if (!isEnabled()) {
        return std::nullopt;
    }
    // Sample the map side's height copy, kept current every frame (updateElevationIndex): one hash
    // lookup per zoom level for each of the march's samples, and the same answer the map's pick
    // (Map::latLngForPixelOnTerrain) gives for the same pixel
    const auto& index = elevationIndex;
    if (!index) {
        return std::nullopt;
    }
    return pickTerrainSurface(
        state,
        pixel,
        [&index](const LatLng& latLng) { return index->getElevation(latLng); },
        index->getMaxElevation(),
        index->getMinElevation());
}

bool RenderTerrain::ElevationGridCopy::isCopyOf(const DEMData* dem) const {
    return isFrom(dem) && borderRevision == dem->getBorderRevision();
}

bool RenderTerrain::ElevationGridCopy::isFrom(const DEMData* dem) const {
    return source.lock() == dem->getImagePtr();
}

bool RenderTerrain::updateElevationIndex() {
    if (!demSource || !isEnabled()) {
        elevationGrids.clear();
        const bool changed = elevationIndex != nullptr;
        elevationIndex.reset();
        return changed;
    }
    const auto loaded = loadedDEMTiles(demSource);
    const float exaggeration = getExaggeration();
    bool changed = !elevationIndex || elevationIndex->getExaggeration() != exaggeration ||
                   elevationIndex->getPlane() != getPlane() || loaded.size() != elevationGrids.size() ||
                   elevationIndex->getMeshTiles() != drawnMeshTiles;
    if (!changed) {
        for (const auto& tile : loaded) {
            const auto found = elevationGrids.find(tile.id);
            if (found == elevationGrids.end() || !found->second.isCopyOf(tile.data)) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        return false;
    }
    std::unordered_map<UnwrappedTileID, ElevationGridCopy> grids;
    std::vector<TerrainElevationIndex::Tile> tiles;
    tiles.reserve(loaded.size());
    for (const auto& tile : loaded) {
        ElevationGridCopy copy;
        const auto found = elevationGrids.find(tile.id);
        if (found != elevationGrids.end() && found->second.isCopyOf(tile.data)) {
            copy = found->second;
        } else {
            const bool onlyBorder = found != elevationGrids.end() && found->second.isFrom(tile.data);
            copy = {.source = tile.data->getImagePtr(),
                    .borderRevision = tile.data->getBorderRevision(),
                    .grid = onlyBorder
                                ? std::make_shared<const TerrainElevationIndex::Grid>(*found->second.grid, *tile.data)
                                : std::make_shared<const TerrainElevationIndex::Grid>(*tile.data)};
        }
        tiles.push_back({.id = tile.id, .grid = copy.grid});
        grids.emplace(tile.id, std::move(copy));
    }
    elevationGrids = std::move(grids);
    if (tiles.empty()) {
        // Terrain on with no DEM loaded yet: nothing to hand over, and nothing changed if the
        // map already has none
        const bool hadIndex = elevationIndex != nullptr;
        elevationIndex.reset();
        return hadIndex;
    }
    elevationIndex = std::make_shared<const TerrainElevationIndex>(
        std::move(tiles), exaggeration, getPlane(), drawnMeshTiles);
    return true;
}

std::optional<double> RenderTerrain::getElevationForLatLng(const LatLng& latLng, UnwrappedTileID* from) const {
    if (!demSource || !isEnabled()) {
        return std::nullopt;
    }
    // Deepest loaded DEM tile with data that contains the point
    const LoadedDEMTile* best = nullptr;
    double bestX = 0;
    double bestY = 0;
    const auto loaded = loadedDEMTiles(demSource);
    for (const auto& candidate : loaded) {
        const UnwrappedTileID& id = candidate.id;
        const auto z = static_cast<int32_t>(id.canonical.z);
        if (best && std::cmp_less_equal(z, best->id.canonical.z)) {
            continue;
        }
        // The integer-zoom overload projects into tile units (world size 2^z), not pixels.
        const Point<double> world = Projection::project(latLng, z);
        const double tilesAcross = std::pow(2.0, z);
        const double tx = world.x - (static_cast<double>(id.canonical.x) + static_cast<double>(id.wrap) * tilesAcross);
        const double ty = world.y - static_cast<double>(id.canonical.y);
        if (tx < 0.0 || tx >= 1.0 || ty < 0.0 || ty >= 1.0) {
            continue;
        }
        best = &candidate;
        bestX = tx * util::EXTENT;
        bestY = ty * util::EXTENT;
    }
    if (!best) {
        return std::nullopt;
    }
    if (from) {
        *from = best->id;
    }
    // Sample the tile just found; getElevation would search the DEM tiles for it again
    return static_cast<double>(sampleDEM(*best->data,
                                         {.scale = 1.0f, .dx = 0.0f, .dy = 0.0f},
                                         static_cast<float>(bestX),
                                         static_cast<float>(bestY),
                                         getPlane()) *
                               getExaggeration());
}

std::optional<RenderTerrain::SightGround> RenderTerrain::getSightGround(const TransformState& state) const {
    const int sampleZoom = elevationSampleZoom();
    const double pitch = state.getPitch();
    // Near grazing the line runs along the ground; Map::Impl does not anchor there either.
    if (sampleZoom < 0 || std::cos(pitch) < 0.1) {
        return std::nullopt;
    }
    const LatLng centre = state.getLatLng();
    const double centreAltitude = state.getCenterAltitude();
    const double metresPerPixel = Projection::getMetersPerPixelAtLatitude(centre.latitude(), state.getZoom());
    const double sight = state.getCameraToCenterDistance() * metresPerPixel;
    // Towards the camera, which sits opposite the bearing; y grows southwards.
    const double bearing = -state.getBearing();
    const double scale = state.getScale();
    const Point<double> projected = Projection::project(centre, scale);
    // The point of the line at `altitude`, which lies (altitude - centre)·tan(pitch) nearer the camera.
    const auto pointAt = [&](double altitude) {
        const double shift = (altitude - centreAltitude) * std::tan(pitch) / metresPerPixel;
        return Projection::unproject({projected.x - shift * std::sin(bearing), projected.y + shift * std::cos(bearing)},
                                     scale);
    };
    const auto above = [&](double altitude) {
        return altitude - elevationAt(pointAt(altitude), sampleZoom);
    };

    // From just under the camera down to as far beyond the centre as the camera is before it.
    const double top = centreAltitude + 0.95 * sight * std::cos(pitch);
    const double bottom = centreAltitude - 3.0 * sight * std::cos(pitch);
    if (above(top) <= 0.0) {
        return std::nullopt; // the camera is in the ground
    }
    // Steps of 1/64 of the height down to the centre; halving then finds the crossing.
    constexpr int stepsToCentre = 64;
    const double step = (top - centreAltitude) / stepsToCentre;
    double high = top;
    for (double low = top - step; low >= bottom; low -= step) {
        if (above(low) <= 0.0) {
            for (int i = 0; i < 24; ++i) {
                const double middle = 0.5 * (high + low);
                (above(middle) > 0.0 ? high : low) = middle;
            }
            const double elevation = 0.5 * (high + low);
            const LatLng point = pointAt(elevation);
            return SightGround{point.latitude(), point.longitude(), elevation};
        }
        high = low;
    }
    return std::nullopt;
}

std::optional<RenderTerrain::TerrainData> RenderTerrain::getTerrainData(const UnwrappedTileID& tileID) const {
    // Find the DEM texture matching the requested tile, or its closest available ancestor
    const UnwrappedTileID* demTileID = nullptr;
    const DEMTextureEntry* entry = nullptr;
    int bestZoom = -1;
    for (const auto& [candidate, candidateEntry] : demTextures) {
        if ((candidate == tileID || tileID.isChildOf(candidate)) && std::cmp_greater(candidate.canonical.z, bestZoom)) {
            bestZoom = candidate.canonical.z;
            demTileID = &candidate;
            entry = &candidateEntry;
        }
    }
    if (!entry || !entry->texture) {
        return std::nullopt;
    }
    // The layer is about to draw with this texture: keep it out of the next update()'s eviction
    entry->sampledAt = demUpdateCounter;

    // Map tile-local coordinates (0..EXTENT) of the requested tile into
    // normalized coordinates (0..1) of the (possibly ancestor) DEM tile
    const auto mapping = demTileMapping(tileID.canonical, demTileID->canonical);

    return TerrainData{
        .demTexture = entry->texture,
        .demCoords = {{mapping[0], mapping[1], mapping[2], getPlane().value_or(-1.0e9f)}},
        .demDim = static_cast<float>(entry->dim),
        .demZoom = demTileID->canonical.z,
    };
}

std::optional<RenderTerrain::TerrainData> RenderTerrain::getSymbolTerrainData(const UnwrappedTileID& tileID) const {
    auto now = getTerrainData(tileID);
    const float plane = getPlane().value_or(-1.0e9f);
    if (const auto kept = symbolDEMs.find(tileID); kept != symbolDEMs.end()) {
        auto& held = kept->second;
        const auto nowZoom = now ? std::optional<int>(now->demZoom) : std::nullopt;
        if (keepsSymbolDEM(held.data.demZoom, held.data.demCoords[3], nowZoom, plane)) {
            held.lastUsed = demUpdateCounter;
            return held.data;
        }
    }
    if (!now) {
        return std::nullopt;
    }
    symbolDEMs[tileID] = {.data = *now, .lastUsed = demUpdateCounter};
    if (symbolDEMs.size() > maxSymbolDEMs) {
        auto oldest = symbolDEMs.begin();
        for (auto it = symbolDEMs.begin(); it != symbolDEMs.end(); ++it) {
            if (it->second.lastUsed < oldest->second.lastUsed) {
                oldest = it;
            }
        }
        symbolDEMs.erase(oldest);
    }
    return now;
}

const std::shared_ptr<gfx::Texture2D>& RenderTerrain::getPlaceholderDEMTexture(gfx::Context& context) {
    // One texel that decodes to sea level in the source's encoding. An all-zero texel decodes
    // to -10000 m (Mapbox) or -32768 m (Terrarium): the ground of every tile still waiting
    // for its DEM, or outside the DEM's coverage, sank kilometres under the camera, past the
    // far plane, and the map there showed only its labels.
    if (!placeholderDEMTexture) {
        placeholderDEMTexture = context.createTexture2D();
        placeholderDEMTexture->setSamplerConfiguration({.filter = gfx::TextureFilterType::Nearest,
                                                        .wrapU = gfx::TextureWrapType::Clamp,
                                                        .wrapV = gfx::TextureWrapType::Clamp});
    }
    if (placeholderUnpack != demUnpackVector) {
        placeholderUnpack = demUnpackVector;
        const auto texel = terrain::seaLevelTexel(demUnpackVector);
        auto image = std::make_shared<PremultipliedImage>(Size{1, 1});
        image->data[0] = texel[0];
        image->data[1] = texel[1];
        image->data[2] = texel[2];
        image->data[3] = 255;
        placeholderDEMTexture->setImage(image);
    }
    return placeholderDEMTexture;
}

void RenderTerrain::renderDepth(RenderOrchestrator& orchestrator,
                                const RenderTree& renderTree,
                                PaintParameters& parameters) {
    if (!depthLayerGroup || depthLayerGroup->empty()) {
        return;
    }
    prepareDepthTarget(parameters);
    if (!depthRenderTarget) {
        return;
    }
    // The packed-depth output is a function of the camera projection and the terrain mesh set
    // only. When neither changed since the last depth render, the existing depth texture is
    // still correct - skip the whole pass. This is what makes a static scene cheap; the depth
    // is redrawn only on camera movement or a mesh/tile change. (From 604f293; without this
    // gate the pass ran every frame, which is the state that flickered.)
    const mat4& proj = parameters.transformParams.projMatrix;
    const bool cameraMoved = !lastDepthProjMatrix || *lastDepthProjMatrix != proj;
    if (!depthDirty && !cameraMoved) {
        return;
    }

#if MLN_RENDER_BACKEND_OPENGL
    // Instanced depth pass: refresh the per-instance UBO array (camera-dependent transforms)
    // and bind the packed DEM array to the unit the shader's u_dem_array sampler expects. The
    // instanced drawable carries no gfx textures, so nothing else touches this unit during the
    // depth render. (Bind integration is the main on-device shakeout item - Texture2DArray is
    // GL-only and outside the gfx texture abstraction.)
    updateInstancedDepthUBO(parameters);
    // The DEM array is bound by the instanced drawable itself (DrawableGL::setArrayTexture ->
    // bindTextures), so no manual bind here.
#endif
    const auto waitedBefore = parameters.context.getDrawsWaitedOnCompile();
    depthRenderTarget->render(orchestrator, renderTree, parameters);
    parameters.context.renderingStats().numDepthPasses++;
    parameters.context.renderingStats().numTerrainVertices += depthVertices();
    lastDepthProjMatrix = proj;
    // a tile skipped while its shader compiled is drawn on the next frame
    depthDirty = parameters.context.getDrawsWaitedOnCompile() != waitedBefore;
}

void RenderTerrain::prepareDepthTarget(PaintParameters& parameters) {
    // Called at the start of the render (before the upload phase) as well as from
    // renderDepth, so the depth target already exists when the symbol tweaker binds
    // getDepthTexture() for this frame. Creating it lazily in renderDepth alone left
    // the symbols bound to the far-plane placeholder for that frame - permanently so
    // in single-frame renders like the render tests, where terrain occlusion then
    // never engaged.
    const Size size = parameters.backend.getDefaultRenderable().getSize();
    if (size.isEmpty()) {
        // Early frames can run before the surface has a real size; a degenerate
        // render target here would hand the symbol tweaker a broken texture
        return;
    }
    bool fresh = false;
    if (!depthRenderTarget || !depthRenderTarget->getTexture() || depthRenderTarget->getTexture()->getSize() != size) {
        depthRenderTarget = parameters.context.createRenderTarget(
            size, gfx::TextureChannelDataType::UnsignedByte, /*stencil=*/false);
        depthLayerGroupAttached = nullptr;
        if (!depthRenderTarget) {
            return;
        }
        fresh = true;
        // Far plane everywhere the terrain does not cover
        depthRenderTarget->setClearColor(Color::white());
        // The packed digits must not be filtered: blending neighbouring texels'
        // channels decodes to garbage (offscreen textures default to Linear)
        depthRenderTarget->getTexture()->setSamplerConfiguration({.filter = gfx::TextureFilterType::Nearest,
                                                                  .wrapU = gfx::TextureWrapType::Clamp,
                                                                  .wrapV = gfx::TextureWrapType::Clamp});
    }
    // Attach the depth layer group once per target; it may not have existed yet when the
    // target was first created on an early frame. Attaching on every call marked the pass
    // dirty on every frame, so the skip in renderDepth never fired.
    if (depthLayerGroup && (fresh || depthLayerGroupAttached != depthLayerGroup.get())) {
        depthRenderTarget->addLayerGroup(depthLayerGroup, /*replace=*/true);
        depthLayerGroupAttached = depthLayerGroup.get();
        depthDirty = true; // fresh target must be drawn
    }
}

const std::shared_ptr<gfx::Texture2D>& RenderTerrain::getDepthTexture(gfx::Context& context) {
    if (depthRenderTarget && depthRenderTarget->getTexture()) {
        return depthRenderTarget->getTexture();
    }
    if (!placeholderDepthTexture) {
        // Far-plane packed depth: symbols compare as visible until the pass runs
        auto image = std::make_shared<PremultipliedImage>(Size{1, 1});
        std::memset(image->data.get(), 0xFF, image->bytes());
        placeholderDepthTexture = context.createTexture2D();
        placeholderDepthTexture->setImage(image);
        placeholderDepthTexture->setSamplerConfiguration({.filter = gfx::TextureFilterType::Nearest,
                                                          .wrapU = gfx::TextureWrapType::Clamp,
                                                          .wrapV = gfx::TextureWrapType::Clamp});
    }
    return placeholderDepthTexture;
}

gfx::Texture2D* RenderTerrain::getDrawnDepthTexture(gfx::Context& context, const Size& size) {
    // renderDepth draws the depth target before the main pass whenever the terrain has depth drawables
    if (!depthLayerGroup || depthLayerGroup->empty()) {
        return nullptr;
    }
    const auto& texture = getDepthTexture(context);
    return texture && texture->getSize() == size ? texture.get() : nullptr;
}

float RenderTerrain::getExaggeration() const {
    return impl->exaggeration;
}

const std::string& RenderTerrain::getSourceID() const {
    return impl->sourceID;
}

bool RenderTerrain::isEnabled() const {
    return !impl->sourceID.empty();
}

const RenderTerrain::TerrainMesh& RenderTerrain::getMesh(gfx::Context& context) {
    if (!mesh) {
        generateMesh(context);
    }
    return *mesh;
}

const RenderTerrain::TerrainMesh& RenderTerrain::getMesh(gfx::Context& context, const size_t gridSize) {
    if (gridSize == MESH_SIZE) {
        return getMesh(context);
    }
    auto found = coarserMeshes.find(gridSize);
    if (found == coarserMeshes.end()) {
        found = coarserMeshes.emplace(gridSize, buildMesh(gridSize, meshSkirtLength)).first;
    }
    return found->second;
}

size_t RenderTerrain::meshGridFor(const double edge, const size_t current) {
    const auto pick = [edge](double margin) -> size_t {
        if (edge >= 128.0 * margin) return MESH_SIZE;
        if (edge >= 64.0 * margin) return MESH_SIZE / 2;
        return DEPTH_MESH_SIZE;
    };
    const size_t plain = pick(1.0);
    if (current == 0 || plain == current) {
        return plain;
    }
    // past a step by a fifth before it moves, so a tile standing on one does not flip each frame
    return plain > current ? std::max(current, pick(1.2)) : std::min(current, pick(1.0 / 1.2));
}

int64_t RenderTerrain::surfaceVertices() const {
    if (!layerGroup) {
        return 0;
    }
    std::vector<size_t> grids;
    grids.reserve(tilesWithDrawables.size());
    for (const auto& [tileID, drawn] : tilesWithDrawables) {
        const auto bound = boundGrids.find(tileID);
        grids.push_back(bound == boundGrids.end() ? MESH_SIZE : bound->second);
    }
    return verticesOfGrids(grids);
}

int64_t RenderTerrain::verticesOfGrids(const std::vector<size_t>& grids) const {
    int64_t vertices = 0;
    for (const size_t grid : grids) {
        if (grid == MESH_SIZE) {
            vertices += mesh ? static_cast<int64_t>(mesh->vertexCount) : 0;
        } else if (const auto coarser = coarserMeshes.find(grid); coarser != coarserMeshes.end()) {
            vertices += static_cast<int64_t>(coarser->second.vertexCount);
        }
    }
    return vertices;
}

int64_t RenderTerrain::depthVertices() const {
    if (!layerGroup || !depthMesh) {
        return 0;
    }
    return static_cast<int64_t>(layerGroup->getDrawableCount()) * static_cast<int64_t>(depthMesh->vertexCount);
}

const RenderTerrain::TerrainMesh& RenderTerrain::getDepthMesh(gfx::Context& /*context*/) {
    if (!depthMesh) {
        depthMesh = buildMesh(DEPTH_MESH_SIZE, meshSkirtLength);
    }
    return *depthMesh;
}

void RenderTerrain::generateMesh(gfx::Context& /*context*/) {
    mesh = buildMesh(MESH_SIZE, meshSkirtLength);
}

RenderTerrain::TerrainMesh RenderTerrain::buildMesh(const size_t gridSize, const TerrainSkirtLength skirts) {
    // A regular grid mesh (reused for every tile, displaced by the DEM in the
    // vertex shader) plus a skirt: each tile edge is duplicated into a curtain
    // that the shader drops by u_ele_delta, hiding the cracks between neighbouring
    // tiles at different zoom levels. Ported from maplibre-gl-js Terrain
    // getTerrainMesh()/_buildSkirts(). TerrainSkirtLength::None builds the bare grid.
    const size_t vps = gridSize + 1; // vertices per side
    const float step = static_cast<float>(util::EXTENT) / static_cast<float>(gridSize);

    std::vector<int16_t> vertices;
    std::vector<uint16_t> indices;

    // Each vertex is 4 shorts: x, y, skirt flag (0 = surface, 1 = skirt),
    // unused. uv is derived from x,y in the shader, so the 3rd/4th shorts are free
    // to carry the skirt flag (the native analog of gl-js Pos3d.z).
    const auto addVert = [&](float x, float y, int16_t skirt) {
        vertices.push_back(static_cast<int16_t>(x));
        vertices.push_back(static_cast<int16_t>(y));
        vertices.push_back(skirt);
        vertices.push_back(0);
    };

    // Surface grid
    for (size_t y = 0; y < vps; ++y) {
        for (size_t x = 0; x < vps; ++x) {
            addVert(x * step, y * step, 0);
        }
    }
    for (size_t y = 0; y < gridSize; ++y) {
        for (size_t x = 0; x < gridSize; ++x) {
            const uint16_t topLeft = static_cast<uint16_t>(y * vps + x);
            const uint16_t topRight = static_cast<uint16_t>(topLeft + 1);
            const uint16_t bottomLeft = static_cast<uint16_t>((y + 1) * vps + x);
            const uint16_t bottomRight = static_cast<uint16_t>(bottomLeft + 1);
            indices.push_back(topLeft);
            indices.push_back(bottomLeft);
            indices.push_back(topRight);
            indices.push_back(topRight);
            indices.push_back(bottomLeft);
            indices.push_back(bottomRight);
        }
    }

    // Skirts are baked into the shared mesh; TerrainSkirtLength::None leaves the bare grid.
    if (skirts != TerrainSkirtLength::None) {
        // Top/bottom skirt rows (reference the grid's top/bottom edge rows)
        const auto extent = static_cast<float>(util::EXTENT);
        const uint16_t offsetTop = static_cast<uint16_t>(vertices.size() / 4);
        const uint16_t offsetTopEdge = 0;
        const uint16_t offsetBottom = static_cast<uint16_t>(offsetTop + vps);
        const uint16_t offsetBottomEdge = static_cast<uint16_t>(vps * gridSize);
        for (size_t x = 0; x < vps; ++x) {
            addVert(x * step, 0.0f, 1);
        }
        for (size_t x = 0; x < vps; ++x) {
            addVert(x * step, extent, 1);
        }
        for (size_t x = 0; x < gridSize; ++x) {
            indices.insert(indices.end(),
                           {static_cast<uint16_t>(offsetBottomEdge + x),
                            static_cast<uint16_t>(offsetBottom + x),
                            static_cast<uint16_t>(offsetBottom + x + 1),
                            static_cast<uint16_t>(offsetBottomEdge + x),
                            static_cast<uint16_t>(offsetBottom + x + 1),
                            static_cast<uint16_t>(offsetBottomEdge + x + 1),
                            static_cast<uint16_t>(offsetTopEdge + x),
                            static_cast<uint16_t>(offsetTop + x + 1),
                            static_cast<uint16_t>(offsetTop + x),
                            static_cast<uint16_t>(offsetTopEdge + x),
                            static_cast<uint16_t>(offsetTopEdge + x + 1),
                            static_cast<uint16_t>(offsetTop + x + 1)});
        }

        // Left/right skirt frames (self-contained strips of paired surface/skirt verts)
        const uint16_t offsetLeft = static_cast<uint16_t>(vertices.size() / 4);
        const uint16_t offsetRight = static_cast<uint16_t>(offsetLeft + vps * 2);
        for (int edge = 0; edge <= 1; ++edge) {
            for (size_t y = 0; y < vps; ++y) {
                for (int16_t z = 0; z <= 1; ++z) {
                    addVert(static_cast<float>(edge) * extent, y * step, z);
                }
            }
        }
        for (size_t y = 0; y < gridSize * 2; y += 2) {
            indices.insert(indices.end(),
                           {static_cast<uint16_t>(offsetLeft + y),
                            static_cast<uint16_t>(offsetLeft + y + 1),
                            static_cast<uint16_t>(offsetLeft + y + 3),
                            static_cast<uint16_t>(offsetLeft + y),
                            static_cast<uint16_t>(offsetLeft + y + 3),
                            static_cast<uint16_t>(offsetLeft + y + 2),
                            static_cast<uint16_t>(offsetRight + y),
                            static_cast<uint16_t>(offsetRight + y + 3),
                            static_cast<uint16_t>(offsetRight + y + 1),
                            static_cast<uint16_t>(offsetRight + y),
                            static_cast<uint16_t>(offsetRight + y + 2),
                            static_cast<uint16_t>(offsetRight + y + 3)});
        }
    }

    auto built = TerrainMesh{.vertexBuffer = nullptr, // created when building the drawable
                             .indexBuffer = nullptr,  // created when building the drawable
                             .vertexCount = vertices.size() / 4,
                             .indexCount = indices.size(),
                             .vertices = std::move(vertices),
                             .indices = std::make_shared<gfx::IndexVectorBase>(std::move(indices))};
    // The topology never changes. Drop its CPU copy after the first GPU upload.
    // The uploaded buffer belongs to that renderer's context: this mesh must be dropped
    // with the context, not reused after context replacement. RenderOrchestrator owns
    // RenderTerrain within Renderer::Impl; context replacement recreates the renderer.
    built.indices->release();
    return built;
}

std::shared_ptr<gfx::Texture2D> RenderTerrain::createDEMTexture(gfx::Context& context, const DEMData& demData) {
    // Get the DEM image data
    const auto& imagePtr = demData.getImagePtr();
    if (!imagePtr || imagePtr->size.isEmpty()) {
        Log::Warning(Event::Render, "DEM data has no image");
        return nullptr;
    }

    // Create a new texture
    auto texture = context.createTexture2D();
    if (!texture) {
        Log::Error(Event::Render, "Failed to create DEM texture");
        return nullptr;
    }

    // Set the image data
    texture->setImage(imagePtr);

    // Nearest filtering: the packed Terrain-RGB/Terrarium DEM cannot be hardware
    // interpolated (blending the encoded bytes does not blend the decoded
    // elevations), so shaders decode each texel and interpolate in meters via
    // get_elevation(). This matches maplibre-gl-js, which binds the DEM NEAREST.
    texture->setSamplerConfiguration({.filter = gfx::TextureFilterType::Nearest,
                                      .wrapU = gfx::TextureWrapType::Clamp,
                                      .wrapV = gfx::TextureWrapType::Clamp});

    return texture;
}

std::unique_ptr<gfx::Drawable> RenderTerrain::createDrawableForTile(gfx::Context& context,
                                                                    gfx::ShaderRegistry& shaders,
                                                                    const OverscaledTileID& tileID,
                                                                    std::shared_ptr<gfx::Texture2D> demTexture,
                                                                    std::shared_ptr<gfx::Texture2D> mapTexture,
                                                                    bool depthPass,
                                                                    size_t gridSize) {
    // Ensure mesh is generated
    const auto& terrainMesh = depthPass ? getDepthMesh(context) : getMesh(context, gridSize);

    if (terrainMesh.vertices.empty() || terrainMesh.indexCount == 0) {
        Log::Error(Event::Render, "Terrain mesh is empty, cannot create drawable");
        return nullptr;
    }

    // Get terrain shader
    auto terrainShader = context.getGenericShader(shaders, depthPass ? "TerrainDepthShader" : "TerrainShader");
    if (!terrainShader) {
        // The depth shader is not registered on all backends yet; symbols
        // then sample the far-plane placeholder and stay visible
        if (!depthPass) {
            Log::Error(Event::Render, "Terrain shader not found");
        }
        return nullptr;
    }

    // Create drawable builder
    auto builder = context.createDrawableBuilder(depthPass ? "terrain-depth-tile" : "terrain-tile");
    if (!builder) {
        Log::Error(Event::Render, "Failed to create drawable builder for terrain tile");
        return nullptr;
    }

    // The drape pass uses the Translucent render pass because it renders in
    // forward order (high index = front), unlike Opaque which renders reversed.
    builder->setShader(terrainShader);
    builder->setRenderPass(RenderPass::Translucent);
    // Only the upper side of the surface: from inside a mountain the camera sees through it.
    builder->setCullFaceMode(gfx::CullFaceMode::backCCW());
    if (depthPass) {
        // The depth pass renders packed depth with real depth testing so the
        // nearest surface wins, into the terrain depth target (renderDepth)
        builder->setDepthType(gfx::DepthMaskType::ReadWrite);
        builder->setColorMode(gfx::ColorMode::unblended());
        builder->setEnableDepth(true);
        builder->setIs3D(true);
    } else {
        // The terrain surface is 3D geometry, so it tests and writes depth: nearer
        // terrain occludes farther terrain, and - crucially - occludes the skirt
        // curtains hanging below each tile edge, so the skirts only show through
        // the cracks they exist to fill rather than drawing over the surface.
        //
        // Symbols (and other layers that occlude against terrain via the depth
        // texture) must not main-depth-test against this surface, or they would be
        // culled by the terrain they sit on - the symbol tweaker disables their
        // depth test while terrain is enabled.
        // Match maplibre-gl-js / Mapbox: the terrain surface is opaque 3D geometry
        // drawn with a depth test+write (LEQUAL, ReadWrite), not the earlier
        // depth-off / "2D for now" hack. On tiled GPUs (this device is PowerVR) opaque
        // depth-tested geometry is eligible for hidden-surface removal, so occluded
        // fragments skip the drape sample instead of always running it.
        builder->setDepthType(gfx::DepthMaskType::ReadWrite);
        builder->setColorMode(gfx::ColorMode::unblended());
        builder->setEnableDepth(true);
        builder->setIs3D(true);
    }

    // Set vertex data - copy vertices to raw buffer
    std::vector<uint8_t> vertexData(terrainMesh.vertices.size() * sizeof(int16_t));
    std::memcpy(vertexData.data(), terrainMesh.vertices.data(), vertexData.size());
    builder->setRawVertices(std::move(vertexData), terrainMesh.vertexCount, gfx::AttributeDataType::Short4);

    // Set index data and segments
    // Create a single segment covering the entire terrain mesh
    SegmentVector segments;
    segments.emplace_back(0,                       // vertex offset
                          0,                       // index offset
                          terrainMesh.vertexCount, // vertex count
                          terrainMesh.indexCount); // index count

    builder->setSegments(gfx::Triangles(), terrainMesh.indices, segments.data(), segments.size());

    // Set the DEM texture
    if (demTexture) {
        builder->setTexture(demTexture, 0); // Texture index 0 for DEM
    }

    // The depth pass samples only the DEM and writes packed depth, so it has no
    // map texture by design; only the draped pass binds the drape render target
    if (!depthPass) {
        if (mapTexture) {
            builder->setTexture(mapTexture, 1); // Texture index 1 for map
        } else {
            Log::Warning(Event::Render, "No drape texture for terrain tile " + util::toString(tileID));
        }
    }

    // Flush to create the drawable
    builder->flush(context);

    // Get the drawable
    auto drawables = builder->clearDrawables();
    if (drawables.empty()) {
        Log::Error(Event::Render, "Failed to create terrain drawable for tile");
        return nullptr;
    }

    // Set tile ID on the drawable
    auto& drawable = drawables[0];
    drawable->setTileID(tileID);

    return std::move(drawable);
}

void RenderTerrain::activateLayerGroup(bool activate, UniqueChangeRequestVec& changes) {
    if (layerGroup) {
        if (activate) {
            changes.emplace_back(std::make_unique<AddLayerGroupRequest>(layerGroup));
        } else {
            changes.emplace_back(std::make_unique<RemoveLayerGroupRequest>(layerGroup));
        }
    }
}

void RenderTerrain::deactivate(UniqueChangeRequestVec& changes) {
    // depthLayerGroup / depthRenderTarget are owned by this RenderTerrain and
    // released with it; only the mesh layerGroup is registered separately with
    // the orchestrator, so that is all we need to unregister here.
    activateLayerGroup(false, changes);
}

#if MLN_RENDER_BACKEND_OPENGL
void RenderTerrain::packDEMArrayLayer(gfx::Context& context, const UnwrappedTileID& id, const DEMData& demData) {
    const auto& imagePtr = demData.getImagePtr();
    if (!imagePtr || imagePtr->size.isEmpty()) {
        return;
    }
    if (!demTextureArray) {
        demTextureArray = std::make_unique<gl::Texture2DArray>(static_cast<gl::Context&>(context));
    }
    // All DEM tiles from one source share a size, so this allocates once and no-ops after.
    demTextureArray->allocate(imagePtr->size, maxDEMArrayLayers);
    if (!demTextureArray->valid()) {
        return;
    }

    uint32_t layer = 0;
    if (const auto it = demArrayLayer.find(id); it != demArrayLayer.end()) {
        layer = it->second; // re-upload into the tile's existing slot
    } else if (!demArrayFreeLayers.empty()) {
        layer = demArrayFreeLayers.back();
        demArrayFreeLayers.pop_back();
        demArrayLayer[id] = layer;
    } else if (demArrayNextLayer < maxDEMArrayLayers) {
        layer = demArrayNextLayer++;
        demArrayLayer[id] = layer;
    } else {
        return; // array full - tile keeps its per-tile texture, just not instanced
    }
    demTextureArray->uploadLayer(layer, imagePtr->data.get());
}

void RenderTerrain::freeDEMArrayLayer(const UnwrappedTileID& id) {
    if (const auto it = demArrayLayer.find(id); it != demArrayLayer.end()) {
        demArrayFreeLayers.push_back(it->second);
        demArrayLayer.erase(it);
    }
}

// Build the single instanced depth drawable covering the current depthInstances: the shared
// depth mesh drawn N times, with a_instance = [0..N-1] selecting each tile's slot in the
// TerrainDepthInstanceUBO array (filled per frame in updateInstancedDepthUBO). No tile id is
// set, so the terrain tweaker skips it; no gfx textures, since the DEM array is bound manually
// in renderDepth. Called only when the tile set changes.
void RenderTerrain::rebuildInstancedDepthDrawable(gfx::Context& context, gfx::ShaderRegistry& shaders) {
    auto* depthLg = static_cast<LayerGroup*>(depthLayerGroup.get());
    if (!depthLg) {
        return;
    }
    depthLg->clearDrawables();
    const std::size_t n = depthInstances.size();
    if (n == 0 || !demTextureArray || !demTextureArray->valid()) {
        return;
    }

    const auto& depthMeshRef = getDepthMesh(context);
    if (depthMeshRef.vertices.empty() || depthMeshRef.indexCount == 0) {
        return;
    }
    auto shader = context.getGenericShader(shaders, "TerrainDepthShader");
    if (!shader) {
        return;
    }
    auto builder = context.createDrawableBuilder("terrain-depth-instanced");
    if (!builder) {
        return;
    }
    builder->setShader(shader);
    builder->setRenderPass(RenderPass::Translucent);
    builder->setDepthType(gfx::DepthMaskType::ReadWrite);
    builder->setColorMode(gfx::ColorMode::unblended());
    builder->setEnableDepth(true);
    builder->setIs3D(true);

    std::vector<uint8_t> vtx(depthMeshRef.vertices.size() * sizeof(int16_t));
    std::memcpy(vtx.data(), depthMeshRef.vertices.data(), vtx.size());
    builder->setRawVertices(std::move(vtx), depthMeshRef.vertexCount, gfx::AttributeDataType::Short4);

    SegmentVector segs;
    segs.emplace_back(0, 0, depthMeshRef.vertexCount, depthMeshRef.indexCount);
    builder->setSegments(gfx::Triangles(), depthMeshRef.indices, segs.data(), segs.size());

    // Per-instance index attribute (divisor 1). Its element count is the instance count the
    // GL backend draws (drawInstanced uses instanceAttrs->getMinCount()).
    auto instAttrs = context.createVertexAttributeArray();
    if (const auto& a = instAttrs->set(shaders::idTerrainInstanceVertexAttribute)) {
        for (std::size_t i = 0; i < n; ++i) {
            a->set(i, static_cast<float>(i));
        }
    }
    builder->setInstanceAttributes(std::move(instAttrs));

    builder->flush(context);
    auto drawables = builder->clearDrawables();
    if (!drawables.empty()) {
        // Bind the packed DEM array as u_dem_array (slot idTerrainDEMArrayTexture); DrawableGL
        // binds it in bindTextures() with the program active, using the shader sampler location.
        static_cast<gl::DrawableGL&>(*drawables[0])
            .setArrayTexture(demTextureArray.get(), shaders::idTerrainDEMArrayTexture);
        depthLg->addDrawable(std::move(drawables[0]));
    }
}

// Refresh the per-instance UBO array every frame (the transform depends on the camera) and
// bind it + the shared props UBO directly on the instanced drawable, so the terrain tweaker's
// layer-level TerrainDrawableUBO consolidation does not clobber it. Bound at idTerrainDrawableUBO
// as the array the shader indexes by a_instance.
void RenderTerrain::updateInstancedDepthUBO(PaintParameters& parameters) {
    auto* depthLg = static_cast<LayerGroup*>(depthLayerGroup.get());
    const std::size_t n = depthInstances.size();

    if (!depthLg || n == 0) {
        return;
    }
    auto& context = parameters.context;

    // The shader declares the block as a fixed array u_inst[TERRAIN_MAX_INSTANCES]
    // (== maxDepthInstances), so GLES requires the bound buffer/range to be at least
    // that full static size (sizeof(UBO) * maxDepthInstances). Allocate the whole block
    // and fill only the first n entries; the rest stay zero-initialized. Sizing the
    // buffer to n instead triggers "Bound buffer is too small" and the draw is dropped.
    std::vector<shaders::TerrainDepthInstanceUBO> arr(maxDepthInstances);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& inst = depthInstances[i];
        mat4 m = parameters.matrixForTile(inst.tileID.toUnwrapped());
#if !MLN_RENDER_BACKEND_OPENGL
        matrix::remapClipZToUnitRange(m);
#endif
        arr[i].matrix = util::cast<float>(m);
        arr[i].dem_coords = inst.demCoords;
        arr[i].dem_layer = inst.demLayer;
        arr[i].pad1 = arr[i].pad2 = arr[i].pad3 = 0.0f;
    }
    const std::size_t bytes = sizeof(shaders::TerrainDepthInstanceUBO) * maxDepthInstances;
    if (!depthInstanceUBO || depthInstanceUBO->getSize() < bytes) {
        depthInstanceUBO = context.createUniformBuffer(arr.data(), bytes, false, true);
    } else {
        depthInstanceUBO->update(arr.data(), bytes);
    }

    // Shared evaluated props (unpack / exaggeration / skirt offset), same as the tweaker.
    const auto zoom = std::max(parameters.state.getZoom(), 0.0);
    const float elevationOffset = static_cast<float>(util::M2PI * util::EARTH_RADIUS_M / std::pow(2.0, zoom) / 5.0);
    const Color& wall = parameters.drapeBackground;
    const shaders::TerrainEvaluatedPropsUBO propsUBO = {.unpack = getDEMUnpackVector(),
                                                        .exaggeration = getExaggeration(),
                                                        .elevation_offset = elevationOffset,
                                                        .no_ground = getPlane().value_or(-1.0e9f),
                                                        .cut_ndc_x = 0.0f,
                                                        .fog_color = {0.0f, 0.0f, 0.0f, 0.0f},
                                                        .fog_start = 0.0f,
                                                        .fog_end = 0.0f,
                                                        .cut_depth = 0.0f,
                                                        .cut_ndc_y = 0.0f,
                                                        .wall_color = {wall.r, wall.g, wall.b, wall.a},
                                                        .past_model_color = {0.0f, 0.0f, 0.0f, 0.0f}};

    depthLg->visitDrawables([&](gfx::Drawable& drawable) {
        auto& u = drawable.mutableUniformBuffers();
        u.set(shaders::idTerrainDrawableUBO, depthInstanceUBO);
        u.createOrUpdate(shaders::idTerrainEvaluatedPropsUBO, &propsUBO, context);
    });
}
#endif

} // namespace mln
