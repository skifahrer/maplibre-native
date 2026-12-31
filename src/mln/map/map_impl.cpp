#include <mln/layermanager/layer_manager.hpp>
#include <mln/map/map_impl.hpp>
#include <mln/math/wrap.hpp>
#include <mln/renderer/terrain_elevation_index.hpp>
#include <mln/renderer/update_parameters.hpp>
#include <mln/storage/file_source.hpp>
#include <mln/style/style_impl.hpp>
#include <mln/util/exception.hpp>
#include <mln/util/logging.hpp>
#include <mln/util/projection.hpp>
#include <mln/util/traits.hpp>
#include <mln/util/action_journal.hpp>
#include <mln/util/action_journal_impl.hpp>
#include <mln/gfx/rendering_stats.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace mln {

#if !defined(NDEBUG)
namespace {
void logStyleDependencies(EventSeverity severity, Event event, const style::Style& style) {
    using Dependency = style::expression::Dependency;
    constexpr auto maskCount = underlying_type(Dependency::MaskCount);
    std::array<std::size_t, maskCount + 1> counts = {0};
    const auto layers = style.getLayers();
    for (const auto& layer : layers) {
        const auto deps = layer->getDependencies();
        if (deps == Dependency::None) {
            counts[0]++;
        } else {
            for (size_t i = 0; i < maskCount; ++i) {
                if (deps & Dependency{1u << i}) {
                    counts[i + 1]++;
                }
            }
        }
    }
    std::ostringstream ss;
    ss << "Style '" << style.getName() << "' has " << layers.size() << " layers:\n";
    ss << "  " << Dependency::None << ": " << counts[0] << "\n";
    for (size_t i = 0; i < maskCount; ++i) {
        if (counts[i + 1]) {
            ss << "  " << Dependency{1u << i} << ": " << counts[i + 1] << "\n";
        }
    }
    Log::Record(severity, event, ss.str());
}
} // namespace
#endif

Map::Impl::Impl(RendererFrontend& frontend_,
                MapObserver& observer_,
                std::shared_ptr<FileSource> fileSource_,
                const MapOptions& mapOptions)
    : observer(observer_),
      rendererFrontend(frontend_),
      transform(*this, mapOptions.constrainMode(), mapOptions.viewportMode()),
      mode(mapOptions.mapMode()),
      pixelRatio(mapOptions.pixelRatio()),
      crossSourceCollisions(mapOptions.crossSourceCollisions()),
      fastPFOREnabled(mapOptions.fastPFOREnabled()),
      fileSource(std::move(fileSource_)),
      style(std::make_unique<style::Style>(fileSource, pixelRatio, frontend_.getThreadPool())),
      annotationManager(*style) {
    transform.setNorthOrientation(mapOptions.northOrientation());
    style->impl->setObserver(this);
    rendererFrontend.setObserver(*this);
    transform.resize(mapOptions.size());
}

Map::Impl::~Impl() {
    // Explicitly reset the RendererFrontend first to ensure it releases
    // All shared resources (AnnotationManager)
    rendererFrontend.reset();
};

void Map::Impl::onCameraWillChange(MapObserver::CameraChangeMode cameraMode) {
    if (anchorStepRunning) {
        return;
    }
    observer.onCameraWillChange(cameraMode);

    if (actionJournal) {
        actionJournal->impl->onCameraWillChange(cameraMode);
    }
}

void Map::Impl::onCameraIsChanging() {
    observer.onCameraIsChanging();

    if (actionJournal) {
        actionJournal->impl->onCameraIsChanging();
    }
}

void Map::Impl::onCameraDidChange(MapObserver::CameraChangeMode cameraMode) {
    if (anchorStepRunning) {
        return;
    }
    anchorUnreported = false;
    observer.onCameraDidChange(cameraMode);

    if (actionJournal) {
        actionJournal->impl->onCameraDidChange(cameraMode);
    }
}

// MARK: - Map::Impl StyleObserver

void Map::Impl::onSourceChanged(style::Source& source) {
    observer.onSourceChanged(source);

    if (actionJournal) {
        actionJournal->impl->onSourceChanged(source);
    }
}

void Map::Impl::onLookChanged() {
    // A move renders every frame; an update here stepped it, and the app, told the camera had
    // changed, set the fog again
    if (mode == MapMode::Continuous && transform.inTransition()) {
        return;
    }
    onUpdate();
}

