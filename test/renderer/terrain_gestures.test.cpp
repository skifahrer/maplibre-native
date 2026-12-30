#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/gesture_glide.hpp>
#include <mln/map/bound_options.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/map/mode.hpp>
#include <mln/math/wrap.hpp>
#include <mln/style/style.hpp>
#include <mln/style/terrain.hpp>
#include <mln/util/constants.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mln;

// 282 TNV-001C, TNV-003C (rikimaps' .planning/3d-gestures.md): the pick a gesture holds,
// and a harness replaying the iOS gestures over synthetic relief to measure them.

namespace {

constexpr uint32_t demTileSize = 64;
const LatLng peak{47.2692, 11.4041};
constexpr double metresPerDegree = 111320.0;

enum class Relief {
    Flat,
    Cone,
    Cliff,
    Valley,
    Cutout
};

const char* reliefName(Relief relief) {
    switch (relief) {
        case Relief::Flat:
            return "flat";
        case Relief::Cone:
            return "cone";
        case Relief::Cliff:
            return "cliff";
        case Relief::Valley:
            return "valley";
        case Relief::Cutout:
            return "cutout";
    }
    return "";
}

// Metres north and east of the peak.
std::pair<double, double> offset(const LatLng& at) {
    return {(at.latitude() - peak.latitude()) * metresPerDegree,
            (at.longitude() - peak.longitude()) * metresPerDegree * std::cos(util::deg2rad(peak.latitude()))};
}

LatLng shifted(double north, double east) {
    return {peak.latitude() + north / metresPerDegree,
            peak.longitude() + east / (metresPerDegree * std::cos(util::deg2rad(peak.latitude())))};
}

double heightAt(Relief relief, const LatLng& at) {
    const auto [north, east] = offset(at);
    switch (relief) {
        case Relief::Flat:
            return 1000.0;
        case Relief::Cone:
            return 500.0 + std::max(0.0, 2000.0 * (1.0 - std::hypot(north, east) / 4000.0));
        case Relief::Cliff:
            // a wall facing south through the peak, rising 1500 m within about 200 m
            return 500.0 + 1500.0 / (1.0 + std::exp(-north / 30.0));
        case Relief::Valley:
            // running north-south through the peak, 1500 m deep
            return 2000.0 - 1500.0 * std::exp(-(east * east) / (2.0 * 800.0 * 800.0));
        case Relief::Cutout:
            // 327 a range cut out 3.5 km square, rising north, with no ground (0) round it
            return std::max(std::abs(north), std::abs(east)) > 1750.0 ? 0.0 : 1700.0 + 0.4 * north;
    }
    return 0.0;
}

// Terrain-RGB ("mapbox"): -10000 + (R * 65536 + G * 256 + B) * 0.1, at each pixel's centre.
std::string makeDEMTile(Relief relief, int32_t x, int32_t y, int8_t z) {
    PremultipliedImage image({demTileSize, demTileSize});
    const double tiles = std::pow(2.0, z);
    for (uint32_t row = 0; row < demTileSize; ++row) {
        for (uint32_t column = 0; column < demTileSize; ++column) {
            const double wx = (x + (column + 0.5) / demTileSize) / tiles;
            const double wy = (y + (row + 0.5) / demTileSize) / tiles;
            const LatLng at{util::rad2deg(std::atan(std::sinh(std::numbers::pi * (1.0 - 2.0 * wy)))),
                            wx * 360.0 - 180.0};
            const auto encoded = static_cast<uint32_t>(std::lround((heightAt(relief, at) + 10000.0) * 10.0));
            uint8_t* px = image.data.get() + (row * demTileSize + column) * 4;
            px[0] = static_cast<uint8_t>((encoded >> 16) & 0xFF);
            px[1] = static_cast<uint8_t>((encoded >> 8) & 0xFF);
            px[2] = static_cast<uint8_t>(encoded & 0xFF);
            px[3] = 255;
        }
    }
    return encodePNG(image);
}

const char* terrainStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {
      "type": "raster-dem",
      "tiles": ["http://example.com/{z}-{x}-{y}.png"],
      "encoding": "mapbox",
      "maxzoom": 13,
      "tileSize": 64
    }
  },
  "terrain": {"source": "dem", "exaggeration": 1.0, "plane": 0},
  "layers": []
})STYLE";

// What the app sets on MLNMapView, and MLNMapView's own constants (MLNMapView.mm).
constexpr double zoomRate = 0.6;
constexpr double decelerationRate = 0.998;

double metresBetween(const LatLng& a, const LatLng& b) {
    const double north = (b.latitude() - a.latitude()) * metresPerDegree;
    const double east = (b.longitude() - a.longitude()) * metresPerDegree *
                        std::cos(util::deg2rad((a.latitude() + b.latitude()) / 2));
    return std::hypot(north, east);
}

