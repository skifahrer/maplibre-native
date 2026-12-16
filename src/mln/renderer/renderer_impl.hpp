#pragma once

#include <mln/gfx/context_observer.hpp>
#include <mln/renderer/render_orchestrator.hpp>
#include <mln/renderer/terrain_cache_policy.hpp>
#include <mln/renderer/texture_pool.hpp>
#include <mln/math/angles.hpp>
#include <mln/style/terrain.hpp>

#if MLN_RENDER_BACKEND_METAL
#include <mln/mtl/mtl_fwd.hpp>
#include <Foundation/Foundation.hpp>
#endif // MLN_RENDER_BACKEND_METAL

#include <array>
#include <map>
#include <set>
#include <mln/map/mode.hpp>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <mln/tile/tile_id.hpp>

namespace mln {

class RendererObserver;
class RenderTerrain;
class TransformState;
class RenderStaticData;
class RenderTree;
class TerrainElevationIndex;

namespace gfx {
class RendererBackend;
class ShadeRegistry;
class DynamicTextureAtlas;
using DynamicTextureAtlasPtr = std::shared_ptr<gfx::DynamicTextureAtlas>;
} // namespace gfx

class Renderer::Impl : public gfx::ContextObserver {
public:
    Impl(gfx::RendererBackend&, float pixelRatio_, const std::optional<std::string>& localFontFamily_);
    virtual ~Impl();

    // ContextObserver
    void onPreCompileShader(shaders::BuiltIn, gfx::Backend::Type, const std::string&) override;
    void onPostCompileShader(shaders::BuiltIn, gfx::Backend::Type, const std::string&) override;
    void onShaderCompileFailed(shaders::BuiltIn, gfx::Backend::Type, const std::string&) override;
    void onRenderError(std::exception_ptr) override;

private:
    friend class Renderer;

    void setObserver(RendererObserver*);

    void render(const RenderTree&, const std::shared_ptr<UpdateParameters>&);

    void reduceMemoryUse();

    // TODO: Move orchestrator to Map::Impl.
    RenderOrchestrator orchestrator;

    /// Terrain drape render targets, persistent across frames. These must outlive
    /// the frame: each target caches its rendered texture (and the coverage baked
    /// into it, see RenderTarget::render), and the terrain drawables hold the
    /// textures they sample. Rebuilding the pool per frame would reallocate every
    /// tile-sized target every frame - churning GPU memory and discarding the
    /// baked content that suppresses drape flicker.
    // Drape target resolution = base tile size x qualityFactor, for the finest tiles of the cover;
    // the coarser ones get the base tile size (Renderer::Impl::render). maplibre-gl-js renders
    // its render-to-texture tiles at tileSize * qualityFactor (qualityFactor = 2, i.e.
    // 1024x1024) precisely so draped content - thin lines especially - is not pixelated
    // or aliased when the terrain mesh magnifies it onto the screen. Its own words
    // (src/render/terrain.ts): "to not see pixels in the render-to-texture tiles it is
    // good to render them bigger ... a value of 2 should be fine". At 512 (qualityFactor
    // 1) draped roads look aliased because the line AA band, sized to the screen's device
    // pixel ratio, falls sub-texel in the lower-resolution target. Lower drapeQualityFactor
    // back to 1 to save GPU memory on constrained devices (each step is 4x memory/target).
    static constexpr uint32_t drapeTileSize = 512;
    static constexpr uint32_t drapeQualityFactor = 2;
    // Drape targets are sized to the tile on screen, in steps of drapeTileSize up to this.
    static constexpr uint32_t maxDrapeSide = 4096;
    // 156: retired drapes freed a frame; all at once took 12 samples of a hang.
    static constexpr std::size_t drapesFreedPerFrame = 4;
    std::map<UnwrappedTileID, uint32_t> drapeSides(const RenderTerrain& terrain,
                                                   const std::set<UnwrappedTileID>& tiles,
                                                   const TransformState& state,
                                                   TerrainLoadMode mode,
                                                   double share,
                                                   bool moving);
    /// 290 FTR-005C The view turned in steps out to drapesAheadTurn either way.
    static std::vector<TransformState> viewsAhead(const TransformState& state);
    /// 290 FTR-005C The mesh tiles the `views` cover, less `cover`.
    static std::set<UnwrappedTileID> groundAhead(const RenderTerrain& terrain,
                                                 const std::vector<TransformState>& views,
                                                 const std::shared_ptr<UpdateParameters>& updateParameters,
                                                 const std::set<UnwrappedTileID>& cover);
    std::set<UnwrappedTileID> drapesHeldBack;
    bool drapeGrowthHeldBack = false;
    // 284 FTR-003C: how long the camera holds still before halved drapes grow back.
    static constexpr Milliseconds drapeRest{300};
    terrain::CameraMotion cameraMotion;
    std::set<UnwrappedTileID> drapesHalvedForMotion;
    /// 289 FTR-004C Whether a drape in the cover was made from its children and awaits the layers.
    bool drapesProvisional = false;
    /// 290 FTR-005C The ground a turn either way would bring in, made at rest; and the camera
    /// it was worked out for, so a rest works it out once.
    std::set<UnwrappedTileID> drapesAhead;
    std::vector<TransformState> drapesAheadViews;
    std::optional<terrain::CameraMotion::Camera> drapesAheadFor;
    /// 290 FTR-005C A frame is wanted once the camera rests, to make the drapes ahead.
    bool drapesAheadPending = false;
    /// 290 FTR-005C Rests left to work the drapes ahead out again, as the ground loads.
    int drapesAheadRechecks = 0;
    /// 290 FTR-005C How far past the view's sides, either way, the drapes ahead reach.
    static constexpr double drapesAheadTurn = util::deg2rad(30.0);
    /// 290 FTR-005C Views either way out to drapesAheadTurn, so no bearing between is missed.
    static constexpr int drapesAheadSteps = 3;
    TexturePool texturePool{drapeTileSize * drapeQualityFactor};
    /// This frame's layer revisions (see PaintParameters::drapeLayerRevisions).
    std::unordered_map<std::string, std::uintptr_t> layerIdentities;

