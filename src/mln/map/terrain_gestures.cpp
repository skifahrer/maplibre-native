#include <mln/map/gesture_glide.hpp>
#include <mln/map/map_impl.hpp>
#include <mln/math/wrap.hpp>
#include <mln/renderer/terrain_elevation_index.hpp>
#include <mln/style/style_impl.hpp>
#include <mln/util/constants.hpp>
#include <mln/util/projection.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace mln {

namespace {

// Normalized Mercator, 0 to 1 across the world, the unit the eye's position is in.
Point<double> world(const LatLng& at) {
    return Projection::project(at, 1.0) / util::tileSize_D;
}

LatLng fromWorld(const Point<double>& at) {
    return Projection::unproject(at * util::tileSize_D, 1.0);
}

double metresPerWorld(double latitude) {
    return util::M2PI * util::EARTH_RADIUS_M * std::cos(util::deg2rad(latitude));
}

// Where the eye is, its height as the renderer draws heights: in metres at the centre's latitude.
std::optional<LatLngAltitude> eyeOf(const TransformState& state) {
    auto eye = state.getFreeCameraOptions().getLocation();
    if (eye) {
        // Read at the eye's own latitude it is a little off, which many small steps add up
        eye->altitude *= metresPerWorld(state.getLatLng().latitude()) / metresPerWorld(eye->location.latitude());
    }
    return eye;
}

// The shortest way from `from` to `to`, across the antimeridian where that is shorter.
Point<double> worldStep(const LatLng& from, const LatLng& to) {
    Point<double> step = world(to) - world(from);
    step.x = util::wrap(step.x, -0.5, 0.5);
    return step;
}

ScreenCoordinate flippedY(const TransformState& state, const ScreenCoordinate& pixel) {
    return {pixel.x, state.getSize().height - pixel.y};
}

bool sameCentre(const LatLng& a, const LatLng& b) {
    return std::abs(a.latitude() - b.latitude()) < 1e-9 &&
           std::abs(util::wrap(a.longitude() - b.longitude(), -180.0, 180.0)) < 1e-9;
}

// The fastest flick a glide starts from, px/s: past it the ground runs off before it is drawn.
constexpr double flingMaxSpeed = 3000.0;
// Tilted, a pixel covers more ground than straight down from the eye's height; towards the horizon
// without end, so a glide takes this many times as much at most.
constexpr double flingTiltReach = 2.5;
// Cesium's maximumMovementRatio: the share of the window a frame's move may take.
constexpr double panFrameShare = 0.1;
// How far from where the eye was the renderer's report of the ground under it is trusted.
constexpr double reportReach = 200.0;
// Metres round a held point: past the widest mesh cell that stands on an edge of the ground.
constexpr double edgeReach = 400.0;

} // namespace

std::optional<LatLng> Map::Impl::groundUnderPixel(const TransformState& state,
                                                  const ScreenCoordinate& pixel,
                                                  double elevation) const {
    const ScreenCoordinate flipped = flippedY(state, pixel);
    const auto eye = state.getFreeCameraOptions().getLocation();
    if (!eye || eye->altitude <= elevation || !state.screenRayDescends(flipped)) {
        return std::nullopt;
    }
    return state.screenCoordinateToLatLng(flipped, elevation, LatLng::Unwrapped);
}

bool Map::Impl::groundEndsAt(const LatLng& at) const {
    const Point<double> here = world(at);
    const double reach = edgeReach / metresPerWorld(at.latitude());
    for (int step = 0; step < 8; ++step) {
        const double angle = step * std::numbers::pi / 4;
        const auto ground = terrainElevationIndex->getElevation(
            fromWorld(here + Point<double>{std::cos(angle), std::sin(angle)} * reach));
        // Sea level is what the terrain draws where its heights hold no ground
        if (!ground || *ground == 0.0) {
            return true;
        }
    }
    return false;
}

TerrainPoint Map::Impl::onTheGround(const TerrainPoint& point) const {
    // Relief grown since the pick, a share of its height, moves the point with its ground; on a
    // steep face the picked height, where the ray met it, is the one the finger saw
    if (terrainElevationIndex) {
        if (const auto elevation = terrainElevationIndex->getElevation(point.latLng);
            elevation && std::abs(*elevation - point.elevation) > std::max(2.0, 0.05 * std::abs(point.elevation)) &&
            !groundEndsAt(point.latLng)) {
            return {.latLng = point.latLng, .elevation = *elevation};
        }
    }
    return point;
}