void Map::Impl::onUpdate() {
    // Ahead of the still-mode return below: a camera the app sets before the next still render
    // has to know that the terrain went (see settleCenterAwaitingSeaLevel).
    noteTerrainRemoval();
    noteTerrainExaggeration();

    // Don't load/render anything in still mode until explicitly requested.
    if (mode != MapMode::Continuous && !stillImageRequest) {
        keepEyeClear();
        return;
    }

    TimePoint timePoint = mode == MapMode::Continuous ? Clock::now() : Clock::time_point::max();

    transform.updateTransitions(timePoint);
    // Every update, a gesture's and a fling's included, before the frame is drawn
    keepEyeClear();

    // A running animation that is not a fling (a pinch's drift, a zoom, a recenter) owns the camera,
    // so the clamp does not jump it (applyCenterClamp); but its eased height ignores the ground under
    // the eye, which a zoom out up a slope runs into. Keep the eye over the ground after every frame,
    // by the ground the map holds for where the eye is now, not the height the renderer last reported
    // for where it was.
    if (centerClampedToGround && !transitionIsFling && transform.inTransition() && terrainElevationIndex &&
        style->impl->getTerrain()) {
        const TransformState& state = transform.getState();
        if (const auto eye = state.getFreeCameraOptions().getLocation()) {
            if (const auto ground = terrainElevationIndex->getElevation(eye->location);
                ground && eye->altitude < *ground + eyeClearanceMeters &&
                transform.liftTransitionCenterAltitude(state.getCenterAltitude() + *ground + eyeClearanceMeters -
                                                       eye->altitude)) {
                centerAwaitingTerrainAnchor = true;
            }
        }
    }

    // Terrain removed: a centre that gestures anchored on it (or the clamp held there) would stay
    // up to kilometres above the now flat map, and pans, tile cover and label placement would
    // all work on that raised plane. Bring it back to sea level, keeping the view - once no
    // transition is running, since one in flight re-applies the altitude it started with.
    if (centerAwaitingSeaLevel && !transform.inTransition()) {
        returnCenterToSeaLevel();
    }

    if (!transform.isGestureInProgress()) {
        gestureHeldCenterAltitude.reset();
        gesturePivotsOnEye = false;
        gestureHeld.reset();
    }

    // The clamp stood aside for a transition or a gesture (applyCenterClamp); now that it is
    // over, put the center on the ground it arrived over: keeping the view after a gesture or its
    // fling, with a plain jump after an animation the app asked for. The reported height outlives
    // a terrain removed during the transition, so only apply it while there is still terrain.
    if (centerAwaitingTerrainAnchor && !transform.inTransition() && !transform.isGestureInProgress()) {
        const bool keepView = centerAnchorKeepsView;
        centerAwaitingTerrainAnchor = false;
        centerAnchorKeepsView = false;
        if (centerClampedToGround && style->impl->getTerrain() && !std::isnan(terrainCenterElevation)) {
            if (keepView) {
                anchorAfterHold();
                // The anchor put the center on the ground it arrived over; the eye may still be
                // under the ground in front of it.
                applyCenterClamp();
            } else {
                clampCenterToTerrain(clampedCenterAltitude());
            }
        }
    }

    std::optional<Immutable<style::Terrain::Impl>> terrainImpl;
    if (auto* terrain = style->impl->getTerrain()) {
        terrainImpl = terrain->impl;
    }

    renderedCenterAltitude = transform.getState().getCenterAltitude();

    TransformState transformState = transform.getState();
    renderedLowestGround = lowestDrawnGround();
    transformState.setLowestGround(renderedLowestGround);

    UpdateParameters params = {.styleLoaded = style->impl->isLoaded(),
                               .mode = mode,
                               .pixelRatio = pixelRatio,
                               .debugOptions = debugOptions,
                               .timePoint = timePoint,
                               .transformState = transformState,
                               .glyphURL = style->impl->getGlyphURL(),
                               .fontFaces = style->impl->getFontFaces(),
                               .spriteLoaded = style->impl->areSpritesLoaded(),
                               .transitionOptions = style->impl->getTransitionOptions(),
                               .light = style->impl->getLight()->impl,
                               .terrain = terrainImpl,
                               .images = style->impl->getImageImpls(),
                               .sources = style->impl->getSourceImpls(),
                               .layers = style->impl->getLayerImpls(),
                               .globalState = style->impl->getGlobalStateShared(),
                               .annotationManager = annotationManager.makeWeakPtr(),
                               .fileSource = fileSource,
                               .prefetchZoomDelta = prefetchZoomDelta,
                               .stillImageRequest = bool(stillImageRequest),
                               .crossSourceCollisions = crossSourceCollisions,
                               .fastPFOREnabled = fastPFOREnabled,
                               .captureRenderedFeatures = captureRenderedFeatures,
                               .renderedFeatureProperties = renderedFeatureProperties,
                               .tileLodMinRadius = tileLodMinRadius,
                               .tileLodScale = tileLodScale,
                               .tileLodPitchThreshold = tileLodPitchThreshold,
                               .tileLodZoomShift = tileLodZoomShift,
                               .tileLodMode = tileLodMode,
                               .terrainLoadMode = terrainLoadMode,
                               .terrainSkirtLength = terrainSkirtLength,
                               .farDrapeLevels = farDrapeLevels,
                               .drapesHalvedWhileMoving = drapesHalvedWhileMoving,
                               .drapesFromChildrenWhileMoving = drapesFromChildrenWhileMoving,
                               .drapesAheadAtRest = drapesAheadAtRest,
                               .drapeTexelShare = drapeTexelShare,
                               .debugAboveGroundLog = debugAboveGroundLog,
                               .transitionTargetCenter = centerClampedToGround && !transitionIsFling
                                                             ? transform.getTransitionTargetCenter()
                                                             : std::nullopt};

    rendererFrontend.update(std::make_shared<UpdateParameters>(std::move(params)));
}

void Map::Impl::onStyleLoading() {
    loading = true;
    rendererFullyLoaded = false;
    observer.onWillStartLoadingMap();

    if (actionJournal) {
        actionJournal->impl->onWillStartLoadingMap();
    }
}

void Map::Impl::onStyleLoaded() {
    if (!cameraMutated) {
        jumpTo(style->getDefaultCamera());
    }
    if (LayerManager::annotationsEnabled) {
        annotationManager.onStyleLoaded();
    }

    observer.onDidFinishLoadingStyle();

    if (actionJournal) {
        actionJournal->impl->onDidFinishLoadingStyle();
    }

#if !defined(NDEBUG)
    logStyleDependencies(EventSeverity::Info, Event::Style, *style);
#endif
}