double pixelsBetween(const ScreenCoordinate& a, const ScreenCoordinate& b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// How a gesture moved the map, worst over its steps.
struct Measures {
    double touchedDrift = 0; // px between the ground first touched and the finger (or fingers' midpoint)
    double centreSwing = 0;  // px the ground first at the screen centre moved
    double pitchChange = 0;  // degrees of pitch the fingers did not ask for
    double clearanceUnder = std::numeric_limits<double>::infinity(); // m, eye over the ground below it
    double clearanceAhead = std::numeric_limits<double>::infinity(); // m, line of sight over ground, 300 m
    double eyeToGround = std::numeric_limits<double>::infinity();    // m, eye to the nearest terrain
    bool touchedGround = false;
};

struct GestureTest {
    util::RunLoop loop;
    std::shared_ptr<StubFileSource> fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(),
                                                                                  ClientOptions());
    Relief relief;
    // A phone's screen at half its size, a zoom lower, as the terrain camera tests use
    HeadlessFrontend frontend{{195, 422}, 1};
    MapAdapter map;

    GestureTest(Relief relief_, const CameraOptions& camera)
        : relief(relief_),
          map(frontend,
              MapObserver::nullObserver(),
              fileSource,
              MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize())) {
        fileSource->tileResponse = [this](const Resource& resource) {
            Response res;
            const auto& tile = *resource.tileData;
            res.data = std::make_shared<std::string>(makeDEMTile(relief, tile.x, tile.y, tile.z));
            return res;
        };
        map.setBounds(BoundOptions().withMaxPitch(85.0));
        // 287 TNV-006C as the app has it in 3D
        map.setCenterClampedToGround(true);
        map.getStyle().loadJSON(terrainStyle);
        map.jumpTo(camera);
        render(6);
    }

    void render(int frames) {
        for (int i = 0; i < frames; ++i) {
            loop.runOnce();
            frontend.render(map);
        }
    }

    ScreenCoordinate centre() const { return {frontend.getSize().width / 2.0, frontend.getSize().height / 2.0}; }

    double pitch() const { return map.getCameraOptions().pitch.value_or(0); }
    double bearing() const { return map.getCameraOptions().bearing.value_or(0); }
    double zoom() const { return map.getCameraOptions().zoom.value_or(0); }

    ScreenCoordinate onScreen(const TerrainPoint& point) const {
        return map.pixelForLatLng(point.latLng, point.elevation);
    }

    double groundAt(const LatLng& at) const { return map.getTerrainElevation(at).value_or(heightAt(relief, at)); }

    void measureClearance(Measures& measures) const {
        const auto eye = map.getFreeCameraOptions().getLocation();
        const auto camera = map.getCameraOptions();
        if (!eye || !camera.center) {
            return;
        }
        measures.clearanceUnder = std::min(measures.clearanceUnder, eye->altitude - groundAt(eye->location));
        // 287 TNV-006C the nearest terrain in any direction, 40 m round the eye
        const double cosLatitude = std::cos(util::deg2rad(eye->location.latitude()));
        for (double north = -40; north <= 40; north += 2) {
            for (double east = -40; east <= 40; east += 2) {
                const LatLng at{eye->location.latitude() + north / metresPerDegree,
                                eye->location.longitude() + east / (metresPerDegree * cosLatitude)};
                measures.eyeToGround = std::min(measures.eyeToGround,
                                                std::hypot(north, east, std::max(0.0, eye->altitude - groundAt(at))));
            }
        }
        // Along the line of sight to the centre, the first 300 m
        const double centreAltitude = camera.centerAltitude.value_or(0);
        const double run = metresBetween(eye->location, *camera.center);
        const double length = std::hypot(run, eye->altitude - centreAltitude);
        if (length <= 0) {
            return;
        }
        for (double along = 10; along <= std::min(300.0, length); along += 10) {
            const double share = along / length;
            const LatLng at{
                eye->location.latitude() + (camera.center->latitude() - eye->location.latitude()) * share,
                eye->location.longitude() + (camera.center->longitude() - eye->location.longitude()) * share};
            const double altitude = eye->altitude + (centreAltitude - eye->altitude) * share;
            measures.clearanceAhead = std::min(measures.clearanceAhead, altitude - groundAt(at));
        }
    }

    // MLNMapView handlePanGesture: anchor at the start, then moveBy each step.
    Measures pan(const ScreenCoordinate& finger, const ScreenCoordinate& step, int steps) {
        Measures measures;
        const auto touched = map.pickTerrainPoint(finger);
        const double pitchBefore = pitch();
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        ScreenCoordinate at = finger;
        for (int i = 0; i < steps; ++i) {
            map.moveBy(step);
            render(1);
            at = {at.x + step.x, at.y + step.y};
            if (touched) {
                measures.touchedGround = true;
                measures.touchedDrift = std::max(measures.touchedDrift, pixelsBetween(onScreen(*touched), at));
            }
            measures.pitchChange = std::max(measures.pitchChange, std::abs(pitch() - pitchBefore));
            measureClearance(measures);
        }
        map.setGestureInProgress(false);
        render(2);
        return measures;
    }

    // 285 TNV-004C MLNMapView handlePanGesture: the ground picked at touch-down kept under the
    // finger, the old pan where the pick misses or the finger looks past its height.
    Measures panHolding(const ScreenCoordinate& finger, const ScreenCoordinate& step, int steps) {
        Measures measures;
        const auto touched = map.pickTerrainPoint(finger);
        const double pitchBefore = pitch();
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        ScreenCoordinate at = finger;
        for (int i = 0; i < steps; ++i) {
            at = {at.x + step.x, at.y + step.y};
            if (!touched || !map.panHoldingTerrainPoint(*touched, at)) {
                map.moveBy(step);
            }
            render(1);
            if (touched) {
                measures.touchedGround = true;
                measures.touchedDrift = std::max(measures.touchedDrift, pixelsBetween(onScreen(*touched), at));
            }
            measures.pitchChange = std::max(measures.pitchChange, std::abs(pitch() - pitchBefore));
            measureClearance(measures);
        }
        map.setGestureInProgress(false);
        render(2);
        return measures;
    }

    double eyeHeight() const {
        const auto eye = map.getFreeCameraOptions().getLocation();
        return eye ? eye->altitude - groundAt(eye->location) : 0;
    }

    // 285 TNV-004C the fling MLNMapView starts as such a pan ends: metres the eye travels.
    double flingHolding(const ScreenCoordinate& finger, const ScreenCoordinate& velocity) {
        const auto touched = map.pickTerrainPoint(finger);
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        map.setGestureInProgress(false);
        const auto before = map.getFreeCameraOptions().getLocation();
        if (!touched || !map.flingHoldingTerrainPoint(*touched, finger, velocity)) {
            map.moveBy({velocity.x * decelerationRate / 4, velocity.y * decelerationRate / 4});
        }
        render(1);
        const auto after = map.getFreeCameraOptions().getLocation();
        return metresBetween(before->location, after->location);
    }

    // The fling MLNMapView starts as a pan ends: metres the centre travels.
    double fling(const ScreenCoordinate& velocity) {
        const LatLng before = *map.getCameraOptions().center;
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        map.setGestureInProgress(false);
        map.moveBy({velocity.x * decelerationRate / 4, velocity.y * decelerationRate / 4});
        return metresBetween(before, *map.getCameraOptions().center);
    }

    // 286 TNV-005C MLNMapView handleRotateGesture: round the pivot picked as the fingers land,
    // round the eye over the sky, round the fingers without terrain.
    Measures twist(const ScreenCoordinate& midpoint, double degreesPerStep, int steps) {
        Measures measures;
        const double pitchBefore = pitch();
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        const auto pivot = map.pickGesturePivot(midpoint);
        const double startBearing = bearing();
        for (int i = 1; i <= steps; ++i) {
            const double degrees = startBearing + degreesPerStep * i;
            if (pivot) {
                map.turnAroundTerrainPoint(*pivot, midpoint, degrees);
            } else if (!map.setBearingKeepingEye(degrees)) {
                map.jumpTo(CameraOptions().withBearing(degrees).withAnchor(midpoint));
            }
            render(1);
            if (pivot) {
                measures.touchedGround = true;
                measures.touchedDrift = std::max(measures.touchedDrift, pixelsBetween(onScreen(*pivot), midpoint));
            }
            measures.pitchChange = std::max(measures.pitchChange, std::abs(pitch() - pitchBefore));
            measureClearance(measures);
        }
        map.setGestureInProgress(false);
        render(2);
        return measures;
    }

    // 286 TNV-005C MLNMapView handlePinchGesture: toward the pivot by a share of the distance.
    Measures pinch(const ScreenCoordinate& midpoint, double scale, int steps) {
        Measures measures;
        const double pitchBefore = pitch();
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        const auto pivot = map.pickGesturePivot(midpoint);
        for (int i = 1; i <= steps; ++i) {
            const double factor = std::pow(scale, zoomRate / steps);
            if (pivot) {
                map.zoomAroundTerrainPoint(*pivot, midpoint, factor);
            } else {
                map.jumpTo(CameraOptions().withZoom(zoom() + std::log2(factor)).withAnchor(midpoint));
            }
            render(1);
            if (pivot) {
                measures.touchedGround = true;
                measures.touchedDrift = std::max(measures.touchedDrift, pixelsBetween(onScreen(*pivot), midpoint));
            }
            measures.pitchChange = std::max(measures.pitchChange, std::abs(pitch() - pitchBefore));
            measureClearance(measures);
        }
        map.setGestureInProgress(false);
        render(2);
        return measures;
    }

    // 286 TNV-005C MLNMapView handleTwoFingerDragGesture: orbiting the pivot under the fingers,
    // tipping the head back at the clearance or over the sky. centreSwing holds the pivot's drift
    // while the eye is well clear of the ground, where it must orbit.
    Measures tilt(const ScreenCoordinate& fingers, double toPitch, int steps) {
        Measures measures;
        const double from = pitch();
        map.setGestureInProgress(true);
        map.anchorCenterOnTerrain();
        const auto pivot = map.pickGesturePivot(fingers);
        for (int i = 1; i <= steps; ++i) {
            const double pitchNew = std::clamp(from + (toPitch - from) * i / steps, 0.0, 85.0);
            if (pivot) {
                map.pitchAroundTerrainPoint(*pivot, fingers, pitchNew);
            } else {
                map.setPitchKeepingEye(pitchNew);
            }
            render(1);
            if (pivot) {
                measures.touchedGround = true;
                const double drift = pixelsBetween(onScreen(*pivot), fingers);
                if (eyeHeight() > 100) {
                    measures.centreSwing = std::max(measures.centreSwing, drift);
                }
                measures.touchedDrift = std::max(measures.touchedDrift, drift);
            }
            measureClearance(measures);
        }
        map.setGestureInProgress(false);
        render(2);
        return measures;
    }
};