bool Map::Impl::panHoldingTerrainPoint(const TerrainPoint& held, const ScreenCoordinate& pixel) {
    const TerrainPoint point = onTheGround(held);
    gestureHeld.emplace(point, pixel);
    const TransformState& state = transform.getState();
    // A tenth of the view, at the ground scale under the finger: past it the finger flew
    double frameLimit = std::numeric_limits<double>::infinity();
    const auto here = groundUnderPixel(state, pixel, point.elevation);
    const auto below = groundUnderPixel(state, {pixel.x, pixel.y + 1}, point.elevation);
    if (here && below) {
        const Point<double> step = worldStep(*here, *below);
        frameLimit = panFrameShare * std::max(state.getSize().width, state.getSize().height) *
                     std::hypot(step.x, step.y) * metresPerWorld(point.latLng.latitude());
    }

    Transform trial(state);
    std::optional<CameraOptions> moved;
    // The renderer's heights are metres at the centre's latitude, so a move refines in passes.
    for (int pass = 0; pass < 3; ++pass) {
        const TransformState& now = trial.getState();
        const auto under = groundUnderPixel(now, pixel, point.elevation);
        if (!under) {
            return false;
        }
        Point<double> shift = worldStep(*under, point.latLng);
        const double metres = std::hypot(shift.x, shift.y) * metresPerWorld(point.latLng.latitude());
        const bool capped = pass == 0 && metres > frameLimit;
        if (capped) {
            shift = shift * (frameLimit / metres);
        }
        if (metres < 0.01) {
            break;
        }
        const LatLng centre = now.getLatLng(LatLng::Unwrapped);
        const LatLng target = fromWorld(world(centre) + shift);
        const double before = Projection::getMetersPerPixelAtLatitude(centre.latitude(), now.getZoom());
        const double after = Projection::getMetersPerPixelAtLatitude(target.latitude(), now.getZoom());
        const auto camera = CameraOptions().withCenter(target).withCenterAltitude(now.getCenterAltitude() / before *
                                                                                  after);
        trial.jumpTo(camera);
        if (!sameCentre(trial.getLatLng(LatLng::Unwrapped), target)) {
            return false; // the bounds or the constrain mode cut it short
        }
        moved = trial.getCameraOptions(std::nullopt);
        if (capped) {
            break;
        }
    }
    if (!moved) {
        return true; // already under the finger
    }
    transform.jumpTo(
        CameraOptions().withCenter(moved->center).withCenterAltitude(trial.getState().getCenterAltitude()));
    // Slid level into a slope, the eye backs off up the finger's ray rather than rising past it
    const auto eye = transform.getState().getFreeCameraOptions().getLocation();
    if (centerClampedToGround && eye && liftToClear(*eye) >= 0.01) {
        if (const auto view = clearOfTheGround(point,
                                               pixel,
                                               cameraSeeing(point, pixel, eyeDistanceTo(point), CameraOptions()),
                                               CameraOptions(),
                                               false)) {
            takePivotView(*view);
        }
    }
    return true;
}

bool Map::Impl::flingHoldingTerrainPoint(const TerrainPoint& held,
                                         const ScreenCoordinate& pixel,
                                         const ScreenCoordinate& velocity) {
    const TerrainPoint point = onTheGround(held);
    const double speedIn = std::hypot(velocity.x, velocity.y);
    if (!(speedIn > 0)) {
        return false;
    }
    const auto glide = GestureGlide::afterPan(std::min(speedIn, flingMaxSpeed));
    const double pixels = glide.distance();
    const ScreenCoordinate along{velocity.x / speedIn, velocity.y / speedIn};

    const TransformState& state = transform.getState();
    const auto eye = state.getFreeCameraOptions().getLocation();
    if (!eye) {
        return false;
    }
    // A flat map seen from the eye's height covers this much ground per pixel under it, by which
    // a finger over the sky is measured.
    double ground = point.elevation;
    if (terrainElevationIndex) {
        ground = terrainElevationIndex->getElevation(eye->location).value_or(ground);
    }
    const double eyeHeight = eye->altitude - ground;
    if (!(eyeHeight > 0)) {
        return false;
    }
    double perPixel = eyeHeight / state.getCameraToCenterDistance();

    // Along the ground the finger held; where the next pixel looks past it, the flat map's way.
    const LatLng centre = state.getLatLng(LatLng::Unwrapped);
    const double bearing = -state.getBearing(); // the state turns the other way
    Point<double> heading{along.x * std::cos(bearing) - along.y * std::sin(bearing),
                          along.x * std::sin(bearing) + along.y * std::cos(bearing)};
    const auto from = groundUnderPixel(state, pixel, point.elevation);
    const auto to = groundUnderPixel(state, {pixel.x + along.x, pixel.y + along.y}, point.elevation);
    if (from && to) {
        const Point<double> step = worldStep(*from, *to);
        const double length = std::hypot(step.x, step.y);
        if (length > 0) {
            heading = step / length;
            perPixel = std::min(perPixel * flingTiltReach, length * metresPerWorld(point.latLng.latitude()));
        }
    }
    const double metres = pixels * perPixel;
    const LatLng target = fromWorld(world(centre) - heading * (metres / metresPerWorld(centre.latitude())));

    AnimationOptions animation(std::chrono::duration_cast<Duration>(std::chrono::duration<double>(glide.duration())));
    animation.easing.emplace(GestureGlide::afterPanEasing(speedIn));
    noteCameraSet(true);
    transform.easeTo(CameraOptions().withCenter(target), animation);
    return true;
}

