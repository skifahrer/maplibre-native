#pragma once

#include <mln/map/mode.hpp>
#include <mln/style/terrain_impl.hpp>
#include <mln/util/immutable.hpp>
#include <mln/tile/tile_id.hpp>
#include <mln/util/constants.hpp>
#include <mln/gfx/vertex_buffer.hpp>
#include <mln/gfx/index_buffer.hpp>
#include <mln/renderer/cover_reach.hpp>
#include <mln/renderer/terrain_curtain.hpp>
#include <mln/gfx/index_vector.hpp>
#include <mln/renderer/terrain_cache_policy.hpp>
#include <mln/renderer/texture_pool.hpp>
#include <mln/renderer/terrain_elevation_index.hpp>
#include <mln/util/mat4.hpp>
#include <mln/util/tile_cover.hpp>
#include <mln/util/geo.hpp>
#include <mln/util/geometry.hpp>
#include <mln/util/image.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <optional>
#include <functional>
#include <vector>
#include <cstdint>
#include <unordered_map>

namespace mln {

class LatLng;
class TransformState;
class UpdateParameters;
class RenderSource;
class PaintParameters;
class RenderTree;
class LayerGroupBase;
class TerrainLayerTweaker;
class DEMData;
using LayerGroupBasePtr = std::shared_ptr<LayerGroupBase>;
using UniqueChangeRequestVec = std::vector<std::unique_ptr<class ChangeRequest>>;

namespace gfx {
class Context;
class Drawable;
class ShaderRegistry;
class Texture2D;
} // namespace gfx

#if MLN_RENDER_BACKEND_OPENGL
namespace gl {
class Texture2DArray;
} // namespace gl
#endif

/**
 * @brief Manages 3D terrain rendering using DEM (Digital Elevation Model) data
 *
 * RenderTerrain is responsible for:
 * - Loading and caching DEM tiles from raster-dem sources
 * - Generating and caching terrain mesh geometry
 * - Providing elevation lookups for any coordinate
 * - Managing GPU resources for terrain rendering
 */
class RenderTerrain {
public:
    RenderTerrain(Immutable<style::Terrain::Impl>);
    ~RenderTerrain();

    /// The terrain mesh (and drape render target) tile set, computed as an
    /// elevation-aware, LOD-based ideal cover directly from the transform - like
    /// maplibre-gl-js `coveringTiles({tileSize: 512, terrain})` - rather than
    /// from the DEM source's loaded render tiles. This matters for sparse DEMs
    /// (e.g. mapterhorn), where high-zoom tiles 404 and native falls back to a
    /// lower-zoom DEM tile: deriving the mesh cover from that fallback set would
    /// drag the drape resolution down with it (large low-zoom drape targets =
    /// blurry roads) and leave uncovered areas as skirt until the DEM loads. The
    /// mesh cover instead stays at the view's ideal zoom; the DEM/drape textures
    /// fall back to ancestors per tile while exact tiles load. Needs the DEM
    /// source, so it is a member (not static). Returns {} when there is none.
    std::set<UnwrappedTileID> computeMeshCover(const TransformState& state,
                                               const std::shared_ptr<UpdateParameters>& updateParameters) const;

    /// Zoom levels the terrain mesh goes past the DEM source's maxzoom at most, in the modes whose
    /// TerrainLoadBudget::meshTargetZoom stops short of util::DEFAULT_MAX_ZOOM.
    static constexpr uint8_t maxMeshOverzoomLevels = 3;

    /// The deepest zoom of the terrain mesh over a DEM whose maxzoom is `demMaxZoom`: the load
    /// mode's TerrainLoadBudget::meshTargetZoom, never shallower than the DEM. A target of
    /// util::DEFAULT_MAX_ZOOM (Quality) follows the view, as maplibre-gl-js's TerrainSourceCache
    /// does (to z22, clamping only the DEM lookup); a lower one goes at most
    /// maxMeshOverzoomLevels past the DEM. A mesh tile past the DEM samples its DEM ancestor
    /// through a sub-tile offset.
    static constexpr uint8_t meshMaxZoom(TerrainLoadMode mode, uint8_t demMaxZoom) {
        const uint8_t target = terrainLoadBudget(mode).meshTargetZoom;
        const int maxLevels = target >= util::DEFAULT_MAX_ZOOM ? target : static_cast<int>(maxMeshOverzoomLevels);
        const int levels = std::clamp(target - demMaxZoom, 0, maxLevels);
        return static_cast<uint8_t>(demMaxZoom + levels);
    }

    /// {scale, x offset, y offset} mapping a position in `tile` (0..EXTENT) into normalized
    /// coordinates (0..1) of `demTile`, the tile itself or an ancestor: u = x * scale + x offset.
    /// A tile past the DEM's maxzoom, or still waiting for its own DEM, takes the sub-square of
    /// an ancestor this way; it is the start of the demCoords the terrain mesh and the elevated
    /// layers hand to get_elevation().
    static std::array<float, 3> demTileMapping(const CanonicalTileID& tile, const CanonicalTileID& demTile);

    /// Whether rendered terrain rises above the line from the camera to the map centre, so a
    /// mountain stands between them. Ground with no DEM loaded is out of view and does not count.
    bool sightBlocked(const TransformState& state) const;