void Map::Impl::onStyleError(std::exception_ptr error) {
    MapLoadError type;
    std::string description;

    try {
        std::rethrow_exception(error);
    } catch (const mln::util::StyleParseException& e) {
        type = MapLoadError::StyleParseError;
        description = e.what();
    } catch (const mln::util::StyleLoadException& e) {
        type = MapLoadError::StyleLoadError;
        description = e.what();
    } catch (const mln::util::NotFoundException& e) {
        type = MapLoadError::NotFoundError;
        description = e.what();
    } catch (const std::exception& e) {
        type = MapLoadError::UnknownError;
        description = e.what();
    }

    observer.onDidFailLoadingMap(type, description);

    if (actionJournal) {
        actionJournal->impl->onDidFailLoadingMap(type, description);
    }
}

void Map::Impl::onSpriteLoaded(const std::optional<style::Sprite>& sprite) {
    observer.onSpriteLoaded(sprite);

    if (actionJournal) {
        actionJournal->impl->onSpriteLoaded(sprite);
    }
}

void Map::Impl::onSpriteError(const std::optional<style::Sprite>& sprite, std::exception_ptr ex) {
    observer.onSpriteError(sprite, ex);

    if (actionJournal) {
        actionJournal->impl->onSpriteError(sprite, ex);
    }
}

void Map::Impl::onSpriteRequested(const std::optional<style::Sprite>& sprite) {
    observer.onSpriteRequested(sprite);

    if (actionJournal) {
        actionJournal->impl->onSpriteRequested(sprite);
    }
}

// MARK: - Map::Impl RendererObserver

void Map::Impl::onInvalidate() {
    onUpdate();
}

void Map::Impl::onResourceError(std::exception_ptr error) {
    if (mode != MapMode::Continuous && stillImageRequest) {
        auto request = std::move(stillImageRequest);
        request->callback(error);
    }
}

void Map::Impl::onWillStartRenderingFrame() {
    frameCenterAltitude = renderedCenterAltitude;
    frameLowestGround = renderedLowestGround;

    if (mode == MapMode::Continuous) {
        observer.onWillStartRenderingFrame();

        if (actionJournal) {
            actionJournal->impl->onWillStartRenderingFrame();
        }
    }
}

void Map::Impl::onDidFinishRenderingFrame(RenderMode renderMode,
                                          bool needsRepaint,
                                          bool placemenChanged,
                                          std::shared_ptr<gfx::RenderingStats> stats) {
    rendererFullyLoaded = renderMode == RenderMode::Full;
    reportSettledAnchor();

    if (renderingStatsView && style) {
        renderingStatsView->update(*style, *stats);
    }

    if (mode == MapMode::Continuous) {
        const MapObserver::RenderFrameStatus frameStatus{.mode = static_cast<MapObserver::RenderMode>(renderMode),
                                                         .needsRepaint = needsRepaint,
                                                         .placementChanged = placemenChanged,
                                                         .renderingStats = stats};
        observer.onDidFinishRenderingFrame(frameStatus);

        if (actionJournal) {
            actionJournal->impl->onDidFinishRenderingFrame(frameStatus);
        }

        // A step made since the last frame has its report still to come, and idle after it.
        if (needsRepaint || transform.inTransition() || anchorUnreported) {
            onUpdate();
        } else if (rendererFullyLoaded) {
            observer.onDidBecomeIdle();

            if (actionJournal) {
                actionJournal->impl->onDidBecomeIdle();
            }
        }
    } else if (stillImageRequest && rendererFullyLoaded) {
        // A few frames at most: the clamp settles in one, as it ignores changes under half a metre.
        constexpr int maxStillFramesForCenterClamp = 3;
        constexpr double centerMovedMeters = 0.5;
        const bool centerMoved = std::abs(transform.getState().getCenterAltitude() - frameCenterAltitude) >=
                                 centerMovedMeters;
        // The frame was drawn under a far plane that the terrain heights it loaded have since lowered
        const bool groundLowered = lowestDrawnGround() != frameLowestGround;
        if ((centerMoved || groundLowered) && stillFramesForCenterClamp < maxStillFramesForCenterClamp) {
            ++stillFramesForCenterClamp;
            onUpdate();
        } else {
            stillFramesForCenterClamp = 0;
            anchorSteppedThisFrame = false;
            reportSettledAnchor();
            const auto request = std::move(stillImageRequest);
            request->callback(nullptr);
        }
    }

    lastFrameStats = std::move(stats);
}

void Map::Impl::onWillStartRenderingMap() {
    if (mode == MapMode::Continuous) {
        observer.onWillStartRenderingMap();

        if (actionJournal) {
            actionJournal->impl->onWillStartRenderingMap();
        }
    }
}

void Map::Impl::onDidFinishRenderingMap() {
    if (mode == MapMode::Continuous && loading) {
        observer.onDidFinishRenderingMap(MapObserver::RenderMode::Full);

        if (actionJournal) {
            actionJournal->impl->onDidFinishRenderingMap(MapObserver::RenderMode::Full);
        }

        if (loading) {
            loading = false;
            observer.onDidFinishLoadingMap();

            if (actionJournal) {
                actionJournal->impl->onDidFinishLoadingMap();
            }
        }
    }
};

bool Map::Impl::stepCenterKeepingView(double altitudeMeters) {
    if (transform.inTransition()) {
        return setCenterAltitudeKeepingView(altitudeMeters);
    }
    anchorStepRunning = true;
    const bool moved = setCenterAltitudeKeepingView(altitudeMeters);
    anchorStepRunning = false;
    if (moved) {
        anchorSteppedThisFrame = true;
        anchorUnreported = true;
    }
    return moved;
}

void Map::Impl::reportSettledAnchor() {
    if (std::exchange(anchorSteppedThisFrame, false) || !anchorUnreported) {
        return;
    }
    onCameraWillChange(MapObserver::CameraChangeMode::Immediate);
    onCameraDidChange(MapObserver::CameraChangeMode::Immediate);
}