std::optional<TerrainPoint> Map::Impl::pickGesturePivot(const ScreenCoordinate& midpoint) const {
    if (!terrainElevationIndex || !style->impl->getTerrain()) {
        return std::nullopt;
    }
    const TransformState& state = transform.getState();
    const auto pick = [&](const ScreenCoordinate& pixel) {
        return mln::pickTerrainPoint(
            state,
            pixel,
            [&](const LatLng& latLng) { return terrainElevationIndex->getElevation(latLng); },
            terrainElevationIndex->getMaxElevation(),
            terrainElevationIndex->getMinElevation());
    };
    if (auto under = pick(midpoint)) {
        return under;
    }
    return pick({state.getSize().width / 2.0, state.getSize().height / 2.0});
}

double Map::Impl::clearanceMeters() const {
    // The near plane sits a pixel ahead of the eye (TransformState::getProjMatrix)
    const TransformState& state = transform.getState();
    return std::max(eyeClearanceMeters,
                    Projection::getMetersPerPixelAtLatitude(state.getLatLng().latitude(), state.getZoom()));
}

double Map::Impl::eyeDistanceTo(const TerrainPoint& point) const {
    const auto eye = eyeOf(transform.getState());
    if (!eye) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const Point<double> run = worldStep(eye->location, point.latLng) * metresPerWorld(point.latLng.latitude());
    return std::hypot(run.x, run.y, eye->altitude - point.elevation);
}

std::optional<Map::Impl::PivotView> Map::Impl::cameraSeeing(const TerrainPoint& pivot,
                                                            const ScreenCoordinate& pixel,
                                                            double distance,
                                                            const CameraOptions& turn) const {
    Transform trial(transform.getState());
    trial.jumpTo(turn);
    if (turn.pitch && std::abs(util::rad2deg(trial.getState().getPitch()) - *turn.pitch) > 1e-6) {
        return std::nullopt; // the pitch limits cut it short
    }
    const double metres = metresPerWorld(pivot.latLng.latitude());
    // The renderer's heights are metres at the centre's latitude, so the move refines in passes.
    for (int pass = 0; pass < 6; ++pass) {
        const TransformState& now = trial.getState();
        const auto eye = eyeOf(now);
        const auto under = groundUnderPixel(now, pixel, pivot.elevation);
        if (!eye || !under) {
            return std::nullopt;
        }
        // The pixel's ray from the eye to the pivot's height, in metres east, south and up
        const Point<double> run = worldStep(eye->location, *under) * metres;
        const double drop = eye->altitude - pivot.elevation;
        const double length = std::hypot(run.x, run.y, drop);
        const Point<double> toPivot = worldStep(eye->location, pivot.latLng) * metres;
        // Where the eye goes to see the pivot down that ray at `distance`, from where it is
        const Point<double> shift = toPivot - run * (distance / length);
        const double lift = pivot.elevation + drop * distance / length - eye->altitude;
        if (std::hypot(shift.x, shift.y, lift) < 1e-4 * distance) {
            break;
        }
        // The centre goes on the pivot's height, which the eye is always above, down the line of sight
        const double pitch = now.getPitch();
        if (std::cos(pitch) < 0.02) {
            return std::nullopt;
        }
        const double height = eye->altitude + lift - pivot.elevation;
        const double sight = height / std::cos(pitch);
        if (!(sight > 0)) {
            return std::nullopt;
        }
        const double bearing = -now.getBearing(); // the state turns the other way
        const Point<double> forward{std::sin(bearing), -std::cos(bearing)};
        const Point<double> eyeAfter = world(eye->location) + shift / metres;
        const double drawn = metresPerWorld(now.getLatLng().latitude());
        const LatLng target = fromWorld(eyeAfter + forward * (sight * std::sin(pitch) / drawn));
        const double zoom = now.getZoom() +
                            std::log2(now.getCameraToCenterDistance() *
                                      Projection::getMetersPerPixelAtLatitude(target.latitude(), now.getZoom()) /
                                      sight);
        trial.jumpTo(CameraOptions().withCenter(target).withZoom(zoom).withCenterAltitude(pivot.elevation));
        if (std::abs(trial.getZoom() - zoom) > 1e-9 || !sameCentre(trial.getLatLng(LatLng::Unwrapped), target)) {
            return std::nullopt; // the zoom limits, the bounds or the constrain mode cut it short
        }
    }
    const auto eye = eyeOf(trial.getState());
    if (!eye) {
        return std::nullopt;
    }
    return PivotView{.camera = trial.getCameraOptions(std::nullopt), .eye = *eye};
}

