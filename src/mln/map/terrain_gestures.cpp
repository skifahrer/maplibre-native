#include <mln/map/map_impl.hpp>
#include <mln/math/wrap.hpp>
#include <mln/renderer/terrain_elevation_index.hpp>
#include <mln/util/constants.hpp>
#include <mln/util/projection.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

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

// GL JS's pan inertia (handler_inertia.ts): px/s, px/s², and the share of the speed kept.
constexpr double flingLinearity = 0.3;
constexpr double flingMaxSpeed = 1400.0;
constexpr double flingDeceleration = 2500.0;
// Cesium's maximumMovementRatio: the share of the window a frame's move may take.
constexpr double panFrameShare = 0.1;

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

TerrainPoint Map::Impl::onTheGround(const TerrainPoint& point) const {
    // Relief grown or refined since the pick moves the point with its ground
    if (terrainElevationIndex) {
        if (const auto elevation = terrainElevationIndex->getElevation(point.latLng)) {
            return {.latLng = point.latLng, .elevation = *elevation};
        }
    }
    return point;
}

bool Map::Impl::panHoldingTerrainPoint(const TerrainPoint& held, const ScreenCoordinate& pixel) {
    const TerrainPoint point = onTheGround(held);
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
    return true;
}

bool Map::Impl::flingHoldingTerrainPoint(const TerrainPoint& held,
                                         const ScreenCoordinate& pixel,
                                         const ScreenCoordinate& velocity) {
    const TerrainPoint point = onTheGround(held);
    const double speedIn = std::hypot(velocity.x, velocity.y);
    const double speed = std::min(speedIn * flingLinearity, flingMaxSpeed);
    if (!(speed > 0)) {
        return false;
    }
    const double seconds = speed / (flingDeceleration * flingLinearity);
    const double pixels = speed * seconds / 2;
    const ScreenCoordinate along{velocity.x / speedIn, velocity.y / speedIn};

    const TransformState& state = transform.getState();
    const auto eye = state.getFreeCameraOptions().getLocation();
    if (!eye) {
        return false;
    }
    // A flat map seen from the eye's height covers this much ground per pixel under it.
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
            perPixel = std::min(perPixel, length * metresPerWorld(point.latLng.latitude()));
        }
    }
    const double metres = pixels * perPixel;
    const LatLng target = fromWorld(world(centre) - heading * (metres / metresPerWorld(centre.latitude())));

    AnimationOptions animation(std::chrono::duration_cast<Duration>(std::chrono::duration<double>(seconds)));
    animation.easing.emplace(0, 0, 0.3, 1);
    noteCameraSet(true);
    transform.easeTo(CameraOptions().withCenter(target), animation);
    return true;
}

} // namespace mln