void report(const char* gesture, Relief relief, double pitch, const Measures& m) {
    std::printf(
        "TNV %-6s %-6s pitch %4.0f: touched drift %7.1f px, centre swing %7.1f px, pitch change %5.1f°, "
        "clearance under %8.1f m, ahead %8.1f m, to the ground %6.1f m\n",
        gesture,
        reliefName(relief),
        pitch,
        m.touchedDrift,
        m.centreSwing,
        m.pitchChange,
        m.clearanceUnder,
        m.clearanceAhead,
        m.eyeToGround);
}

CameraOptions looking(double pitch, double zoom, double southOfPeak = 0) {
    return CameraOptions().withCenter(shifted(-southOfPeak, 0)).withZoom(zoom).withPitch(pitch).withBearing(0);
}

bool finite(const Measures& m) {
    return std::isfinite(m.touchedDrift) && std::isfinite(m.centreSwing) && std::isfinite(m.clearanceUnder) &&
           std::isfinite(m.clearanceAhead);
}

} // namespace

// 282 TNV-003C the pick finds the ground under a pixel with the height it stands at.
TEST(TerrainGestures, PickHoldsTheHeight) {
    GestureTest test(Relief::Cone, looking(60, 12.5, 2000));
    for (const double y : {150.0, 250.0, 350.0, 420.0}) {
        for (const double x : {20.0, 97.5, 175.0}) {
            const ScreenCoordinate pixel{x, y};
            const auto picked = test.map.pickTerrainPoint(pixel);
            ASSERT_TRUE(picked) << x << ", " << y;
            EXPECT_NEAR(picked->elevation, *test.map.getTerrainElevation(picked->latLng), 2.0) << x << ", " << y;
            const ScreenCoordinate back = test.onScreen(*picked);
            EXPECT_NEAR(back.x, x, 0.5) << y;
            EXPECT_NEAR(back.y, y, 0.5) << x;
            const LatLng old = test.map.latLngForPixelOnTerrain(pixel);
            EXPECT_NEAR(old.latitude(), picked->latLng.latitude(), 1e-9) << "below the horizon both agree";
        }
    }
}

// 282 TNV-003C a pixel in the sky is a miss
// 288 TNV-009C and a tap there answers the horizon under it, never ground by the eye
TEST(TerrainGestures, PickMissesTheSky) {
    GestureTest test(Relief::Cone, looking(80, 13, 6000));
    ASSERT_GT(test.pitch(), 79);
    const ScreenCoordinate sky{test.centre().x, 0};
    EXPECT_FALSE(test.map.pickTerrainPoint(sky));

    const LatLng tapped = test.map.latLngForPixelOnTerrain(sky);
    const auto eye = test.map.getFreeCameraOptions().getLocation();
    ASSERT_TRUE(eye);
    const LatLng middle = test.map.latLngForPixelOnTerrain(test.centre());
    std::printf("TNV pick sky: a tap lands %.0f m from the eye, the middle %.0f m\n",
                metresBetween(tapped, eye->location),
                metresBetween(middle, eye->location));
    EXPECT_GT(metresBetween(tapped, eye->location), metresBetween(middle, eye->location))
        << "a tap on the sky found ground nearer than the view's middle";
    EXPECT_GT(tapped.latitude(), eye->location.latitude()) << "the camera looks north: the horizon is ahead";

    // The ground below the horizon still picks
    EXPECT_TRUE(test.map.pickTerrainPoint({test.centre().x, test.frontend.getSize().height - 1.0}));
}