    /// The point the mesh-tile cap measures distance from, in normalized web-mercator [0, 1]:
    /// the ground under the camera (the map centre when the map is not tilted).
    static std::array<double, 2> meshTileCapOrigin(const TransformState& state);

    /// The cover with a one-ring dilation: every 8-neighbour of a tile, at that tile's zoom,
    /// except one that lies over, or under, a tile the cover already has (whatever its zoom).
    static std::set<UnwrappedTileID> dilateCover(const std::set<UnwrappedTileID>& cover);

    /// How far from the ground under the camera, in metres, the capped mesh cover is whole: where
    /// the first tile the cap dropped begins, eased over frames; infinity when it dropped none.
    /// The fog is full by then.
    double getCoverReachMetres() const { return coverReach.value(); }

    /// 328 The camera of this frame, before its covers: the ground near it keeps its detail.
    void holdDetailFrom(const TransformState& state);
    /// 328 A memory warning: the detail is the camera's own again.
    void letDetailGo() { heldEye.reset(); }
    const std::optional<std::array<double, 3>>& getHeldEye() const { return heldEye; }

    /// Every input of the view's cover before its trims: a still camera over DEM that has
    /// stopped arriving gets the same cover, so it is not worked out again on each frame.
    struct MeshCoverKey {
        const RenderSource* source = nullptr;
        uint64_t elevationGeneration = 0;
        double exaggeration = 0;
        std::optional<float> plane;
        uint16_t tileSize = 0;
        uint8_t minZoom = 0;
        uint8_t maxZoom = 0;
        mat4 projection{};
        std::array<double, 7> camera{};
        std::array<double, 2> size{};
        int viewportMode = 0;
        std::array<double, 4> lod{};
        std::optional<std::array<double, 3>> heldEye;
        int lodMode = 0;
        size_t walkLimit = 0;
        bool operator==(const MeshCoverKey&) const = default;

        static MeshCoverKey of(const util::TileCoverParameters& view,
                               double zoomShift,
                               const RenderSource* source,
                               uint64_t elevationGeneration,
                               double exaggeration,
                               std::optional<float> plane,
                               uint16_t tileSize,
                               Range<uint8_t> zoomRange);
    };

    /// The tile's longest edge on screen, in points, at the height of the ground at its middle:
    /// how many texels its drape can show. Corners behind the camera count as at the near plane.
    double screenEdge(const UnwrappedTileID& id, const TransformState& state) const;

    /// 306 FTR-013C groundFlatness of the tile, at the height of the ground at its middle.
    double screenFlatness(const UnwrappedTileID& id, const TransformState& state) const;

    /// Squared distance from `origin` (normalized web-mercator) to the nearest point of the tile.
    static double nearestPointDist2(const UnwrappedTileID& id, const std::array<double, 2>& origin);

    /// The `maxTiles` tiles whose nearest points lie nearest `origin` (normalized web-mercator), or all
    /// of them when there are no more than that or `maxTiles` is 0. computeMeshCover applies it
    /// with the frame's mesh-tile cap (meshTileCap), after coarsenFarMeshTiles.
    /// The most mesh tiles a frame may have (0 = no limit): `modeCap`, or twice that for a view
    /// of one zoom (`oneZoom`: the pitch at or under the threshold) whose top edge is on the
    /// ground, since every tile dropped from it is a hole on screen.
    static size_t meshTileCap(size_t modeCap, double pitch, double fieldOfView, bool oneZoom);

    static std::set<UnwrappedTileID> nearestMeshTiles(std::set<UnwrappedTileID> tiles,
                                                      size_t maxTiles,
                                                      const std::array<double, 2>& origin);

    /// The tiles of `cover` that nearer ones hide from an eye `eyeAltitude` metres up over `eye`
    /// (normalized web-mercator), `metresPerUnit` to the unit. Only ground wholly nearer than a
    /// tile can hide it, by the lowest height `heights` promises for each quarter of a shown
    /// tile's side; a tile without heights is never hidden and hides nothing.
    static std::set<UnwrappedTileID> hiddenBehindNearer(
        const std::set<UnwrappedTileID>& cover,
        const std::array<double, 2>& eye,
        double eyeAltitude,
        double metresPerUnit,
        const std::function<std::optional<Range<double>>(const CanonicalTileID&)>& heights);
    /// How much shallower than the zoom it was given coarsenFarMeshTiles may make a tile while far
    /// tiles that cannot merge are left to drop: two levels, a drape four times coarser than the
    /// view asked for. A camera on the ground with a wide field of view (a photo preview at a
    /// person's eye) has a cover of over a hundred tiles; merging without a limit took the ground
    /// in front of the camera from zoom 20 to the DEM's zoom 13, one drape texel over meters of
    /// the slope there, to keep tiles thousands of kilometers away.
    static constexpr uint8_t maxCoarseningLevels = 2;

