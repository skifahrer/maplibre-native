#pragma once

#include <mln/actor/scheduler.hpp>
#include <mln/map/mode.hpp>
#include <mln/map/rendered_feature_properties.hpp>
#include <mln/map/transform_state.hpp>
#include <mln/util/feature.hpp>
#include <mln/tile/tile_id.hpp>
#include <mln/util/geo.hpp>

#include <array>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

#include <mapbox/std/weak.hpp>

namespace mln {

class FileSource;
class AnnotationManager;
class ImageManager;
class GlyphManager;
class LayoutResourceManager;

namespace gfx {
class DynamicTextureAtlas;
using DynamicTextureAtlasPtr = std::shared_ptr<gfx::DynamicTextureAtlas>;
} // namespace gfx

namespace util {
class TileElevationProvider;
class TileCoverCache;
} // namespace util

class TileParameters {
public:
    const float pixelRatio;
    const MapDebugOptions debugOptions;
    const TransformState& transformState;
    std::shared_ptr<FileSource> fileSource;
    const MapMode mode;
    mapbox::base::WeakPtr<AnnotationManager> annotationManager;
    std::shared_ptr<ImageManager> imageManager;
    std::shared_ptr<GlyphManager> glyphManager;
    const uint8_t prefetchZoomDelta;
    TaggedScheduler threadPool;
    double tileLodMinRadius = 3;
    double tileLodScale = 1;
    double tileLodPitchThreshold = (60.0 / 180.0) * std::numbers::pi;
    double tileLodZoomShift = 0;
    TileLodMode tileLodMode = TileLodMode::Default;
    gfx::DynamicTextureAtlasPtr dynamicTextureAtlas;
    std::shared_ptr<const GlobalStateMap> globalState = nullptr;
    /// Terrain elevation for the tile cover; null when there is no terrain, which
    /// leaves the cover flat. See util::TileElevationProvider.
    const util::TileElevationProvider* elevationProvider = nullptr;
    /// Where the distance-based level of detail measures from (normalized web-mercator), in place
    /// of the map centre; see util::TileCoverParameters::tileLodOrigin.
    std::optional<std::array<double, 2>> tileLodOrigin = std::nullopt;
    /// Over terrain, where the camera was a while ago; see util::TileCoverParameters::heldEye.
    std::optional<std::array<double, 3>> heldEye = std::nullopt;

    /// This frame's covers, shared across sources; null computes each source's own.
    util::TileCoverCache* coverCache = nullptr;
    bool isUpdateSynchronous = false;
    bool captureRenderedFeatures = false;
    /// Keep ancestors of the ideal cover, up to this many zoom levels, that are already loaded
    /// (in use or in the cache), never rendered and never requested. Used for the 3D-terrain DEM
    /// source so layers drawn from shallower tiles (overzoomed low-maxzoom sources, far-field
    /// distance LOD) can bind a DEM tile that covers them whole; where none has loaded,
    /// RenderTerrain::elevationSampler reads the deeper tiles point by point.
    uint8_t retainAncestorLevels = 0;
    /// With terrain on: the most tiles one source covers (ideal and prefetch covers each),
    /// keeping those nearest `coverTileLimitOrigin`. A source whose minzoom is deeper than the
    /// far field needs is covered at that minzoom to the horizon, thousands of tiles at a steep
    /// pitch however few the mesh draws there. 0 = no limit.
    size_t coverTileLimit = 0;
    /// Where coverTileLimit measures from (normalized web-mercator): the ground under the
    /// camera, RenderTerrain::meshTileCapOrigin, the same point the mesh-tile cap uses.
    std::array<double, 2> coverTileLimitOrigin{{0.0, 0.0}};
    /// With terrain on: how far from coverTileLimitOrigin (normalized web-mercator) the mesh
    /// reaches; a tile past it would stand in the sky. Infinite: no limit.
    double coverReach = std::numeric_limits<double>::infinity();
    /// For the terrain's DEM source: the mesh's last cover, loaded instead of the DEM's own.
    std::vector<UnwrappedTileID> terrainMeshCover{};
    /// 245: for a raster source drawn on the terrain, the mesh's last cover: ground rising into
    /// view that the cover's flat test culled still gets a tile, or its drape shows bare.
    std::vector<UnwrappedTileID> drapedGround{};
    /// 290 FTR-005C For the terrain's DEM source, at rest: mesh tiles a turn would bring in.
    std::vector<UnwrappedTileID> aheadGround{};
    /// 290 FTR-005C For a source drawn on the terrain: the views turned either way at the last rest,
    /// whose cover it loads as well, so a drape made ahead is painted from the tiles the turned view
    /// itself takes; fixed until the next rest, or a turn would move them along with it.
    std::vector<TransformState> aheadViews{};
    /// Positions the source asks a tile for as well, wherever the view is: the ground under the
    /// camera's eye, often outside the frustum the cover is taken from, and the ground under the
    /// map's center, whose height the center clamp needs. None where the cover holds one already.
    std::vector<LatLng> alsoCover{};
    /// For the terrain's DEM source: tiles a line over terrain samples whole, coarser than the
    /// cover (its data stops at a lower zoom); each loads at most at the DEM's maxzoom.
    std::vector<UnwrappedTileID> alsoLoad{};
    RenderedFeatureProperties renderedFeatureProperties = RenderedFeatureProperties::all();
    // Shared by the tiles of a map. A tile without one makes its own.
    std::shared_ptr<LayoutResourceManager> layoutResourceManager = nullptr;
};

} // namespace mln