// 282 TNV-001C a camera set straight to 85° keeps its sea-level centre, its eye in the ground.
TEST(TerrainGestures, BaselineSteepJump) {
    for (const double pitch : {80.0, 84.0, 85.0}) {
        GestureTest test(Relief::Cone, looking(pitch, 13, 6000));
        Measures measures;
        test.measureClearance(measures);
        std::printf("TNV jump   cone   pitch %4.0f: clearance under %8.1f m\n", pitch, measures.clearanceUnder);
        EXPECT_TRUE(std::isfinite(measures.clearanceUnder));
    }
}

// 282 TNV-003C without terrain there is no ground to hold.
TEST(TerrainGestures, PickWithoutTerrainIsAMiss) {
    GestureTest test(Relief::Cone, looking(40, 12.5));
    ASSERT_TRUE(test.map.pickTerrainPoint(test.centre()));
    test.map.getStyle().setTerrain(nullptr);
    test.render(2);
    EXPECT_FALSE(test.map.pickTerrainPoint(test.centre()));
}

// 282 TNV-001C the harness reads right: a pan on a flat map keeps the finger's ground.
TEST(TerrainGestures, HarnessPanOnAFlatMapKeepsTheFinger) {
    GestureTest test(Relief::Flat, looking(0, 12.5));
    const Measures measures = test.pan(test.centre(), {0, 8}, 10);
    report("pan", Relief::Flat, 0, measures);
    ASSERT_TRUE(measures.touchedGround);
    EXPECT_LT(measures.touchedDrift, 1.0);
    EXPECT_LT(measures.pitchChange, 0.01);
    EXPECT_GT(measures.clearanceUnder, 0);
}

// 282 TNV-001C today's pan: the finger high on a tilted view, over relief.
TEST(TerrainGestures, BaselinePan) {
    for (const Relief relief : {Relief::Cone, Relief::Valley}) {
        for (const double pitch : {45.0, 60.0, 75.0}) {
            GestureTest test(relief, looking(pitch, 12.5, 3000));
            const ScreenCoordinate high{test.centre().x, test.frontend.getSize().height * 0.3};
            const Measures measures = test.pan(high, {0, 6}, 15);
            report("pan", relief, pitch, measures);
            EXPECT_TRUE(measures.touchedGround);
            EXPECT_TRUE(finite(measures));
        }
    }
}

// 282 TNV-001C today's fling: metres one flick travels, tilted over relief and flat.
TEST(TerrainGestures, BaselineFling) {
    const ScreenCoordinate flick{0, 1500};
    GestureTest flat(Relief::Flat, looking(0, 12.5));
    const double onFlat = flat.fling(flick);
    for (const double pitch : {45.0, 60.0, 75.0}) {
        GestureTest test(Relief::Cone, looking(pitch, 12.5, 3000));
        const double tilted = test.fling(flick);
        std::printf("TNV fling cone pitch %2.0f: %6.0f m, %4.1f times the flat map's %6.0f m\n",
                    pitch,
                    tilted,
                    tilted / onFlat,
                    onFlat);
        EXPECT_GT(tilted, 0);
    }
}

namespace {

// Every pitch the map allows, as the plan's "Done when" asks.
constexpr std::array<double, 9> everyPitch{0, 15, 30, 45, 60, 70, 75, 80, 85};

void panHoldsTheGround(Relief relief) {
    for (const double pitch : everyPitch) {
        for (const double down : {0.3, 0.7}) {
            for (const ScreenCoordinate step : {ScreenCoordinate{0, 6}, ScreenCoordinate{6, 0}}) {
                GestureTest test(relief, looking(pitch, 12.5, 3000));
                const ScreenCoordinate finger{test.centre().x, test.frontend.getSize().height * down};
                const Measures measures = test.panHolding(finger, step, 15);
                report(step.x > 0 ? "pan →" : "pan ↓", relief, pitch, measures);
                EXPECT_TRUE(finite(measures));
                EXPECT_LT(measures.pitchChange, 0.01) << pitch;
                if (measures.touchedGround) {
                    EXPECT_LE(measures.touchedDrift, 2.0) << reliefName(relief) << " pitch " << pitch << " at " << down;
                }
            }
        }
    }
}

} // namespace

// 285 TNV-004C a panned point on the terrain below the horizon stays within 2 px of the finger.
TEST(TerrainGestures, PanHoldsTheGroundOnTheCone) {
    panHoldsTheGround(Relief::Cone);
}

// 285 TNV-004C the same at a cliff.
TEST(TerrainGestures, PanHoldsTheGroundAtTheCliff) {
    panHoldsTheGround(Relief::Cliff);
}

// 285 TNV-004C the same in a valley.
TEST(TerrainGestures, PanHoldsTheGroundInTheValley) {
    panHoldsTheGround(Relief::Valley);
}