    /// While there are more than `maxTiles` tiles (0: no limit), the group of sibling tiles
    /// farthest from `origin` gives way to its parent, never shallower than `minZoom`. Only
    /// siblings with nothing deeper inside merge, so detail goes first in the distance, where a
    /// tile covers little of the screen, and the tiles still cover all the ground they did.
    /// Whatever is still over `maxTiles`, nearestMeshTiles drops. The tile holding `origin` never
    /// gives way to a parent shallower than `originMinZoom` (meshZoomForEveryDEMPixel). When the
    /// cover also holds tiles at or below `minZoom`, which cannot merge, no tile goes more than
    /// `maxCoarseningLevels` shallower than the zoom it was given: those tiles lie beyond the
    /// deeper ones, so merging on would only blur the ground nearest the camera to keep far ground
    /// that covers little of the screen.
    static std::set<UnwrappedTileID> coarsenFarMeshTiles(std::set<UnwrappedTileID> tiles,
                                                         size_t maxTiles,
                                                         uint8_t minZoom,
                                                         const std::array<double, 2>& origin,
                                                         uint8_t originMinZoom = 0);

    /// The shallowest mesh zoom, up to `meshMaxZoom`, at which the mesh has a vertex for every
    /// pixel of a DEM of `demTileSize` px tiles that ends at `demMaxZoom`. At the DEM's own zoom a
    /// 256 px DEM tile has two pixels to each of the mesh's 128 cells, so the mesh skips every
    /// other height and can stand a meter or more off the height getElevation reads there.
    static uint8_t meshZoomForEveryDEMPixel(uint8_t demMaxZoom, uint16_t demTileSize, uint8_t meshMaxZoom);

    /// Tiles the mesh cover's walk splits at most, before the cap merges them down: past it the
    /// rest of the ground comes back coarser (TileCoverParameters::coarserPastTheLimit).
    static constexpr size_t meshCoverWalkLimit(TerrainLoadMode mode) {
        return terrainLoadBudget(mode).maxMeshTiles * util::coverWalkPerKeptTile;
    }

    /// Tiles a source may cover per tile of the mesh-tile cap (TileParameters::coverTileLimit).
    static constexpr size_t sourceTilesPerMeshTile = 4;

    /// Resolve the DEM render source from the orchestrator if not yet bound.
    /// Renderer::Impl::render calls this before building the frame's drape-target
    /// pool from computeMeshCover: the source is otherwise first bound inside
    /// update(), which runs after the pool is built, so the FIRST frame after a
    /// style (re)load computed an empty cover -> zero drape targets -> update()
    /// created no terrain drawables -> terrain rendered nothing. Continuous
    /// rendering hid this (frame 2 recovers); single-frame still renders - the
    /// render tests - stayed blank.
    void prepareSource(class RenderOrchestrator& orchestrator);

    /// Cache the mesh cover Renderer::Impl computed for this frame, so update()
    /// meshes exactly the tile set the drape-target pool was built from, and does
    /// not compute it again. A set that differed from the pool's would miss the
    /// getRenderTarget() lookup for each tile the pool lacks, and those tiles
    /// would get no terrain drawable.
    void setFrameMeshCover(std::set<UnwrappedTileID> cover) { frameMeshCover = std::move(cover); }

    /**
     * @brief Update terrain rendering (create/update drawables)
     * @param orchestrator Render orchestrator for accessing render sources
     * @param shaders Shader registry for getting terrain shader
     * @param context Graphics context for creating drawables and layer groups
     * @param state Transform state
     * @param updateParameters Update parameters
     * @param renderTree Render tree
     * @param changes Vector to collect change requests
     */
    void update(class RenderOrchestrator& orchestrator,
                gfx::ShaderRegistry& shaders,
                gfx::Context& context,
                const TexturePool& texturePool,
                const TransformState& state,
                const std::shared_ptr<UpdateParameters>& updateParameters,
                const RenderTree& renderTree,
                UniqueChangeRequestVec& changes);

    /**
     * @brief Move tile-local coordinates outside [0, EXTENT) onto the neighbouring tile
     *
     * Geometry that crosses a tile edge - a label placed along a line, or a map centre
     * near a boundary - asks for elevation beyond the tile it started in. Clamping such a
     * coordinate to the tile edge answers with the wrong elevation and looks plausible;
     * resolving it to the tile that actually contains the point does not. Mirrors
     * maplibre-gl-js `OverscaledTileID.normalizeCoordinates` (#7040).
     *
     * @param tileID [in,out] the tile the coordinates are relative to; replaced by the tile
     *               that contains them, wrapping around the antimeridian
     * @param x [in,out] x relative to the tile, may start outside [0, EXTENT)
     * @param y [in,out] y relative to the tile, may start outside [0, EXTENT)
     * @return false when the point lies past a pole, where there is no tile to resolve to
     */
    static bool normalizeTileCoordinates(UnwrappedTileID& tileID, float& x, float& y);

    /// Overrides the DEM texture cache cap (default 96) for every RenderTerrain, so a test can
    /// reach the eviction with a few tiles. Pass 0 to restore the default.
    static void setMaxDEMTexturesForTesting(size_t cap);

    /**
     * @brief Get elevation at a specific tile coordinate
     * @param tileID The tile containing the coordinate
     * @param x X coordinate within the tile, may be outside [0, EXTENT)
     * @param y Y coordinate within the tile, may be outside [0, EXTENT)
     * @return Elevation in meters (or 0 if no DEM data available)
     */
    float getElevation(const UnwrappedTileID& tileID, float x, float y) const;