void Map::Impl::anchorAfterHold() {
    centerAwaitingTerrainAnchor = false;
    centerAnchorKeepsView = false;
    if (style->impl->getTerrain() && !std::isnan(terrainCenterElevation) &&
        stepCenterKeepingView(terrainCenterElevation)) {
        onUpdate();
    }
    anchorPassesLeft = 16;
    anchorBracketLow = -std::numeric_limits<double>::infinity();
    anchorBracketHigh = std::numeric_limits<double>::infinity();
}

void Map::Impl::clampSwitchedOn() {
    // The renderer reports the ground only when it changes, so act on its last report now.
    if (!style->impl->getTerrain() || std::isnan(terrainCenterElevation)) {
        return;
    }
    centerAwaitingTerrainAnchor = true;
    centerAnchorKeepsView = true;
    applyCenterClamp();
    onUpdate();
}

void Map::Impl::noteCameraSet(bool fling) {
    anchorPassesLeft = 0;
    centerSettledBesideACliff = false;
    transitionIsFling = fling;
}

void Map::Impl::anchorCenterOnTerrain() {
    if (!style->impl->getTerrain()) {
        return;
    }
    // Onto the ground the line of sight meets. The ground under the center is that ground only
    // where it is flat: on a face steeper than the line of sight, sliding to its height overshoots,
    // in front of the face or behind it, and the next gesture overshoots back.
    if (const auto& index = terrainElevationIndex) {
        const TransformState& state = transform.getState();
        const ScreenCoordinate center = transform.latLngToScreenCoordinate(state.getLatLng(),
                                                                           state.getCenterAltitude());
        const auto elevationAt = [&](const LatLng& latLng) {
            return index->getElevation(latLng);
        };
        if (auto ground = pickTerrainSurface(
                state, center, elevationAt, index->getMaxElevation(), index->getMinElevation())) {
            // The index keys tiles by unwrapped longitude
            ground->unwrapForShortestPath(state.getLatLng());
            if (const auto height = index->getElevation(*ground)) {
                if (setCenterAltitudeKeepingView(*height)) {
                    onUpdate();
                }
                return;
            }
        }
    }
    anchorCenterOnReportedGround();
}

void Map::Impl::anchorCenterOnReportedGround() {
    // The last reported height outlives a removed terrain; the style says whether there is one.
    if (!style->impl->getTerrain() || std::isnan(terrainCenterElevation)) {
        return;
    }
    if (setCenterAltitudeKeepingView(terrainCenterElevation)) {
        onUpdate();
    }
}

double Map::Impl::groundUnderCentre() const {
    if (!style->impl->getTerrain() || std::isnan(terrainCenterElevation)) {
        return 0.0;
    }
    return terrainCenterElevation;
}

double Map::Impl::getSightGroundDistance() const {
    if (std::isnan(sightGround[2])) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const auto eye = transform.getState().getFreeCameraOptions().position;
    if (!eye) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    // Normalized Mercator, in which a metre is 1/(2πR·cos(latitude)) here.
    const double metre = 1.0 / (util::M2PI * util::EARTH_RADIUS_M * std::cos(util::deg2rad(sightGround[0])));
    const LatLng point{sightGround[0], sightGround[1]};
    const Point<double> ground = Projection::project(point, 1.0);
    const double dx = (*eye)[0] - ground.x / util::tileSize_D;
    const double dy = (*eye)[1] - ground.y / util::tileSize_D;
    const double dz = (*eye)[2] - sightGround[2] * metre;
    return std::sqrt(dx * dx + dy * dy + dz * dz) / metre;
}

void Map::Impl::onTerrainSightGroundChanged(double latitude, double longitude, double elevationMeters) {
    sightGround = {{latitude, longitude, elevationMeters}};
}

bool Map::Impl::setCenterAltitudeKeepingView(double altitudeMeters) {
    const TransformState& state = transform.getState();
    const double rise = altitudeMeters - state.getCenterAltitude();
    if (std::abs(rise) < 1.0) {
        return false;
    }
    const CameraOptions camera = transform.getCameraOptions(std::nullopt);
    if (!camera.center || !camera.zoom) {
        return false;
    }
    const double pitch = util::deg2rad(camera.pitch.value_or(0.0));
    // Near grazing, the line of sight runs almost along the plane: the centre would slide off
    // towards the horizon, past a pole close to 90 degrees. gl-js stops at the same angle
    // (_distanceToCenterFromAltElevationPitch).
    if (std::cos(pitch) < 0.1) {
        return false;
    }
    const double bearing = util::deg2rad(camera.bearing.value_or(0.0));
    // In pixels at the current zoom, the unit of the camera-to-centre distance along the line
    // of sight.
    const double metresPerPixel = Projection::getMetersPerPixelAtLatitude(camera.center->latitude(), *camera.zoom);
    const double risePixels = rise / metresPerPixel;
    const double distance = state.getCameraToCenterDistance();
    // Up the line of sight by `rise` (down, for a negative one): rise/cos(pitch) closer to the
    // camera, rise·tan(pitch) nearer it on the ground.
    const double remaining = distance - risePixels / std::cos(pitch);
    if (remaining < distance * 0.05) {
        return false; // the ground is (nearly) at the camera: leave it
    }
    const double shift = risePixels * std::tan(pitch);
    // Towards the camera, which sits opposite the bearing; y grows southwards.
    const double scale = state.getScale();
    const Point<double> center = Projection::project(*camera.center, scale);
    const LatLng anchored = Projection::unproject(
        {center.x - shift * std::sin(bearing), center.y + shift * std::cos(bearing)}, scale);
    const double zoom = *camera.zoom + std::log2(distance / remaining);
    const auto keepingView = CameraOptions().withCenter(anchored).withZoom(zoom).withCenterAltitude(altitudeMeters);

    // The zoom limits, the bounds and the constrain mode cut off whatever part of a move they
    // don't allow, and a move cut short shifts the view (gl-js's moveCenterOntoTerrain undoes one
    // that passes maxZoom). Try it on a copy, and leave the camera alone unless all of it goes
    // through.
    Transform trial(state);
    trial.jumpTo(keepingView);
    const LatLng reached = trial.getLatLng();
    if (std::abs(trial.getZoom() - zoom) > 1e-9 || std::abs(reached.latitude() - anchored.latitude()) > 1e-9 ||
        std::abs(util::wrap(reached.longitude() - anchored.longitude(), -180.0, 180.0)) > 1e-9) {
        return false;
    }
    transform.jumpTo(keepingView);
    return true;
}