// 327 a finger landing on the upright edge of a cut-out range moves the camera with it, a step at
// a time: the held height was read anew each frame, land or none, and the map jumped to and fro.
TEST(TerrainGestures, PanHoldsSteadyAtTheEdgeOfACutOutRange) {
    for (const double pitch : {45.0, 60.0, 70.0}) {
        for (const double step : {-3.0, 3.0}) {
            GestureTest test(Relief::Cutout, looking(pitch, 12, 2500));
            ScreenCoordinate finger{test.centre().x, test.frontend.getSize().height * 0.3};
            const auto held = test.map.pickTerrainPoint(finger);
            ASSERT_TRUE(held);
            ASSERT_GT(held->elevation, 100) << "the finger is to land on the upright edge";
            ASSERT_LT(held->elevation, 990) << "the finger is to land on the upright edge";
            test.map.setGestureInProgress(true);
            test.map.anchorCenterOnTerrain();
            double farthest = 0;
            int turns = 0;
            double last = 0;
            for (int i = 0; i < 40; ++i) {
                const LatLng before = test.map.getFreeCameraOptions().getLocation()->location;
                finger.y += step;
                if (!test.map.panHoldingTerrainPoint(*held, finger)) {
                    test.map.moveBy({0, step});
                }
                test.render(1);
                const LatLng after = test.map.getFreeCameraOptions().getLocation()->location;
                const double north = (after.latitude() - before.latitude()) * metresPerDegree;
                farthest = std::max(farthest, std::abs(north));
                turns += north * last < 0 && std::abs(north) > 1;
                last = north;
            }
            test.map.setGestureInProgress(false);
            const double height = test.map.getFreeCameraOptions().getLocation()->altitude;
            std::printf(
                "327 cutout pitch %2.0f step %2.0f: held %5.0f m, farthest frame %6.1f m, "
                "%d turns, eye %5.0f m\n",
                pitch,
                step,
                held->elevation,
                farthest,
                turns,
                height);
            EXPECT_EQ(turns, 0) << pitch << " step " << step;
        }
    }
}

// 285 TNV-004C a pan starting in the sky has no ground to hold, and pans as before.
TEST(TerrainGestures, PanFromTheSkyPansAsBefore) {
    GestureTest test(Relief::Cone, looking(85, 13, 6000));
    const ScreenCoordinate sky{test.centre().x, 0};
    ASSERT_FALSE(test.map.pickTerrainPoint(sky));
    const LatLng before = *test.map.getCameraOptions().center;
    const Measures measures = test.panHolding(sky, {0, 6}, 5);
    EXPECT_FALSE(measures.touchedGround);
    EXPECT_GT(metresBetween(before, *test.map.getCameraOptions().center), 0);
}

// 285 TNV-004C a point the finger drags above the horizon cannot follow it: refused, unmoved.
TEST(TerrainGestures, PanRefusesAPixelAboveTheHeld) {
    GestureTest test(Relief::Cone, looking(80, 13, 6000));
    const auto held = test.map.pickTerrainPoint({test.centre().x, test.frontend.getSize().height * 0.9});
    ASSERT_TRUE(held);
    const auto camera = test.map.getCameraOptions();
    EXPECT_FALSE(test.map.panHoldingTerrainPoint(*held, {test.centre().x, 0}));
    EXPECT_NEAR(test.map.getCameraOptions().center->latitude(), camera.center->latitude(), 1e-12);
}

// 285 TNV-004C, 340 tilted, a fling keeps the finger's speed over the ground, up to 2.5 times what
// a flat map seen from the same height covers; with no speed there is no fling.
TEST(TerrainGestures, FlingIsBoundedByTheEyesHeight) {
    const ScreenCoordinate flick{0, 1500};
    GestureTest flat(Relief::Flat, looking(0, 12.5));
    const double flatHeight = flat.eyeHeight();
    const double onFlat = flat.flingHolding(flat.centre(), flick) / flatHeight;
    ASSERT_GT(onFlat, 0);
    EXPECT_FALSE(flat.map.flingHoldingTerrainPoint(*flat.map.pickTerrainPoint(flat.centre()), flat.centre(), {0, 0}));
    for (const Relief relief : {Relief::Cone, Relief::Cliff, Relief::Valley}) {
        for (const double pitch : everyPitch) {
            GestureTest test(relief, looking(pitch, 12.5, 3000));
            const double height = test.eyeHeight();
            const ScreenCoordinate finger{test.centre().x, test.frontend.getSize().height * 0.6};
            const double tilted = test.flingHolding(finger, flick) / height;
            std::printf("TNV fling %-6s pitch %2.0f: %5.2f eye heights, %4.2f times the flat map's %5.2f\n",
                        reliefName(relief),
                        pitch,
                        tilted,
                        tilted / onFlat,
                        onFlat);
            EXPECT_GT(tilted, 0) << reliefName(relief) << " pitch " << pitch;
            EXPECT_LE(tilted, onFlat * 2.5 * 1.01) << reliefName(relief) << " pitch " << pitch;
        }
    }
}

// 340 bug: tilted, a flick's glide set off at half the finger's speed over the ground.
TEST(TerrainGestures, ATiltedFlingKeepsTheFingersSpeed) {
    for (const double pitch : {0.0, 30.0, 45.0, 60.0}) {
        GestureTest test(Relief::Flat, looking(pitch, 12.5));
        const ScreenCoordinate finger = test.centre();
        const auto here = test.map.pickTerrainPoint(finger);
        const auto beside = test.map.pickTerrainPoint({finger.x + 1, finger.y});
        ASSERT_TRUE(here && beside);
        const double perPixel = metresBetween(here->latLng, beside->latLng);
        const double flung = test.flingHolding(finger, {1000, 0});
        EXPECT_NEAR(flung / perPixel, GestureGlide::pan(1000).distance(), 12) << "pitch " << pitch;
    }
}

// 340 bug: a flick stopped after a few points in 3D; it glides 0.3 s' worth of its speed.
// 352 It was 0.24 s, two thirds of what Google Earth does.
TEST(TerrainGestures, FlingGlidesThreeTenthsOfASecondsWorth) {
    for (const double speed : {600.0, 1500.0}) {
        GestureTest flat(Relief::Flat, looking(0, 12.5));
        const double perPixel = flat.eyeHeight() / flat.frontend.getSize().height;
        const double onePixel = flat.flingHolding(flat.centre(), {0, 1}) / GestureGlide::settle(1).distance();
        EXPECT_GT(onePixel, perPixel / 2);
        GestureTest flung(Relief::Flat, looking(0, 12.5));
        EXPECT_NEAR(flung.flingHolding(flung.centre(), {0, speed}) / onePixel / speed, 0.3, 0.01);
    }
}

// 343 bug: after a slow drag the map stopped dead; it settles over a few points, as straight on.
TEST(TerrainGestures, ASlowDragSettles) {
    for (const double pitch : {0.0, 45.0}) {
        GestureTest flick(Relief::Flat, looking(pitch, 12.5)), slow(Relief::Flat, looking(pitch, 12.5));
        const double perPixel = flick.flingHolding(flick.centre(), {1000, 0}) / GestureGlide::pan(1000).distance();
        EXPECT_NEAR(slow.flingHolding(slow.centre(), {90, 0}) / perPixel, 3.6, 0.2) << "pitch " << pitch;
    }
}