void Map::Impl::takePivotView(const PivotView& view) {
    transform.jumpTo(view.camera);
    // The move set the centre's height; the gesture's hold keeps it
    gesturePivotsOnEye = transform.isGestureInProgress();
}

bool Map::Impl::turnAroundTerrainPoint(const TerrainPoint& held, const ScreenCoordinate& pixel, double bearingDegrees) {
    const TerrainPoint pivot = onTheGround(held);
    gestureHeld.emplace(pivot, pixel);
    const auto turn = CameraOptions().withBearing(bearingDegrees);
    const auto view = clearOfTheGround(pivot, pixel, cameraSeeing(pivot, pixel, eyeDistanceTo(pivot), turn), turn);
    if (!view) {
        return false;
    }
    takePivotView(*view);
    return true;
}

bool Map::Impl::zoomAroundTerrainPoint(const TerrainPoint& held, const ScreenCoordinate& pixel, double factor) {
    if (!(factor > 0) || !std::isfinite(factor)) {
        return false;
    }
    const TerrainPoint pivot = onTheGround(held);
    gestureHeld.emplace(pivot, pixel);
    const double distance = eyeDistanceTo(pivot);
    double target = distance / factor;
    // Zooming in stops at the clearance, or where it already is inside it
    if (factor > 1) {
        target = std::max(target, std::min(distance, clearanceMeters()));
    }
    const auto view = clearOfTheGround(pivot, pixel, cameraSeeing(pivot, pixel, target, {}), {});
    if (!view) {
        return false;
    }
    takePivotView(*view);
    return true;
}

bool Map::Impl::pitchAroundTerrainPoint(const TerrainPoint& held, const ScreenCoordinate& pixel, double pitchDegrees) {
    const TerrainPoint pivot = onTheGround(held);
    gestureHeld.emplace(pivot, pixel);
    const auto view = cameraSeeing(pivot, pixel, eyeDistanceTo(pivot), CameraOptions().withPitch(pitchDegrees));
    // Orbiting down to the clearance, the head tips back instead, as GL JS lowers into terrain
    if (view && liftToClear(view->eye) >= 0.01 && pitchDegrees > util::rad2deg(transform.getState().getPitch())) {
        return setPitchKeepingEye(pitchDegrees);
    }
    if (!view) {
        return setPitchKeepingEye(pitchDegrees);
    }
    takePivotView(*view);
    return true;
}