bool Map::Impl::looksPastTheGround() const {
    // Where setCenterAltitudeKeepingView gives up: the line of sight barely meets the plane.
    return std::cos(transform.getState().getPitch()) < 0.1;
}

bool Map::Impl::setPitchKeepingEye(double pitchDegrees) {
    const TransformState& state = transform.getState();
    const CameraOptions camera = transform.getCameraOptions(std::nullopt);
    if (!camera.center || !camera.zoom) {
        return false;
    }
    const double from = util::deg2rad(camera.pitch.value_or(0.0));
    const double to = util::deg2rad(pitchDegrees);
    const double bearing = util::deg2rad(camera.bearing.value_or(0.0));
    const double distance = state.getCameraToCenterDistance();
    // The eye is `distance` back along the line of sight: forward on the ground by sin(pitch),
    // up by cos(pitch). Keeping it, the centre moves by the difference of the two sights.
    const double ahead = distance * (std::sin(to) - std::sin(from));
    const double scale = state.getScale();
    const Point<double> center = Projection::project(*camera.center, scale);
    // Forward is along the bearing; y grows southwards.
    const LatLng moved = Projection::unproject(
        {center.x + ahead * std::sin(bearing), center.y - ahead * std::cos(bearing)}, scale);
    // Heights are metres at the centre's latitude, so the moved centre measures them anew.
    const double before = Projection::getMetersPerPixelAtLatitude(camera.center->latitude(), *camera.zoom);
    const double after = Projection::getMetersPerPixelAtLatitude(moved.latitude(), *camera.zoom);
    const double height = state.getCenterAltitude() / before + distance * (std::cos(from) - std::cos(to));
    const auto tilted = CameraOptions().withCenter(moved).withPitch(pitchDegrees).withCenterAltitude(height * after);

    Transform trial(state);
    trial.jumpTo(tilted);
    const LatLng reached = trial.getLatLng();
    if (std::abs(util::rad2deg(trial.getState().getPitch()) - pitchDegrees) > 1e-6 ||
        std::abs(trial.getZoom() - *camera.zoom) > 1e-9 || std::abs(reached.latitude() - moved.latitude()) > 1e-9 ||
        std::abs(util::wrap(reached.longitude() - moved.longitude(), -180.0, 180.0)) > 1e-9) {
        return false;
    }
    transform.jumpTo(tilted);
    gesturePivotsOnEye = transform.isGestureInProgress();
    return true;
}

bool Map::Impl::setBearingKeepingEye(double bearingDegrees) {
    // 333 a flat map has ground under every finger, so the caller turns it round them
    if (!style->impl->getTerrain()) {
        return false;
    }
    return turnAround(bearingDegrees, 0.0);
}

bool Map::Impl::turnAround(double bearingDegrees, double pivotAhead) {
    const TransformState& state = transform.getState();
    const CameraOptions camera = transform.getCameraOptions(std::nullopt);
    if (!camera.center || !camera.zoom) {
        return false;
    }
    const double pitch = util::deg2rad(camera.pitch.value_or(0.0));
    const double from = util::deg2rad(camera.bearing.value_or(0.0));
    const double to = util::deg2rad(bearingDegrees);
    // The eye circles the pivot and the centre, between them on the sight, goes with it.
    const double ahead = state.getCameraToCenterDistance() * std::sin(pitch) - pivotAhead;
    const double scale = state.getScale();
    const Point<double> center = Projection::project(*camera.center, scale);
    const LatLng turned = Projection::unproject(
        {center.x + ahead * (std::sin(to) - std::sin(from)), center.y - ahead * (std::cos(to) - std::cos(from))},
        scale);
    // Heights are metres at the centre's latitude, so the turned centre measures them anew.
    const double before = Projection::getMetersPerPixelAtLatitude(camera.center->latitude(), *camera.zoom);
    const double after = Projection::getMetersPerPixelAtLatitude(turned.latitude(), *camera.zoom);
    const auto aimed = CameraOptions()
                           .withCenter(turned)
                           .withBearing(bearingDegrees)
                           .withCenterAltitude(state.getCenterAltitude() / before * after);

    Transform trial(state);
    trial.jumpTo(aimed);
    const LatLng reached = trial.getLatLng();
    if (std::abs(trial.getZoom() - *camera.zoom) > 1e-9 || std::abs(reached.latitude() - turned.latitude()) > 1e-9 ||
        std::abs(util::wrap(reached.longitude() - turned.longitude(), -180.0, 180.0)) > 1e-9) {
        return false;
    }
    transform.jumpTo(aimed);
    gesturePivotsOnEye = transform.isGestureInProgress();
    return true;
}