    /**
     * @brief Get elevation with exaggeration applied
     * @param tileID The tile containing the coordinate
     * @param x X coordinate within the tile
     * @param y Y coordinate within the tile
     * @return Elevation in meters with exaggeration multiplier applied
     */
    float getElevationWithExaggeration(const UnwrappedTileID& tileID, float x, float y) const;

    /**
     * @brief Exaggerated height (metres) of the rendered terrain surface at a geographic
     * coordinate, sampled from the deepest loaded DEM tile that contains it: rendered tiles and
     * the ancestors retained for elevation lookups alike, so a point outside the rendered cover
     * still reads its height. Render-thread only.
     *
     * @param latLng the position to sample
     * @param from if given, set to the loaded DEM tile the height was read from
     * @return nullopt when terrain is off or no loaded DEM tile covers the point yet
     */
    std::optional<double> getElevationForLatLng(const LatLng& latLng, UnwrappedTileID* from = nullptr) const;

    /**
     * @brief Coordinate of the draped surface under a screen pixel (y-down view pixels, as
     * rendered-feature queries use). The pixel's view ray is marched from just below the camera
     * down to sea level, sampling the terrain height at each candidate plane, and the first
     * crossing (the nearest surface, so a ridge in front wins) is bisected. Inverse of
     * Map::pixelForLatLng(latLng, elevation). Samples the height copy (getElevationIndex), so it
     * answers as Map::latLngForPixelOnTerrain does. nullopt without terrain or loaded heights,
     * without a camera altitude, when the camera is inside the terrain, or when the ray never meets
     * the surface.
     */
    std::optional<LatLng> pickLatLng(const TransformState& state, const ScreenCoordinate& pixel) const;

    /**
     * @brief Bring the map side's copy of the terrain heights (getElevationIndex) up to date.
     * Cheap when nothing changed: it rebuilds only when the loaded DEM tiles, the mesh tiles drawn
     * or the exaggeration differ from the last call, copying just the DEM tiles it has not copied
     * before, and drops the copy while terrain is off. Render-thread only.
     * @return true when getElevationIndex changed, so the map needs the new one
     */
    bool updateElevationIndex();

    /// The map side's copy of the terrain heights, as of the last updateElevationIndex; null while
    /// terrain is off or no DEM tile is loaded.
    const std::shared_ptr<const TerrainElevationIndex>& getElevationIndex() const { return elevationIndex; }

    /// Zoom levels of already-loaded DEM ancestors kept above the cover
    /// (TileParameters::retainAncestorLevels). The cover follows the declared maxzoom (16 with
    /// overzoom), while layers can draw from tiles as shallow as ~z9 (far-field distance LOD,
    /// low-maxzoom sources), so reach eight levels up; none is requested for it.
    static constexpr uint8_t demAncestorLevels = 8;

    /**
     * @brief Per-tile elevation sampler for CPU-side symbol projection (line-placed labels):
     * tile-local point -> exaggerated metres, from the DEM tile covering `tileID` or its
     * closest loaded ancestor, and for points past that DEM tile's edge from the neighbouring one
     * (getElevation). Where neither has loaded (a tile shallower than the DEM cover), from the
     * deepest loaded tile under each point, through the height copy. Valid for the current frame
     * only. nullopt without DEM data.
     */
    std::optional<std::function<float(const Point<float>&)>> elevationSampler(const UnwrappedTileID& tileID) const;

    /// Where the line of sight through the map centre first meets the drawn terrain, coming from
    /// the camera: the point and its height in metres (exaggeration applied). Moving the centre
    /// there keeping the view puts it on the ground actually looked at, so a clamp that follows
    /// has nothing left to move. Empty with no DEM, at a grazing pitch, or when the line meets no
    /// ground before passing three times the camera's distance beyond the centre.
    struct SightGround {
        double latitude;
        double longitude;
        double elevation;
    };
    std::optional<SightGround> getSightGround(const TransformState& state) const;

    /**
     * @brief Get the terrain exaggeration multiplier
     */
    float getExaggeration() const;

    /**
     * @brief The height the DEM writes where it has no ground, if it writes one
     */
    std::optional<float> getPlane() const { return impl->plane; }

    /**
     * @brief Get the source ID providing DEM data
     */
    const std::string& getSourceID() const;

    /**
     * @brief Check if terrain is enabled and has DEM data
     */
    bool isEnabled() const;

    /**
     * @brief Remove the terrain's mesh layer group from the orchestrator.
     *
     * Must be queued (and the changes processed) before this RenderTerrain is
     * destroyed. activateLayerGroup() registers the mesh layer group with the
     * orchestrator, which then holds its own reference; dropping RenderTerrain
     * alone leaves that group behind, so the orchestrator keeps drawing an
     * orphaned terrain surface (a second, floating terrain layer appears after
     * the user toggles 3D terrain off and back on).
     */
    void deactivate(UniqueChangeRequestVec& changes);

    /**
     * @brief Get the DEM unpack vector for the source's raster-dem encoding
     */
    const std::array<float, 4>& getDEMUnpackVector() const { return demUnpackVector; }