// 285 TNV-004C a flick faster than the cap goes no farther than one at the cap.
TEST(TerrainGestures, FlingIsCapped) {
    GestureTest slow(Relief::Flat, looking(0, 12.5));
    GestureTest fast(Relief::Flat, looking(0, 12.5));
    const double atCap = slow.flingHolding(slow.centre(), {0, 3000});
    const double past = fast.flingHolding(fast.centre(), {0, 20000});
    EXPECT_GT(atCap, 0);
    EXPECT_NEAR(past, atCap, atCap * 0.01);
}

// 285 TNV-004C a fling goes the way the finger went: down the screen takes the eye north.
TEST(TerrainGestures, FlingGoesTheWayTheFingerWent) {
    GestureTest down(Relief::Cone, looking(60, 12.5, 3000));
    const auto before = down.map.getFreeCameraOptions().getLocation();
    const ScreenCoordinate finger{down.centre().x, down.frontend.getSize().height * 0.6};
    down.flingHolding(finger, {0, 1500});
    EXPECT_GT(down.map.getFreeCameraOptions().getLocation()->location.latitude(), before->location.latitude());

    GestureTest right(Relief::Cone, looking(60, 12.5, 3000));
    right.flingHolding(finger, {1500, 0});
    EXPECT_LT(right.map.getFreeCameraOptions().getLocation()->location.longitude(), before->location.longitude());
}

// 285 TNV-004C a finger that jumps half the screen in a frame moves the ground at most a tenth
// of the view, measured at the ground's scale under the finger.
TEST(TerrainGestures, PanCapsAFrameAtATenthOfTheView) {
    GestureTest test(Relief::Cone, looking(45, 12.5, 3000));
    const ScreenCoordinate finger{test.centre().x, test.centre().y};
    const auto held = test.map.pickTerrainPoint(finger);
    ASSERT_TRUE(held);
    ASSERT_TRUE(test.map.panHoldingTerrainPoint(*held, {finger.x, finger.y + 200}));
    const double moved = test.onScreen(*held).y - finger.y;
    EXPECT_GT(moved, 10);
    EXPECT_LE(moved, 0.1 * test.frontend.getSize().height + 1);
}

namespace {

void twistKeepsThePivot(Relief relief) {
    for (const double pitch : everyPitch) {
        for (const double down : {0.4, 0.65}) {
            GestureTest test(relief, looking(pitch, 12.5, 3000));
            const ScreenCoordinate midpoint{test.centre().x * 0.8, test.frontend.getSize().height * down};
            const Measures measures = test.twist(midpoint, 3, 10);
            report("twist", relief, pitch, measures);
            EXPECT_TRUE(finite(measures));
            EXPECT_LT(measures.pitchChange, 0.01) << reliefName(relief) << " pitch " << pitch;
            if (measures.touchedGround) {
                EXPECT_LE(measures.touchedDrift, 2.0) << reliefName(relief) << " pitch " << pitch << " at " << down;
            }
        }
    }
}

void pinchKeepsThePivot(Relief relief) {
    for (const double pitch : everyPitch) {
        for (const double scale : {16.0, 1 / 4.0}) {
            GestureTest test(relief, looking(pitch, 13, 1500));
            const ScreenCoordinate midpoint{test.centre().x, test.frontend.getSize().height * 0.4};
            const Measures measures = test.pinch(midpoint, scale, 16);
            report(scale > 1 ? "pinch+" : "pinch-", relief, pitch, measures);
            EXPECT_TRUE(finite(measures));
            EXPECT_LT(measures.pitchChange, 0.01) << reliefName(relief) << " pitch " << pitch;
            if (measures.touchedGround) {
                EXPECT_LE(measures.touchedDrift, 2.0) << reliefName(relief) << " pitch " << pitch;
            }
        }
    }
}

} // namespace

// 286 TNV-005C the pivot of a twist stays within 2 px of the fingers' midpoint, and the pitch stays.
TEST(TerrainGestures, TwistKeepsThePivotOnTheCone) {
    twistKeepsThePivot(Relief::Cone);
}

// 286 TNV-005C the same at a cliff.
TEST(TerrainGestures, TwistKeepsThePivotAtTheCliff) {
    twistKeepsThePivot(Relief::Cliff);
}

// 286 TNV-005C the same in a valley.
TEST(TerrainGestures, TwistKeepsThePivotInTheValley) {
    twistKeepsThePivot(Relief::Valley);
}

// 286 TNV-005C the pivot of a pinch, in and out, stays within 2 px of the fingers' midpoint.
TEST(TerrainGestures, PinchKeepsThePivotOnTheCone) {
    pinchKeepsThePivot(Relief::Cone);
}

// 286 TNV-005C the same at a cliff.
TEST(TerrainGestures, PinchKeepsThePivotAtTheCliff) {
    pinchKeepsThePivot(Relief::Cliff);
}

// 286 TNV-005C the same in a valley.
TEST(TerrainGestures, PinchKeepsThePivotInTheValley) {
    pinchKeepsThePivot(Relief::Valley);
}

// 344 bug: each step put the eye 0.03 % too far away, so a glide of many frames fell 5 % short.
TEST(TerrainGestures, ManySmallStepsAddUpToTheWholeMove) {
    for (const double pitch : {0.0, 50.0, 70.0}) {
        for (const double bearing : {0.0, 180.0}) {
            GestureTest test(Relief::Flat, looking(pitch, 13).withBearing(bearing));
            const ScreenCoordinate midpoint{test.centre().x, test.frontend.getSize().height * 0.6};
            const auto pivot = test.map.pickGesturePivot(midpoint);
            ASSERT_TRUE(pivot) << pitch;
            const LatLng left = test.map.latLngForPixel({midpoint.x - 5, midpoint.y});
            const LatLng right = test.map.latLngForPixel({midpoint.x + 5, midpoint.y});
            const auto size = [&] {
                return pixelsBetween(test.onScreen({.latLng = left, .elevation = pivot->elevation}),
                                     test.onScreen({.latLng = right, .elevation = pivot->elevation}));
            };
            const double before = size();
            test.map.setGestureInProgress(true);
            for (int i = 0; i < 100; ++i) {
                test.map.zoomAroundTerrainPoint(*pivot, midpoint, std::pow(1.5, 0.01));
            }
            EXPECT_NEAR(size() / before, 1.5, 0.005) << pitch << " " << bearing;
            const double near = size();
            for (int i = 1; i <= 120; ++i) {
                test.map.turnAroundTerrainPoint(*pivot, midpoint, bearing + i * 3);
            }
            EXPECT_NEAR(size() / near, 1, 0.003) << "a whole turn, " << pitch << " " << bearing;
        }
    }
}