void Map::Impl::returnCenterToSeaLevel() {
    centerAwaitingSeaLevel = false;
    // A center the clamp raised onto the ground goes back down where it is: same center, same zoom,
    // the view the style has without terrain, and the one a later terrain clamps from again. Keeping
    // the eye in place would shift the center along the line of sight and zoom out, and a terrain
    // added again would anchor on different ground.
    if (centerClampedToGround) {
        if (transform.getState().getCenterAltitude() != 0.0) {
            transform.jumpTo(CameraOptions().withCenterAltitude(0.0));
        }
        return;
    }
    // Where the limits refuse the move that keeps the view, keep the centre and zoom instead, as
    // gl-js does (applyTerrainChange), rather than leave the centre up in the air.
    if (!setCenterAltitudeKeepingView(0.0) && transform.getState().getCenterAltitude() != 0.0) {
        transform.jumpTo(CameraOptions().withCenterAltitude(0.0));
    }
}

void Map::Impl::noteTerrainRemoval() {
    const bool hasTerrain = style->impl->getTerrain() != nullptr;
    if (hadTerrain && !hasTerrain) {
        centerAwaitingSeaLevel = true;
    } else if (hasTerrain) {
        centerAwaitingSeaLevel = false;
    }
    hadTerrain = hasTerrain;
}

std::shared_ptr<const TerrainElevationIndex> Map::Impl::asHighAsTheStyle(
    std::shared_ptr<const TerrainElevationIndex> index) const {
    const auto* terrain = style->impl->getTerrain();
    if (!index || !terrain || terrain->getExaggeration() == index->getExaggeration()) {
        return index;
    }
    return std::make_shared<const TerrainElevationIndex>(
        index->getTiles(), terrain->getExaggeration(), index->getPlane(), index->getMeshTiles());
}

void Map::Impl::noteTerrainExaggeration() {
    if (auto grown = asHighAsTheStyle(terrainElevationIndex); grown != terrainElevationIndex) {
        onTerrainElevationIndexChanged(std::move(grown));
    }
}

void Map::Impl::settleCenterAwaitingSeaLevel() {
    // A return still waiting, for a transition or for a still render, would move the camera the
    // app is about to set instead of the one it replaces. The transition would give way to that
    // camera anyway.
    noteTerrainRemoval();
    if (centerAwaitingSeaLevel) {
        transform.cancelTransitions();
        returnCenterToSeaLevel();
    }
}

void Map::Impl::onTerrainElevationIndexChanged(std::shared_ptr<const TerrainElevationIndex> index) {
    const double lowestBefore = lowestDrawnGround();
    // One drawn before the last change would take the camera back for a frame
    terrainElevationIndex = asHighAsTheStyle(std::move(index));
    // The far plane reaches down to the new lowest ground in the next frame
    if (lowestDrawnGround() != lowestBefore) {
        onUpdate();
    }
    const double exaggeration = terrainElevationIndex ? terrainElevationIndex->getExaggeration() : 0.0;
    if (exaggeration == heldExaggeration) {
        return;
    }
    const bool kept = transform.isGestureInProgress() ? keepHeldCenterOnItsGround(heldExaggeration, exaggeration)
                                                      : keepEasedCenterOnItsGround(heldExaggeration, exaggeration);
    if (kept) {
        heldExaggeration = exaggeration;
    }
}

bool Map::Impl::keepEasedCenterOnItsGround(double before, double after) {
    const auto headedFor = transform.getTransitionTargetCenter();
    const auto target = transform.getTransitionTargetCenterAltitude();
    if (!centerClampedToGround || transitionIsFling || !headedFor || !target) {
        return true;
    }
    if (before > 0.0) {
        const double growth = after / before;
        transform.moveTransitionCenterAltitude(transform.getState().getCenterAltitude() * growth, *target * growth);
        return true;
    }
    if (!terrainElevationIndex) {
        return true;
    }
    const auto ground = terrainElevationIndex->getElevation(transform.getState().getLatLng());
    if (!ground) {
        return false; // no DEM under the centre yet: try again with the next index
    }
    transform.moveTransitionCenterAltitude(*ground, terrainElevationIndex->getElevation(*headedFor).value_or(*ground));
    return true;
}

bool Map::Impl::keepHeldCenterOnItsGround(double before, double after) {
    const double held = gestureHeldCenterAltitude.value_or(transform.getState().getCenterAltitude());
    double grown = 0.0;
    if (before > 0.0) {
        grown = held / before * after;
    } else if (!terrainElevationIndex) {
        return true;
    } else if (const auto ground = terrainElevationIndex->getElevation(transform.getState().getLatLng())) {
        grown = *ground;
    } else {
        return false; // no DEM under the centre yet: try again with the next index
    }
    gestureHeldCenterAltitude = grown;
    transform.jumpTo(CameraOptions().withCenterAltitude(std::max(grown, eyeClearCenterAltitude())));
    onUpdate();
    return true;
}

double Map::Impl::lowestDrawnGround() const {
    if (!style->impl->getTerrain() || !terrainElevationIndex) {
        return 0.0;
    }
    return std::min(terrainElevationIndex->getLowestDrawnElevation().value_or(0.0), 0.0);
}

double Map::Impl::eyeClearCenterAltitude() const {
    // From the heights the map holds, round the eye and ahead of it, not the last frame's report
    if (const auto eye = transform.getState().getFreeCameraOptions().getLocation()) {
        if (const double lift = liftToClear(*eye); std::isfinite(lift)) {
            return transform.getState().getCenterAltitude() + lift;
        }
    }
    if (std::isnan(terrainEyeElevation)) {
        return -std::numeric_limits<double>::infinity();
    }
    // The eye sits this far above the center's height, along the line of sight.
    const TransformState& state = transform.getState();
    const double metresPerPixel = Projection::getMetersPerPixelAtLatitude(state.getLatLng().latitude(),
                                                                          state.getZoom());
    const double eyeAboveCenter = state.getCameraToCenterDistance() * metresPerPixel * std::cos(state.getPitch());
    return terrainEyeElevation + eyeClearanceMeters - eyeAboveCenter;
}