    /**
     * @brief {scale, x offset, y offset, DEM dim} mapping a terrain drawable's
     * tile-local position (0..EXTENT) into its bound DEM texture's normalized
     * space, for the shader's get_elevation() (see the demCoords built in update)
     */
    std::array<float, 4> getDrawableDemCoords(const OverscaledTileID& tileID) const {
        const auto it = drawableDemCoords.find(tileID);
        auto coords = it != drawableDemCoords.end()
                          ? it->second
                          : std::array<float, 4>{{1.0f / util::EXTENT, 0.0f, 0.0f, static_cast<float>(demDim)}};
#if !MLN_RENDER_BACKEND_WEBGPU
        // WebGPU's shaders read .w as the DEM's size alone, with no edges in it
        uint8_t flags = 0;
        if (const auto edges = curtainlessByTile.find(tileID); edges != curtainlessByTile.end()) {
            flags = edges->second;
        }
        // A tile with no DEM has nothing for a curtain to join
        const auto pixels = drawableBarePixels.find(tileID);
        if (pixels == drawableBarePixels.end() || pixels->second->any(coords)) {
            flags |= terrain::LacksGround;
        }
        coords[3] = terrain::withGroundFlags(coords[3], flags);
#endif
        return coords;
    }

    /**
     * @brief Per-tile DEM binding data for layers that sample elevation in their
     * vertex shaders (the native analog of maplibre-gl-js terrain.getTerrainData)
     */
    struct TerrainData {
        std::shared_ptr<gfx::Texture2D> demTexture;
        /// scale and x/y offset mapping tile-local coordinates (0..EXTENT) of the
        /// requested tile into normalized coordinates (0..1) of the DEM tile
        std::array<float, 4> demCoords;
        float demDim;
        /// The zoom of the DEM tile bound, the requested tile's or an ancestor's.
        int demZoom = -1;
    };

    /**
     * @brief Get the DEM texture and coordinate mapping covering the given tile,
     * from the matching DEM tile or its closest available ancestor
     */
    std::optional<TerrainData> getTerrainData(const UnwrappedTileID&) const;

    /// 220 a line over terrain whose tile no loaded DEM covers asks for that DEM tile
    void wantDEM(const UnwrappedTileID& tileID) const { wantedDEMs.insert(tileID); }

    /// The DEM tiles lines asked for since the last call, for the DEM source to load
    std::vector<UnwrappedTileID> takeWantedDEMs() {
        std::vector<UnwrappedTileID> out(wantedDEMs.begin(), wantedDEMs.end());
        wantedDEMs.clear();
        return out;
    }

    /**
     * @brief The DEM a symbol tile stands its names on: the deepest it has had, never a
     * coarser one. A peak's name read from a coarser ancestor sank behind its mountain and
     * blinked back to the summit when the fine DEM returned; it keeps the fine one alive.
     */
    std::optional<TerrainData> getSymbolTerrainData(const UnwrappedTileID&) const;

    /// Whether a symbol tile's names stand on heights coarser than the tile, on ground drawn from
    /// its own DEM or finer ones; on coarser ground they would float over it.
    static bool wantsFinerDEM(const UnwrappedTileID& tileID,
                              const std::optional<TerrainData>& bound,
                              const std::vector<UnwrappedTileID>& mesh) {
        return (!bound || bound->demZoom < tileID.canonical.z) &&
               std::ranges::any_of(mesh, [&](const auto& tile) { return tile == tileID || tile.isChildOf(tileID); });
    }
    const std::vector<UnwrappedTileID>& getDrawnMeshTiles() const { return drawnMeshTiles; }

    /// Whether a symbol tile keeps the DEM it holds rather than the one found now (nullopt
    /// when none is): a coarser or missing one never replaces it, a new plane always does.
    static bool keepsSymbolDEM(int heldZoom, float heldPlane, std::optional<int> nowZoom, float plane) {
        return heldPlane == plane && (!nowZoom || *nowZoom <= heldZoom);
    }

    /**
     * @brief A 1x1 zero-elevation DEM texture bound when no DEM tile is available,
     * so shaders that declare the DEM sampler always have a valid binding
     */
    const std::shared_ptr<gfx::Texture2D>& getPlaceholderDEMTexture(gfx::Context&);

    /**
     * @brief Get the terrain implementation
     */
    const Immutable<style::Terrain::Impl>& getImpl() const { return impl; }
    void setImpl(Immutable<style::Terrain::Impl> impl_) {
        impl = std::move(impl_);
        depthDirty = true;
    }
    /// Whether anything is held that was built from DEM tiles
    bool holdsDEMData() const { return !demTextures.empty() || !elevationGrids.empty(); }

    /// 141 Takes a terrain that differs only in its exaggeration, which every cache here
    /// rereads; false for another DEM source or plane, which need a new RenderTerrain.
    bool takeExaggeration(const Immutable<style::Terrain::Impl>& changed);

    /**
     * @brief Get the terrain mesh for a specific tile
     *
     * Returns a cached mesh or generates a new one. The mesh is a regular grid
     * that will be displaced by DEM data in the vertex shader.
     *
     * @param tileID The tile ID (unused currently - same mesh for all tiles)
     * @return Pointer to vertex buffer and index buffer
     */
    struct TerrainMesh {
        std::shared_ptr<gfx::VertexBuffer<float>> vertexBuffer;
        std::shared_ptr<gfx::IndexBuffer> indexBuffer;
        size_t vertexCount;
        size_t indexCount;
        std::vector<int16_t> vertices; // Raw vertex data (x, y pairs as short2)
        // One immutable index vector and uploaded GPU buffer shared by all surface/depth tiles.
        gfx::IndexVectorBasePtr indices;
    };