// 286 TNV-005C a pinch far past the ground stops at the clearance, the pivot still in place;
// 287 TNV-006C clear of the cliff face round the eye too, not only of the pivot.
TEST(TerrainGestures, PinchStopsAtTheClearance) {
    for (const double pitch : {0.0, 45.0, 80.0}) {
        GestureTest test(Relief::Cliff, looking(pitch, 13, 1500));
        const ScreenCoordinate midpoint{test.centre().x, test.frontend.getSize().height * 0.6};
        const auto pivot = test.map.pickGesturePivot(midpoint);
        ASSERT_TRUE(pivot) << pitch;
        for (int i = 0; i < 40; ++i) {
            test.map.zoomAroundTerrainPoint(*pivot, midpoint, 4);
        }
        EXPECT_LE(pixelsBetween(test.onScreen(*pivot), midpoint), 2.0) << pitch;
        test.render(1);
        const auto eye = test.map.getFreeCameraOptions().getLocation();
        const double distance = std::hypot(metresBetween(eye->location, pivot->latLng),
                                           eye->altitude - pivot->elevation);
        EXPECT_GE(distance, 9.9) << pitch;
        EXPECT_LT(distance, 100) << pitch;
        Measures measures;
        test.measureClearance(measures);
        EXPECT_GE(measures.eyeToGround, 9.5) << pitch;
    }
}

// 286 TNV-005C no factor, or a factor of nothing, leaves the camera alone.
TEST(TerrainGestures, PinchRefusesABrokenFactor) {
    GestureTest test(Relief::Cone, looking(45, 12.5, 3000));
    const auto pivot = test.map.pickGesturePivot(test.centre());
    ASSERT_TRUE(pivot);
    for (const double factor : {0.0, -2.0, std::numeric_limits<double>::infinity(), std::nan("")}) {
        EXPECT_FALSE(test.map.zoomAroundTerrainPoint(*pivot, test.centre(), factor)) << factor;
    }
}

// 286 TNV-005C the pivot is the ground under the fingers, else under the centre, else none.
TEST(TerrainGestures, PivotFallsBackToTheCentreThenToNone) {
    GestureTest test(Relief::Cone, looking(80, 13, 6000));
    const ScreenCoordinate sky{test.centre().x, 0};
    ASSERT_FALSE(test.map.pickTerrainPoint(sky));
    const auto pivot = test.map.pickGesturePivot(sky);
    ASSERT_TRUE(pivot);
    const auto centre = test.map.pickTerrainPoint(test.centre());
    EXPECT_NEAR(pivot->latLng.latitude(), centre->latLng.latitude(), 1e-9);

    GestureTest flat(Relief::Cone, looking(40, 12.5));
    flat.map.getStyle().setTerrain(nullptr);
    flat.render(2);
    EXPECT_FALSE(flat.map.pickGesturePivot(flat.centre()));
}

// 333 bug: tilted without terrain, a turn swung the ground round the eye in a wide circle.
TEST(TerrainGestures, TurnWithoutTerrainStaysUnderTheFingers) {
    for (const double pitch : {0.0, 8.0, 45.0, 60.0}) {
        GestureTest flat(Relief::Flat, looking(pitch, 12.5));
        flat.map.getStyle().setTerrain(nullptr);
        flat.render(2);
        const ScreenCoordinate fingers{flat.centre().x * 0.8, flat.frontend.getSize().height * 0.65};
        const double heading = flat.bearing();
        const LatLng held = flat.map.latLngForPixel(fingers);
        flat.twist(fingers, 9, 10);
        EXPECT_LE(pixelsBetween(flat.map.pixelForLatLng(held), fingers), 2.0) << pitch;
        EXPECT_NEAR(flat.pitch(), pitch, 1e-6);
        EXPECT_NEAR(std::abs(util::wrap(flat.bearing() - heading, -180.0, 180.0)), 90.0, 1e-6);
    }
}

// 286 TNV-005C a tilt orbits the pivot under the fingers, and at the clearance looks up instead.
TEST(TerrainGestures, TiltOrbitsThePivot) {
    for (const Relief relief : {Relief::Cone, Relief::Cliff, Relief::Valley}) {
        GestureTest test(relief, looking(30, 13, 1500));
        const ScreenCoordinate fingers{test.centre().x, test.frontend.getSize().height * 0.6};
        const Measures measures = test.tilt(fingers, 85, 20);
        report("tilt", relief, 30, measures);
        EXPECT_TRUE(measures.touchedGround);
        EXPECT_LE(measures.centreSwing, 2.0) << reliefName(relief);
        EXPECT_NEAR(test.pitch(), 85, 0.5) << reliefName(relief);
    }
}

