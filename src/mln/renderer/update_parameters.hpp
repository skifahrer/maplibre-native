#pragma once

#include <mln/map/mode.hpp>
#include <mln/map/rendered_feature_properties.hpp>
#include <mln/map/transform_state.hpp>
#include <mln/style/light.hpp>
#include <mln/style/terrain.hpp>
#include <mln/style/image.hpp>
#include <mln/style/source.hpp>
#include <mln/style/layer.hpp>
#include <mln/text/glyph.hpp>
#include <mln/util/chrono.hpp>
#include <mln/util/feature.hpp>
#include <mln/util/geo.hpp>
#include <mln/util/immutable.hpp>

#include <numbers>
#include <optional>
#include <vector>

#include <mapbox/std/weak.hpp>

namespace mln {

class AnnotationManager;
class FileSource;

class UpdateParameters {
public:
    const bool styleLoaded;
    const MapMode mode;
    const float pixelRatio;
    const MapDebugOptions debugOptions;
    const TimePoint timePoint;
    const TransformState transformState;

    const std::string glyphURL;
    std::shared_ptr<FontFaces> fontFaces;
    const bool spriteLoaded;
    const style::TransitionOptions transitionOptions;
    const Immutable<style::Light::Impl> light;
    const std::optional<Immutable<style::Terrain::Impl>> terrain;
    const Immutable<std::vector<Immutable<style::Image::Impl>>> images;
    const Immutable<std::vector<Immutable<style::Source::Impl>>> sources;
    const Immutable<std::vector<Immutable<style::Layer::Impl>>> layers;

    // The style's global state, used by "global-state" expressions.
    const std::shared_ptr<const GlobalStateMap> globalState;

    mapbox::base::WeakPtr<AnnotationManager> annotationManager;
    std::shared_ptr<FileSource> fileSource;

    const uint8_t prefetchZoomDelta;

    // For still image requests, render requested
    const bool stillImageRequest;

    const bool crossSourceCollisions;

    const bool fastPFOREnabled = false;

    const bool captureRenderedFeatures = false;
    const RenderedFeatureProperties renderedFeatureProperties = RenderedFeatureProperties::all();

    double tileLodMinRadius = 3;
    double tileLodScale = 1;
    double tileLodPitchThreshold = (60.0 / 180.0) * std::numbers::pi;
    double tileLodZoomShift = 0;
    TileLodMode tileLodMode = TileLodMode::Default;
    TerrainLoadMode terrainLoadMode = TerrainLoadMode::Quality;
    TerrainSkirtLength terrainSkirtLength = TerrainSkirtLength::Auto;
    uint8_t farDrapeLevels = 0;
    /// 284 FTR-003C Drapes made while the camera moves paint at half their side.
    bool drapesHalvedWhileMoving = false;
    /// 289 FTR-004C A drape a zoom-out reveals while the camera moves is made from its children's.
    bool drapesFromChildrenWhileMoving = false;
    /// 290 FTR-005C While the camera rests, the ground a turn would bring in has its drapes made.
    bool drapesAheadAtRest = false;
    /// 262 The share of the load mode's drape budget the drapes may hold, 1 for all of it.
    double drapeTexelShare = 1.0;
    // Debug: when set, RenderTerrain logs the camera eye's clearance over the terrain
    // (ABOVE-GROUND ...). Off by default; the per-frame elevation sampling is skipped entirely
    // when off, so it has no cost unless explicitly enabled (Map::setDebugAboveGroundLog).
    bool debugAboveGroundLog = false;
    // The center a running camera animation is headed for (Transform::getTransitionTargetCenter):
    // the renderer reports the ground there so the map can ease the center's height to it.
    std::optional<LatLng> transitionTargetCenter;
};

} // namespace mln
