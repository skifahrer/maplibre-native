#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/layer.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>
#include <mln/util/mat4.hpp>
#include <mln/renderer/layers/line_layer_tweaker.hpp>

#include <memory>
#include <string>

using namespace mln;

namespace {

// A red line north-south west of the center, under a blue building that covers it, on
// flat ground at sea level, seen straight down at zoom 16. A tall one fills the view.
std::string routeUnderABuilding(const std::string& linePaint, bool lineFirst = false, int height = 200) {
    const std::string building = R"({"id": "building", "type": "fill-extrusion", "source": "building",
     "paint": {"fill-extrusion-color": "blue", "fill-extrusion-height": )" +
                                 std::to_string(height) + "}}";
    const std::string line = R"({"id": "line", "type": "line", "source": "line",
     "paint": {"line-width": 16, "line-color": "red")" +
                             linePaint + "}}";
    return R"({
  "version": 8,
  "sources": {
    "dem": {
      "type": "raster-dem",
      "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"],
      "encoding": "mapbox",
      "maxzoom": 11,
      "tileSize": 256
    },
    "line": {
      "type": "geojson",
      "maxzoom": 16,
      "lineMetrics": true,
      "data": {"type": "LineString", "coordinates": [[9.9995, 45.99], [9.9995, 46.01]]}
    },
    "building": {
      "type": "geojson",
      "maxzoom": 16,
      "data": {"type": "Polygon", "coordinates": [[[9.9990, 45.9995], [10.0000, 45.9995],
                                                   [10.0000, 46.0005], [9.9990, 46.0005], [9.9990, 45.9995]]]}
    }
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [)" +
           (lineFirst ? line + ",\n" + building : building + ",\n" + line) + R"(]
})";
}

std::string seaLevelDEMTile() {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        uint8_t* px = image.data.get() + i * 4;
        px[0] = 1;
        px[1] = 134;
        px[2] = 160;
        px[3] = 255;
    }
    return encodePNG(image);
}

// Red pixels in the band where the line runs, inside the building's square
struct Line {
    bool drawnOver = false;
    bool hidden = false;
    bool first = false;
    int height = 200;
};

// Red pixels in a band of the image, where the line runs
int redIn(const PremultipliedImage& image, uint32_t fromY, uint32_t toY) {
    int red = 0;
    for (uint32_t y = fromY; y < toY; ++y) {
        for (uint32_t x = 70; x < 92; ++x) {
            const uint8_t* px = image.data.get() + (y * image.size.width + x) * 4;
            red += px[0] > 150 && px[2] < 90 ? 1 : 0;
        }
    }
    return red;
}

PremultipliedImage render(const Line& line, const std::string& linePaint = "");

int redOverTheBuilding(bool drawnOver, const std::string& linePaint = "") {
    return redIn(render({.drawnOver = drawnOver}, linePaint), 100, 156);
}

PremultipliedImage render(const Line& line, const std::string& linePaint) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string dem = seaLevelDEMTile();
    fileSource->tileResponse = [&](const Resource&) {
        Response res;
        res.data = std::make_shared<std::string>(dem);
        return res;
    };
    HeadlessFrontend frontend{{256, 256}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    map.getStyle().loadJSON(routeUnderABuilding(linePaint, line.first, line.height));
    map.getStyle().getLayer("line")->setDrawnOverTerrain(line.drawnOver);
    map.getStyle().getLayer("line")->setHiddenByTerrain(line.hidden);
    map.jumpTo(CameraOptions().withCenter(LatLng{46.0, 10.0}).withZoom(16.0).withPitch(0.0));

    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }

    return image;
}

} // namespace

// 170 AI8x: under terrain a route was draped, so the buildings it passed covered it
TEST(TerrainLineOver, ARouteDrawnOverTerrainShowsOverBuildings) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shader reads the height model";
#endif
    EXPECT_LT(redOverTheBuilding(false), 50) << "the building no longer covers a draped line";
    EXPECT_GT(redOverTheBuilding(true), 500);
}

const std::string dashed = R"(, "line-dasharray": [2, 1])";

// 217 ABkW a dashed line, as a path is drawn, stands over the terrain too
TEST(TerrainLineOver, ADashedLineStandsOverTerrain) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shaders read the height model";
#endif
    EXPECT_LT(redOverTheBuilding(false, dashed), 50) << "the building no longer covers a draped line";
    EXPECT_GT(redOverTheBuilding(true, dashed), 250) << "two thirds of the line are dashes";
}

// 170 217 only the plain and dashed line shaders read the height model; a gradient stays draped
TEST(TerrainLineOver, AGradientLineStaysDraped) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shaders read the height model";
#endif
    const std::string gradient =
        R"(, "line-gradient": ["interpolate", ["linear"], ["line-progress"], 0, "red", 1, "red"])";
    EXPECT_LT(redOverTheBuilding(true, gradient), 50);
}

// 217 ABkW a dashed path over terrain goes under the house and shows on open ground
TEST(TerrainLineOver, ADashedPathHidesUnderABuildingAndShowsOnOpenGround) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shaders read the height model";
#endif
    const auto draped = render({.height = 20}, dashed);
    const auto path = render({.drawnOver = true, .hidden = true, .height = 20}, dashed);
    EXPECT_LT(redIn(path, 100, 156), 50);
    const int open = redIn(draped, 10, 66) + redIn(draped, 190, 246);
    EXPECT_GT(open, 500);
    EXPECT_GE(redIn(path, 10, 66) + redIn(path, 190, 246), open * 9 / 10);
}

// 215 ABkW a road over terrain goes under the house in front of it
TEST(TerrainLineOver, ARoadOverTerrainHidesUnderABuilding) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shader reads the height model";
#endif
    EXPECT_LT(redIn(render({.drawnOver = true, .hidden = true, .height = 20}), 100, 156), 50)
        << "the road tested no depth";
    EXPECT_LT(redIn(render({.drawnOver = true, .hidden = true, .first = true, .height = 20}), 100, 156), 50)
        << "the building drawn after the road did not cover it";
}

// 215 ABkW on open ground the mesh under a road over terrain never covers it
TEST(TerrainLineOver, ARoadOverTerrainShowsOnOpenGround) {
#if !MLN_RENDER_BACKEND_METAL
    GTEST_SKIP() << "only Metal's line shader reads the height model";
#endif
    const auto draped = render({.height = 20});
    const auto road = render({.drawnOver = true, .hidden = true, .height = 20});
    const int open = redIn(draped, 10, 66) + redIn(draped, 190, 246);
    EXPECT_GT(open, 1000);
    EXPECT_GE(redIn(road, 10, 66) + redIn(road, 190, 246), open);
}

// 215 ABkW the eye's clip z: where w is 0 under the same projection
TEST(TerrainLineOver, TheEyeLiesAtWZero) {
    mat4 perspective;
    matrix::perspective(perspective, 0.6435, 1.0, 1.0, 1000.0);
    mat4 view;
    matrix::identity(view);
    matrix::rotate_x(view, view, 0.8);
    matrix::translate(view, view, 30.0, -20.0, -400.0);
    mat4 projection;
    matrix::multiply(projection, perspective, view);
    mat4 inverse;
    ASSERT_FALSE(matrix::invert(inverse, view)) << "it returns whether it failed";
    vec4 eye = {{0, 0, 0, 1}};
    matrix::transformMat4(eye, eye, inverse);
    matrix::transformMat4(eye, eye, projection);
    EXPECT_NEAR(eye[3], 0.0, 1e-6);
    EXPECT_NEAR(eyeClipZ(projection), eye[2], 1e-3);
}