    gfx::RendererBackend& backend;

    RendererObserver* observer;

    const float pixelRatio;
    std::unique_ptr<RenderStaticData> staticData;
    gfx::DynamicTextureAtlasPtr dynamicTextureAtlas;
    bool styleLoaded = false;

    // Previous frame's frame-global draped-content signature, to detect when the terrain
    // drape content changed and the draped tweakers/targets must re-run (see render()).
    std::size_t lastDrapedContentSignature = 0;

    // Per-drape-target content signatures (covering tile -> signature), cached across frames.
    // Rebuilt (an O(targets x draped-tiles) pass) only when the frame-global drape signature
    // changes; when it is unchanged - the common panning/idle case - the same map is reused,
    // which removes that per-frame cost on CPU-encode-bound devices. See render().
    std::map<UnwrappedTileID, std::size_t> perTargetDrapeSignature;

    // Did the terrain drape cover have any targets last frame? The drape signature cache
    // short-circuits the draped tweakers when the content signature is unchanged, but while
    // terrain is OFF (or its cover is still empty) the draped layers render to screen with
    // camera-space UBOs. When the cover first becomes non-empty after terrain is (re)enabled,
    // the recomputed signature can match the pre-off value, so the cache would skip the draped
    // tweakers and the fresh drape targets would bake stale screen-space UBOs - a blank map
    // until the view moves. Force a full re-bake on the frame the cover reappears.
    bool terrainHadCoverLastFrame = false;
    // A drape the budget deferred renders on a later frame and needs its tweakers then too.
    bool drapeDeferredLastFrame = false;

    // Bounded follow-up-frame budget for a terrain that is enabled but produced an empty
    // drape cover. On the first frame after terrain is (re)enabled, RenderTerrain::update -
    // which resolves the DEM source computeMeshCover needs - has not run yet, so the cover
    // is empty and the drape targets are not created. Nothing else may be loading, so the
    // map would idle blank until the view is panned. Request a follow-up frame (by which
    // point the DEM source is resolved) a bounded number of times so a genuinely empty
    // cover cannot spin forever.
    int terrainCoverRetryFrames = 4;
    /// Last terrain height reported under the map centre, so an unchanged surface does not
    /// post an observer message every frame. NaN until one is: ground at 0 m is a height too.
    double lastReportedCenterElevation = std::numeric_limits<double>::quiet_NaN();
    /// The terrain those heights were reported for: one set again after it was removed is another
    /// terrain to the map, even where the renderer drew no frame without one.
    std::optional<Immutable<style::Terrain::Impl>> reportedTerrain;
    double lastReportedEyeElevation = std::numeric_limits<double>::quiet_NaN();
    /// The loaded DEM tile the eye's height was last read from: once the eye is outside it with no
    /// loaded tile under it, that height is not the ground under the eye any more.
    std::optional<UnwrappedTileID> eyeElevationTile;
    double lastReportedTargetElevation = std::numeric_limits<double>::quiet_NaN();
    /// The sight ground last reported, NaN for none, so it is posted only when it moves.
    std::array<double, 3> lastReportedSightGround{
        {std::numeric_limits<double>::quiet_NaN(), 0.0, std::numeric_limits<double>::quiet_NaN()}};

    /// The terrain height copy last handed to the observer (null: none, or terrain off), so it
    /// is sent once per change rather than once per frame.
    std::shared_ptr<const TerrainElevationIndex> reportedElevationIndex;

    enum class RenderState {
        Never,
        Partial,
        Fully,
    };

    RenderState renderState = RenderState::Never;

    uint64_t frameCount = 0;

#if MLN_RENDER_BACKEND_METAL
    mtl::MTLCaptureScopePtr commandCaptureScope;
#endif // MLN_RENDER_BACKEND_METAL
};

} // namespace mln