    const TerrainMesh& getMesh(gfx::Context& context);

    /// The mesh the depth pass draws, coarser than the surface's: it only decides what hides labels.
    const TerrainMesh& getDepthMesh(gfx::Context& context);

    /// Grid cells per side of the depth pass's mesh.
    static constexpr size_t DEPTH_MESH_SIZE = 32;

    /// A tile's grid of `gridSize` cells per side, with the skirts `skirts` asks for.
    static TerrainMesh buildMesh(size_t gridSize, TerrainSkirtLength skirts);

    /// The surface's grid of `gridSize` cells per side, one shared by every tile drawing it.
    const TerrainMesh& getMesh(gfx::Context& context, size_t gridSize);

    /// Cells per side for a tile `edge` points long on screen, now drawn with `current` (0: none).
    static size_t meshGridFor(double edge, size_t current);

    /**
     * @brief Get the layer group for terrain drawables
     */
    const LayerGroupBasePtr& getLayerGroup() const { return layerGroup; }

    /// 201 The vertices one draw of every surface tile takes, each on its own grid.
    int64_t surfaceVertices() const;
    /// The vertices of one tile drawn on each of `grids`, from the meshes built so far.
    int64_t verticesOfGrids(const std::vector<size_t>& grids) const;
    /// 197 The vertices the depth pass draws: the surface tiles times the depth mesh.
    int64_t depthVertices() const;

    /**
     * @brief Render the terrain depth pass: the terrain meshes drawn with the
     * depth-packing shader into a viewport-sized render target, sampled by the
     * symbol shaders for occlusion (maplibre-gl-js calculate_visibility)
     */
    void renderDepth(RenderOrchestrator&, const RenderTree&, PaintParameters&);

    /**
     * @brief Ensure the depth render target exists for this frame's size.
     *
     * Must run before the upload phase so the symbol tweaker binds the real
     * depth texture rather than the far-plane placeholder; renderDepth then
     * renders into it later the same frame, before the symbols draw.
     */
    void prepareDepthTarget(PaintParameters&);

    /// The packed-RGBA terrain depth texture for the current frame, or a 1x1
    /// far-plane placeholder while the depth pass has not rendered yet
    const std::shared_ptr<gfx::Texture2D>& getDepthTexture(gfx::Context&);

    /// The depth texture once the depth pass has drawn into a target of `size`, else null. A custom
    /// layer is handed this rather than getDepthTexture(), which may still return the 1x1 far-plane
    /// placeholder, and for which no backend texture exists before the first draw.
    gfx::Texture2D* getDrawnDepthTexture(gfx::Context&, const Size& size);

    /// Layer group holding the terrain depth-pass drawables (not part of the
    /// orchestrator; rendered only by renderDepth)
    const LayerGroupBasePtr& getDepthLayerGroup() const { return depthLayerGroup; }

    /**
     * @brief Get the terrain layer tweaker
     */
    TerrainLayerTweaker* getTweaker() const { return tweaker.get(); }

    // Immutable terrain configuration
    Immutable<style::Terrain::Impl> impl;

private:
    /// The finest DEM zoom loaded, which elevationAt samples at; -1 with none.
    int elevationSampleZoom() const;
    double elevationAt(const LatLng& latLng, int sampleZoom) const;

    /// computeMeshCover's last answer for getCoverReachMetres.
    mutable CoverReach coverReach;
    std::optional<std::array<double, 3>> heldEye;

    mutable std::optional<std::pair<MeshCoverKey, std::set<UnwrappedTileID>>> meshCoverMemo;
    /// sightBlocked's last answer, which it holds until the ground is kCutReleaseM below the line.
    mutable bool cutting = false;
    static constexpr double kCutReleaseM = 30.0;

    /**
     * @brief Generate terrain mesh geometry
     *
     * Creates a regular grid mesh (default 128x128) with border frames
     * to prevent stitching artifacts between tiles.
     */
    void generateMesh(gfx::Context& context);

    /**
     * @brief Activate or deactivate the layer group
     */
    void activateLayerGroup(bool activate, UniqueChangeRequestVec& changes);

    // Terrain mesh (shared across all tiles)
    std::optional<TerrainMesh> mesh;
    std::optional<TerrainMesh> depthMesh;
    std::map<size_t, TerrainMesh> coarserMeshes;
    // The grid each tile's drawable was built with
    std::map<OverscaledTileID, size_t> boundGrids;
    // The skirt setting the cached mesh was built with. update() drops the mesh and every
    // tile drawable built from it when the map's setting no longer matches.
    TerrainSkirtLength meshSkirtLength = TerrainSkirtLength::Auto;

    // Layer group for terrain drawables
    LayerGroupBasePtr layerGroup;