double Map::Impl::clampedCenterAltitude() const {
    return std::max(terrainCenterElevation, eyeClearCenterAltitude());
}

void Map::Impl::applyCenterClamp() {
    // A running transition (an animated recenter, a fling) owns the camera: the jump below
    // would cancel it, and across relief the height changes every frame, so the move stopped
    // within a few kilometres of where it started. Let it finish; onUpdate applies the latest
    // height once it has.
    if (transform.inTransition()) {
        centerAwaitingTerrainAnchor = true;
        centerSettledBesideACliff = false;
        // A fling towards rising ground can carry the eye under it. As gl-js keeps the camera
        // above the terrain during an animation, lift it; the jump ends the fling at the slope.
        if (transitionIsFling) {
            centerAnchorKeepsView = true;
            if (eyeClearCenterAltitude() > transform.getState().getCenterAltitude() + 0.5) {
                transform.jumpTo(CameraOptions().withCenterAltitude(eyeClearCenterAltitude()));
                onUpdate();
            }
        }
        return;
    }
    double target = 0.0;
    if (transform.isGestureInProgress()) {
        // A gesture keeps the camera at the height it started at, as gl-js's elevationFreeze
        // does: following the ground under the center would move the camera up and down with
        // every ridge and valley the drag passes. Only the eye clearance lifts it, and only as
        // far as the ground under the eye needs. The gesture's end anchors the center on the
        // ground keeping the view (onUpdate), as gl-js's recalculateZoomAndCenter does.
        // A gesture holding a point keeps clear along its ray, so the point stays put
        if (gestureHeld) {
            centerAwaitingTerrainAnchor = true;
            centerAnchorKeepsView = true;
            keepEyeClear();
            return;
        }
        if (!gestureHeldCenterAltitude) {
            gestureHeldCenterAltitude = transform.getState().getCenterAltitude();
        }
        centerAwaitingTerrainAnchor = true;
        centerAnchorKeepsView = true;
        anchorPassesLeft = 0;
        centerSettledBesideACliff = false;
        target = std::max(*gestureHeldCenterAltitude, eyeClearCenterAltitude());
        // A tilt that keeps the eye (setPitchKeepingEye) moves the centre itself; hold that.
        if (gesturePivotsOnEye) {
            gestureHeldCenterAltitude = transform.getState().getCenterAltitude();
            target = std::max(*gestureHeldCenterAltitude, eyeClearCenterAltitude());
        }
    } else {
        // The eye's height can be reported before the center's.
        if (std::isnan(terrainCenterElevation)) {
            return;
        }
        // A ground report can arrive before the update that follows the end of a gesture or a
        // fling: anchor first, so the passes below handle it rather than a plain jump.
        if (centerAwaitingTerrainAnchor && centerAnchorKeepsView) {
            anchorAfterHold();
        }
        // Looking along or above the ground, the centre is in the air where the eye put it.
        if (looksPastTheGround()) {
            anchorPassesLeft = 0;
            target = std::max(transform.getState().getCenterAltitude(), eyeClearCenterAltitude());
            if (clampCenterToTerrain(target)) {
                onUpdate();
            }
            return;
        }
        target = clampedCenterAltitude();
        if (centerSettledBesideACliff && target == terrainCenterElevation) {
            return;
        }
        // Right after an anchor, a center that is off the ground it looks at slides along the line
        // of sight onto it, keeping the camera; only the eye clearance moves the camera. Ground
        // above the center means the line of sight meets it higher up, nearer the camera; ground
        // below, lower down. Once both sides are known the next height is the middle of them.
        const double current = transform.getState().getCenterAltitude();
        if (anchorPassesLeft > 0 && target == terrainCenterElevation && std::abs(current - target) >= 0.5) {
            --anchorPassesLeft;
            if (target > current) {
                anchorBracketLow = std::max(anchorBracketLow, current);
            } else {
                anchorBracketHigh = std::min(anchorBracketHigh, current);
            }
            const bool bracketed = std::isfinite(anchorBracketLow) && std::isfinite(anchorBracketHigh);
            if (bracketed && anchorBracketHigh - anchorBracketLow < 1.0) {
                // The line of sight meets the ground within a meter of here, at a cliff in the data
                // the height under the center jumps across: leave the center where it is.
                anchorPassesLeft = 0;
                centerSettledBesideACliff = true;
                return;
            }
            const double next = bracketed ? (anchorBracketLow + anchorBracketHigh) / 2 : target;
            if (stepCenterKeepingView(next)) {
                onUpdate();
                return;
            }
            // A step too small to take inside a bracket, or one the line of sight cannot make (at a
            // steep pitch close to the ground it meets the ground almost at the camera): moving the
            // camera instead is the jump the hold was meant to remove. Leave the center; only the
            // eye clearance moves the camera.
            anchorPassesLeft = 0;
            centerSettledBesideACliff = true;
            return;
        }
    }
    if (clampCenterToTerrain(target)) {
        onUpdate();
    }
}

void Map::Impl::onTerrainCenterElevationChanged(double elevationMeters) {
    terrainCenterElevation = elevationMeters;
    if (!centerClampedToGround) {
        return;
    }
    applyCenterClamp();
}