double Map::Impl::liftToClear(const LatLngAltitude& eye) const {
    if (!terrainElevationIndex || !style->impl->getTerrain()) {
        return -std::numeric_limits<double>::infinity();
    }
    // The ground kept out of a ball round the eye as wide as the clearance: under it, and ahead
    // of it out to the near plane, from the heights the map holds, not the last frame's report
    const double clearance = clearanceMeters();
    const double metres = metresPerWorld(eye.location.latitude());
    const auto reported = transform.getState().getFreeCameraOptions().getLocation();
    const std::optional<LatLng> reportedEye = reported ? std::optional<LatLng>(reported->location) : std::nullopt;
    const auto metresBetween = [&](const LatLng& a, const LatLng& b) {
        const Point<double> step = worldStep(a, b) * metres;
        return std::hypot(step.x, step.y);
    };
    const Point<double> at = world(eye.location);
    double lift = -std::numeric_limits<double>::infinity();
    for (const double share : {0.0, 1.0 / 3, 2.0 / 3, 1.0}) {
        const double reach = clearance * share;
        const double above = std::sqrt(clearance * clearance - reach * reach);
        for (int turn = 0; turn < (share > 0 ? 8 : 1); ++turn) {
            const double angle = turn * std::numbers::pi / 4;
            const LatLng probe = fromWorld(at + Point<double>{std::cos(angle), std::sin(angle)} * (reach / metres));
            auto ground = terrainElevationIndex->getElevation(probe);
            // Steeply tilted, the ground under the eye is not drawn: the renderer still reports
            // it, for where the eye last was, so only for an eye near there
            if (!ground && share == 0.0 && !std::isnan(terrainEyeElevation) && reportedEye &&
                metresBetween(*reportedEye, eye.location) < reportReach) {
                ground = terrainEyeElevation;
            }
            if (ground) {
                lift = std::max(lift, *ground + above - eye.altitude);
            }
        }
    }
    // Looking ahead: where the eye is heading the ground stays a whole clearance below it
    const double heading = -transform.getState().getBearing(); // the state turns the other way
    for (const double turn : {-40.0, 0.0, 40.0}) {
        const double angle = heading + util::deg2rad(turn);
        const Point<double> ahead{std::sin(angle), -std::cos(angle)};
        for (const double share : {0.5, 1.0, 1.5, 2.0}) {
            const LatLng probe = fromWorld(at + ahead * (clearance * share / metres));
            if (const auto ground = terrainElevationIndex->getElevation(probe)) {
                lift = std::max(lift, *ground + clearance - eye.altitude);
            }
        }
    }
    return lift;
}

void Map::Impl::keepEyeClear() {
    if (!centerClampedToGround) {
        return;
    }
    const auto eye = transform.getState().getFreeCameraOptions().getLocation();
    if (!eye) {
        return;
    }
    const double lift = liftToClear(*eye);
    if (lift < 0.01) {
        return;
    }
    // Ground refined under a gesture: back off along the held point's ray, keeping it in place
    if (transform.isGestureInProgress() && gestureHeld) {
        const auto& [point, pixel] = *gestureHeld;
        if (const auto view = clearOfTheGround(point,
                                               pixel,
                                               cameraSeeing(point, pixel, eyeDistanceTo(point), CameraOptions()),
                                               CameraOptions(),
                                               false)) {
            transform.jumpTo(view->camera);
            gesturePivotsOnEye = true;
            centerAwaitingTerrainAnchor = true;
            centerAnchorKeepsView = true;
            return;
        }
    }
    const double altitude = transform.getState().getCenterAltitude() + lift;
    if (transform.inTransition()) {
        transform.liftTransitionCenterAltitude(altitude);
    } else {
        transform.jumpTo(CameraOptions().withCenterAltitude(altitude));
    }
    if (gestureHeldCenterAltitude) {
        gestureHeldCenterAltitude = std::max(*gestureHeldCenterAltitude, altitude);
    }
    // After a jump the clamp settles the centre as before: anchoring it keeping the view held the
    // camera up where the old report put it
    if (transform.isGestureInProgress() || transform.inTransition()) {
        centerAwaitingTerrainAnchor = true;
        centerAnchorKeepsView = true;
    }
}

std::optional<Map::Impl::PivotView> Map::Impl::clearOfTheGround(const TerrainPoint& pivot,
                                                                const ScreenCoordinate& pixel,
                                                                std::optional<PivotView> view,
                                                                const CameraOptions& turn,
                                                                bool unknownBlocks) const {
    // Moving the eye, ground the map holds no heights for may be a wall out of view; lifting it
    // out of the ground, rising straight up would cross the same unknown ground
    const auto clear = [&](const LatLngAltitude& eye) {
        const double lift = liftToClear(eye);
        return (std::isfinite(lift) || !unknownBlocks) && lift < 0.01;
    };
    if (!view || !centerClampedToGround || clear(view->eye)) {
        return view;
    }
    // Back off along the ray through the pivot, so it stays under the fingers
    const Point<double> run = worldStep(view->eye.location, pivot.latLng) * metresPerWorld(pivot.latLng.latitude());
    double near = std::hypot(run.x, run.y, view->eye.altitude - pivot.elevation);
    double far = near * 2 + clearanceMeters();
    std::optional<PivotView> found;
    for (int tries = 0; tries < 8 && !found; ++tries, far *= 2) {
        if (auto out = cameraSeeing(pivot, pixel, far, turn); out && clear(out->eye)) {
            found = out;
        }
    }
    if (!found) {
        return std::nullopt;
    }
    for (int step = 0; step < 12; ++step) {
        const double mid = (near + far) / 2;
        if (auto out = cameraSeeing(pivot, pixel, mid, turn); out && clear(out->eye)) {
            found = out;
            far = mid;
        } else {
            near = mid;
        }
    }
    return found;
}

} // namespace mln