    // Layer group and viewport-sized target for the terrain depth pass
    LayerGroupBasePtr depthLayerGroup;
    std::shared_ptr<RenderTarget> depthRenderTarget;
    // The depth pass output only changes when the camera moves or the terrain mesh
    // set changes, so it is re-rendered only then (as maplibre-gl-js's maybeDrawDepth
    // does) instead of every frame. depthDirty is set when depth drawables are added
    // or removed; lastDepthProjMatrix detects camera movement.
    bool depthDirty = true;
    std::optional<mat4> lastDepthProjMatrix;
    // The group the depth target currently holds; re-attached (and the pass re-run) only when
    // the target or the group is new, not on every frame
    const LayerGroupBase* depthLayerGroupAttached = nullptr;
    // See getDepthTexture
    std::shared_ptr<gfx::Texture2D> placeholderDepthTexture;

    // Terrain layer tweaker for UBO updates
    std::unique_ptr<TerrainLayerTweaker> tweaker;

    // Mesh drawables by tile, with the DEM they were built on (tier: 0 = placeholder/flat,
    // 1 = ancestor fallback, 2 = own DEM, plus that DEM's zoom); a drawable is replaced
    // whenever terrain::shouldRebind says a better DEM can be bound - a higher tier, or a
    // deeper ancestor within the fallback tier
    std::unordered_map<OverscaledTileID, terrain::DEMBinding> tilesWithDrawables;
    /// The drape texture each tile's drawable samples: a target made at another size is new.
    std::unordered_map<OverscaledTileID, const gfx::Texture2D*> boundDrapes;

    // Per-drawable scale/offset into the bound DEM texture ({1,0,0,0} unless
    // an ancestor tile's DEM is bound); read by the terrain layer tweaker
    std::map<OverscaledTileID, std::array<float, 4>> drawableDemCoords;
    /// Where the DEM each drawable was built on has no ground; none for the placeholder.
    std::unordered_map<OverscaledTileID, std::shared_ptr<terrain::BarePixels>> drawableBarePixels;
    /// Each mesh tile's edges with no ground past them (terrain::curtainlessEdges).
    std::unordered_map<OverscaledTileID, uint8_t> curtainlessByTile;
    /// The mesh tiles and loaded DEM tiles curtainlessByTile was worked out for.
    std::size_t curtainInputs = 0;
    void updateCurtainlessEdges(const std::set<UnwrappedTileID>& meshTiles);
#if MLN_RENDER_BACKEND_OPENGL
    // Per-tile demTextureArray layer (own or ancestor DEM), -1 when the tile has no packed DEM;
    // feeds the instanced depth pass (see rebuildInstancedDepthDrawable / depthInstances).
    std::map<OverscaledTileID, float> drawableDemLayer;
#endif

    // Mesh resolution (grid cells per side)
    static constexpr size_t MESH_SIZE = TerrainElevationIndex::meshCells;

    // Log the camera eye's clearance over the rendered terrain (throttled), so tests can report
    // when the sea-level-anchored camera dips below terrain (TERRAIN.md Phase 4). See the .cpp.
    void logAboveGroundMargin(const TransformState& state);
    double lastAboveGroundLog = 0.0;
    static constexpr double kAboveGroundLogInterval = 0.25; // seconds
    // Only log when the eye is within this clearance of the terrain (or below it); above this,
    // stay silent to keep normal viewing noise-free. Also filters DEM-miss (groundM==0) rows.
    static constexpr double kAboveGroundAlertM = 1000.0; // metres

    // The mesh-tile cap now comes from the per-map TerrainLoadMode
    // (TerrainLoadBudget::maxMeshTiles) rather than a single constant, so Quality keeps a long
    // terrain render distance while Balanced/Performance trade it for frame time. See
    // computeMeshCover.

    // Cached DEM source
    RenderSource* demSource = nullptr;
    /// Mesh cover for the current frame, set by Renderer::Impl before the drape
    /// target pool is built; consumed (and cleared) by update()
    std::optional<std::set<UnwrappedTileID>> frameMeshCover;

    // DEM decode vector for the source's encoding (default: Mapbox Terrain-RGB)
    std::array<float, 4> demUnpackVector = {{6553.6f, 25.6f, 0.1f, 10000.0f}};

    // DEM tile inner dimension (e.g. 256/512), source-constant; rides in
    // dem_coords.w so the shader's get_elevation() knows the texel grid
    int32_t demDim = 0;

    // DEM textures by tile, for elevation sampling by non-draped layers
    struct DEMTextureEntry {
        std::shared_ptr<gfx::Texture2D> texture;
        int32_t dim;
        uint64_t lastUsed = 0;
        // demUpdateCounter of the last frame an elevated layer (symbol, circle, heatmap,
        // fill-extrusion) bound this texture through getTerrainData. Mutable because that
        // lookup is const and runs after update(), in the frame's draw.
        mutable uint64_t sampledAt = 0;
        // DEMData::getBorderRevision() of the image the texture holds
        uint32_t borderRevision = 0;
        // Shared with the drawables built on the texture: a fresh border reaches them too
        std::shared_ptr<terrain::BarePixels> barePixels;
    };
    std::map<UnwrappedTileID, DEMTextureEntry> demTextures;
    // Retention cap for demTextures (~1MB per 514x514 DEM texture); entries not
    // used in the current frame are evicted least-recently-used first beyond
    // this, preventing unbounded growth while browsing (previously reached 2GB+)
    static constexpr size_t defaultMaxDEMTextures = 96;
    uint64_t demUpdateCounter = 0;
    // A road tile from z14 data at z17 has DEM children, never an ancestor, unless one is asked for
    mutable std::set<UnwrappedTileID> wantedDEMs;