void Map::Impl::onTerrainTransitionTargetElevationChanged(double elevationMeters) {
    // A camera animation the app asked for (a recenter, a flight) eases the center's height to the
    // ground it is headed for, as gl-js does. Without it the animation kept the height it left,
    // and the clamp jumped the center, and the camera with it, onto the ground when it ended.
    if (!centerClampedToGround || transitionIsFling || !transform.inTransition()) {
        return;
    }
    transform.retargetTransitionCenterAltitude(elevationMeters);
}

void Map::Impl::onTerrainEyeElevationChanged(double elevationMeters) {
    terrainEyeElevation = elevationMeters;
    if (!centerClampedToGround) {
        return;
    }
    applyCenterClamp();
}

bool Map::Impl::clampCenterToTerrain(double elevationMeters) {
    // Sub-metre differences are the terrain cover shifting under a camera that just moved,
    // not the ground actually changing height; acting on them would chase itself.
    constexpr double minimumChangeMeters = 0.5;
    if (std::abs(transform.getState().getCenterAltitude() - elevationMeters) < minimumChangeMeters) {
        return false;
    }
    // Raising the centre onto the terrain moves the orbit plane, not the centre's lng/lat,
    // so this settles rather than feeding back into the next frame's sample.
    transform.jumpTo(CameraOptions().withCenterAltitude(elevationMeters));
    return true;
}

void Map::Impl::jumpTo(const CameraOptions& camera) {
    cameraMutated = true;
    noteCameraSet();
    settleCenterAwaitingSeaLevel();
    transform.jumpTo(camera);
    onUpdate();
}

bool Map::Impl::isRenderingStatsViewEnabled() const {
    return !!renderingStatsView;
}

void Map::Impl::enableRenderingStatsView(bool value) {
    if (value) {
        if (!renderingStatsView) {
            renderingStatsView = std::make_unique<gfx::RenderingStatsView>();
            if (style) {
                renderingStatsView->create(*style);
            }
        }
    } else {
        if (renderingStatsView) {
            if (style) {
                renderingStatsView->destroy(*style);
            }
            renderingStatsView = nullptr;
        }
    }
}

void Map::Impl::onStyleImageMissing(const std::string& id, const std::function<void()>& done) {
    if (!style->getImage(id)) {
        observer.onStyleImageMissing(id);

        if (actionJournal) {
            actionJournal->impl->onStyleImageMissing(id);
        }
    }

    done();
    onUpdate();
}

void Map::Impl::onRemoveUnusedStyleImages(const std::vector<std::string>& unusedImageIDs) {
    for (const auto& unusedImageID : unusedImageIDs) {
        if (observer.onCanRemoveUnusedStyleImage(unusedImageID)) {
            style->removeImage(unusedImageID);
        }
    }
}

void Map::Impl::onRegisterShaders(gfx::ShaderRegistry& registry) {
    observer.onRegisterShaders(registry);

    if (actionJournal) {
        actionJournal->impl->onRegisterShaders(registry);
    }
}

void Map::Impl::onPreCompileShader(shaders::BuiltIn shaderID,
                                   gfx::Backend::Type type,
                                   const std::string& additionalDefines) {
    observer.onPreCompileShader(shaderID, type, additionalDefines);

    if (actionJournal) {
        actionJournal->impl->onPreCompileShader(shaderID, type, additionalDefines);
    }
}

void Map::Impl::onPostCompileShader(shaders::BuiltIn shaderID,
                                    gfx::Backend::Type type,
                                    const std::string& additionalDefines) {
    observer.onPostCompileShader(shaderID, type, additionalDefines);

    if (actionJournal) {
        actionJournal->impl->onPostCompileShader(shaderID, type, additionalDefines);
    }
}

void Map::Impl::onShaderCompileFailed(shaders::BuiltIn shaderID,
                                      gfx::Backend::Type type,
                                      const std::string& additionalDefines) {
    observer.onShaderCompileFailed(shaderID, type, additionalDefines);

    if (actionJournal) {
        actionJournal->impl->onShaderCompileFailed(shaderID, type, additionalDefines);
    }
}

void Map::Impl::onGlyphsLoaded(const FontStack& fontStack, const GlyphRange& ranges) {
    observer.onGlyphsLoaded(fontStack, ranges);

    if (actionJournal) {
        actionJournal->impl->onGlyphsLoaded(fontStack, ranges);
    }
}

void Map::Impl::onGlyphsError(const FontStack& fontStack, const GlyphRange& ranges, std::exception_ptr ex) {
    observer.onGlyphsError(fontStack, ranges, ex);

    if (actionJournal) {
        actionJournal->impl->onGlyphsError(fontStack, ranges, ex);
    }
}

void Map::Impl::onGlyphsRequested(const FontStack& fontStack, const GlyphRange& ranges) {
    observer.onGlyphsRequested(fontStack, ranges);

    if (actionJournal) {
        actionJournal->impl->onGlyphsRequested(fontStack, ranges);
    }
}

void Map::Impl::onTileAction(TileOperation op, const OverscaledTileID& id, const std::string& sourceID) {
    observer.onTileAction(op, id, sourceID);

    if (actionJournal) {
        actionJournal->impl->onTileAction(op, id, sourceID);
    }
}

void Map::Impl::onRenderError(std::exception_ptr error) {
    mln::Log::Error(mln::Event::Render, "Render error: " + util::toString(error));

    observer.onRenderError(error);

    if (actionJournal) {
        actionJournal->impl->onRenderError(error);
    }
}

void Map::Impl::onSymbolError(const std::string& message) {
    observer.onSymbolError(message);

    if (actionJournal) {
        actionJournal->impl->onSymbolError(message);
    }
}

} // namespace mln