namespace {

// 287 TNV-006C the clearance the map keeps: 10 m, a little under it for the harness's 2 m grid.
constexpr double keptClear = 9.5;

void eyeKeepsClear(Relief relief) {
    for (const double pitch : everyPitch) {
        const auto start = [&] {
            return looking(pitch, 13, 1500);
        };
        std::vector<std::pair<const char*, Measures>> all;
        {
            GestureTest test(relief, start());
            all.emplace_back("pan",
                             test.panHolding({test.centre().x, test.frontend.getSize().height * 0.7}, {0, 8}, 15));
        }
        {
            GestureTest test(relief, start());
            all.emplace_back("twist", test.twist({test.centre().x, test.frontend.getSize().height * 0.65}, 6, 15));
        }
        {
            GestureTest test(relief, start());
            all.emplace_back("pinch+", test.pinch({test.centre().x, test.frontend.getSize().height * 0.4}, 4096, 24));
        }
        {
            GestureTest test(relief, start());
            all.emplace_back("tilt", test.tilt({test.centre().x, test.frontend.getSize().height * 0.6}, 85, 12));
        }
        {
            GestureTest test(relief, start());
            Measures measures;
            test.flingHolding({test.centre().x, test.frontend.getSize().height * 0.6}, {0, 20000});
            test.measureClearance(measures);
            all.emplace_back("fling", measures);
        }
        {
            // 282 TNV-001C a camera set straight to the pitch, its centre at sea level
            GestureTest test(relief, start());
            Measures measures;
            test.measureClearance(measures);
            all.emplace_back("jump", measures);
        }
        for (const auto& [gesture, measures] : all) {
            report(gesture, relief, pitch, measures);
            EXPECT_GE(measures.eyeToGround, keptClear) << gesture << " " << reliefName(relief) << " pitch " << pitch;
        }
    }
}

// 287 TNV-006C the eye's height over the ground under it and ahead of it, out to `reach` metres.
double clearanceNearEye(const GestureTest& test, double reach) {
    const auto eye = test.map.getFreeCameraOptions().getLocation();
    if (!eye) {
        return -std::numeric_limits<double>::infinity();
    }
    const double heading = util::deg2rad(test.bearing());
    double lowest = eye->altitude - test.groundAt(eye->location);
    for (double along = 1; along <= reach; along += 1) {
        const LatLng at{
            eye->location.latitude() + along * std::cos(heading) / metresPerDegree,
            eye->location.longitude() +
                along * std::sin(heading) / (metresPerDegree * std::cos(util::deg2rad(eye->location.latitude())))};
        lowest = std::min(lowest, eye->altitude - test.groundAt(at));
    }
    return lowest;
}

} // namespace

// 287 TNV-006C the eye never comes within the clearance of the terrain, a fling into a slope
// included, whatever the gesture and the pitch.
TEST(TerrainGestures, EyeKeepsClearOfTheCone) {
    eyeKeepsClear(Relief::Cone);
}

// 287 TNV-006C the same at a cliff.
TEST(TerrainGestures, EyeKeepsClearOfTheCliff) {
    eyeKeepsClear(Relief::Cliff);
}

// 287 TNV-006C the same in a valley.
TEST(TerrainGestures, EyeKeepsClearOfTheValley) {
    eyeKeepsClear(Relief::Valley);
}

// 287 TNV-006C a camera the app sets into the ground comes out at the clearance, not far above.
TEST(TerrainGestures, ACameraSetIntoTheGroundRisesToTheClearance) {
    GestureTest test(Relief::Cone, looking(85, 13, 6000));
    Measures measures;
    test.measureClearance(measures);
    EXPECT_GE(measures.eyeToGround, keptClear);
    EXPECT_LT(measures.clearanceUnder, 40);
}

// 287 TNV-006C with the clamp off the map leaves the camera where the app put it.
TEST(TerrainGestures, WithoutTheClampTheEyeIsLeftAlone) {
    GestureTest test(Relief::Cone, looking(40, 12.5));
    test.map.setCenterClampedToGround(false);
    test.map.jumpTo(looking(85, 13, 6000).withCenterAltitude(0));
    test.render(2);
    Measures measures;
    test.measureClearance(measures);
    EXPECT_LT(measures.clearanceUnder, 0);
}

// 287 TNV-006C at 85° a pinch and a pan up the slope keep the eye clear of the ground ahead.
TEST(TerrainGestures, SteepGesturesKeepTheEyeClearAhead) {
    for (const Relief relief : {Relief::Cone, Relief::Cliff}) {
        GestureTest test(relief, looking(85, 13, 1500));
        test.map.setCenterClampedToGround(true); // as MLNMapView sets it with terrain
        test.render(2);
        double worst = std::numeric_limits<double>::infinity();
        test.map.setGestureInProgress(true);
        test.map.anchorCenterOnTerrain();
        const auto pivot = test.map.pickGesturePivot(test.centre());
        for (int i = 0; i < 30; ++i) {
            if (pivot) {
                test.map.zoomAroundTerrainPoint(*pivot, test.centre(), 1.5);
            }
            test.map.moveBy({0, 6});
            test.render(1);
            worst = std::min(worst, clearanceNearEye(test, 20));
        }
        test.map.setGestureInProgress(false);
        test.render(2);
        std::printf("TNV clear  %-6s pitch   85: eye over the ground ahead %8.1f m\n", reliefName(relief), worst);
        EXPECT_GE(worst, 9.9) << reliefName(relief) << ": within the 10 m clearance";
    }
}

// 287 TNV-006C a fling up the slope stops at the clearance instead of going through.
TEST(TerrainGestures, FlingUpTheSlopeKeepsTheEyeClear) {
    GestureTest test(Relief::Cone, looking(80, 13, 3000));
    test.map.setCenterClampedToGround(true); // as MLNMapView sets it with terrain
    test.render(2);
    double worst = std::numeric_limits<double>::infinity();
    for (int i = 0; i < 6; ++i) {
        test.flingHolding({test.centre().x, test.frontend.getSize().height * 0.7}, {0, 3000});
        test.render(3);
        worst = std::min(worst, clearanceNearEye(test, 20));
    }
    std::printf("TNV clear  fling  pitch   80: eye over the ground ahead %8.1f m\n", worst);
    EXPECT_GE(worst, 9.9) << "within the 10 m clearance";
}

// 287 TNV-006C with no terrain the clearance leaves the camera alone.
TEST(TerrainGestures, ClearanceWithoutTerrainLeavesTheCamera) {
    GestureTest test(Relief::Cone, looking(60, 13, 3000));
    test.map.setCenterClampedToGround(true); // as MLNMapView sets it with terrain
    test.render(2);
    test.map.getStyle().setTerrain(nullptr);
    test.render(2);
    test.map.setGestureInProgress(true);
    const double before = test.map.getCameraOptions().centerAltitude.value_or(0);
    test.map.moveBy({0, 4});
    test.render(1);
    EXPECT_NEAR(test.map.getCameraOptions().centerAltitude.value_or(0), before, 0.5);
    test.map.setGestureInProgress(false);
}