    /// getSymbolTerrainData's deepest DEM per symbol tile, and when it was last asked for.
    struct SymbolDEM {
        TerrainData data;
        uint64_t lastUsed = 0;
    };
    mutable std::map<UnwrappedTileID, SymbolDEM> symbolDEMs;
    /// Symbol tiles kept; the longest unasked go first beyond it.
    static constexpr size_t maxSymbolDEMs = 256;

    /// Per-tile height copies behind elevationIndex, kept across rebuilds so a new tile set
    /// copies only its new tiles. `source` is the image the copy was taken from, and
    /// `borderRevision` its border then: a neighbour that loads later backfills the border in
    /// place, which the image cannot show, and the copy reads the border near the tile's edge.
    struct ElevationGridCopy {
        std::weak_ptr<PremultipliedImage> source;
        uint32_t borderRevision = 0;
        std::shared_ptr<const TerrainElevationIndex::Grid> grid;

        bool isCopyOf(const DEMData* dem) const;
        /// The same DEM, though its border may have been filled since.
        bool isFrom(const DEMData* dem) const;
    };
    std::unordered_map<UnwrappedTileID, ElevationGridCopy> elevationGrids;
    /// The tiles of the last mesh cover update() drew, whose ground elevationIndex answers
    std::vector<UnwrappedTileID> drawnMeshTiles;
    std::shared_ptr<const TerrainElevationIndex> elevationIndex;

#if MLN_RENDER_BACKEND_OPENGL
    // OpenGL-only: the same DEM tiles packed into one GL_TEXTURE_2D_ARRAY so the
    // depth pass (and later the surface pass) can sample a per-instance layer in a
    // single instanced draw instead of one draw per tile. Populated alongside the
    // per-tile textures above (which remain the source of truth for CPU elevation
    // and non-instanced sampling); a simple free-list recycles layer slots as tiles
    // come and go. Cap the layer count to keep the array a bounded size.
    static constexpr uint32_t maxDEMArrayLayers = 64;
    std::unique_ptr<gl::Texture2DArray> demTextureArray;
    std::map<UnwrappedTileID, uint32_t> demArrayLayer; // tile -> array layer index
    std::vector<uint32_t> demArrayFreeLayers;          // recycled layer slots
    uint32_t demArrayNextLayer = 0;                    // next never-used slot
    void packDEMArrayLayer(gfx::Context&, const UnwrappedTileID&, const DEMData&);
    void freeDEMArrayLayer(const UnwrappedTileID&);

    // Instanced depth pass: one draw covers every mesh tile, sampling each tile's DEM from
    // its demTextureArray layer (see terrain_depth.vertex / TerrainDepthInstanceUBO). Rebuilt
    // when the tile set changes; the per-instance transform matrix is refreshed every frame in
    // updateInstancedDepthUBO (renderDepth), since it depends on the camera.
    static constexpr uint32_t maxDepthInstances = 64; // must match TERRAIN_MAX_INSTANCES in shader
    struct DepthInstance {
        OverscaledTileID tileID;
        std::array<float, 4> demCoords; // scale, x/y offset, dem_dim (.w)
        float demLayer;                 // demTextureArray layer for this tile (own or ancestor)
    };
    std::vector<DepthInstance> depthInstances; // current tile set, index == a_instance / gl_InstanceID
    std::size_t depthInstanceSignature = 0;    // hash of the tile set the instanced drawable was built for
    gfx::UniformBufferPtr depthInstanceUBO;    // TerrainDepthInstanceUBO[N], refreshed per frame
    void rebuildInstancedDepthDrawable(gfx::Context&, gfx::ShaderRegistry&);
    void updateInstancedDepthUBO(PaintParameters&);
#endif

    // See getPlaceholderDEMTexture
    std::shared_ptr<gfx::Texture2D> placeholderDEMTexture;
    std::array<float, 4> placeholderUnpack{};

    // Layer index (terrain renders early in 3D pass, use negative index)
    static constexpr int32_t TERRAIN_LAYER_INDEX = -1000;

    /**
     * @brief Create a DEM texture from DEMData
     * @param context Graphics context
     * @param demData DEM elevation data
     * @return Shared pointer to created texture
     */
    std::shared_ptr<gfx::Texture2D> createDEMTexture(gfx::Context& context, const DEMData& demData);

    /**
     * @brief Create a terrain drawable for a specific tile
     * @param context Graphics context
     * @param shaders Shader registry
     * @param tileID Tile ID for this drawable
     * @param demTexture DEM texture for elevation data
     * @return Unique pointer to created drawable
     */
    std::unique_ptr<gfx::Drawable> createDrawableForTile(gfx::Context& context,
                                                         gfx::ShaderRegistry& shaders,
                                                         const OverscaledTileID& tileID,
                                                         std::shared_ptr<gfx::Texture2D> demTexture,
                                                         std::shared_ptr<gfx::Texture2D> mapTexture,
                                                         bool depthPass = false,
                                                         size_t gridSize = MESH_SIZE);
};

} // namespace mln
