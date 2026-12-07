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

#include <memory>
#include <string>

using namespace mln;

namespace {

// A road as the Riki map draws it: a wide pale casing under a yellow fill whose colour and
// width come from the feature's class and the zoom, east-west across flat ground.
std::string road(const std::string& fillDash, int maxzoom, int demMaxzoom) {
    return R"({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"],
            "encoding": "mapbox", "maxzoom": )" +
           std::to_string(demMaxzoom) + R"(, "tileSize": 256},
    "road": {"type": "geojson", "maxzoom": )" +
           std::to_string(maxzoom) + R"(,
             "data": {"type": "Feature", "properties": {"class": "secondary"},
                      "geometry": {"type": "LineString", "coordinates": [[9.99, 46.0], [10.01, 46.0]]}}}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "ground", "type": "background", "paint": {"background-color": "#204020"}},
    {"id": "casing", "type": "line", "source": "road",
     "paint": {"line-color": "#f0f0f0",
               "line-width": ["interpolate", ["exponential", 1.5], ["zoom"], 12, 4, 18, 40]}},
    {"id": "fill", "type": "line", "source": "road",
     "paint": {"line-color": ["match", ["get", "class"], "secondary", "#ffd000", "#808080"],
               "line-width": ["interpolate", ["exponential", 1.5], ["zoom"], 12, 2, 18, 30])" +
           fillDash + R"(}}
  ]
})";
}

// Ground `metres` high; every DEM tile is the same, so a slope would step at their edges
std::string demTile(double metres) {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        const auto code = static_cast<uint32_t>((metres + 10000.0) * 10.0);
        uint8_t* px = image.data.get() + i * 4;
        px[0] = static_cast<uint8_t>(code >> 16);
        px[1] = static_cast<uint8_t>(code >> 8);
        px[2] = static_cast<uint8_t>(code);
        px[3] = 255;
    }
    return encodePNG(image);
}

struct Scene {
    bool drawnOver = false;
    bool hidden = false;
    double pitch = 0.0;
    std::string fillDash{};
    double metres = 0.0;
    double zoom = 16.9;
    int maxzoom = 16;
    bool switched = false;
    int keptTenths = 8;
    int demMaxzoom = 11;
    double longitude = 10.0;
    uint32_t size = 256;
};

PremultipliedImage render(const Scene& scene) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string dem = demTile(scene.metres);
    fileSource->tileResponse = [&](const Resource&) {
        Response res;
        res.data = std::make_shared<std::string>(dem);
        return res;
    };
    HeadlessFrontend frontend{{scene.size, scene.size}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    map.getStyle().loadJSON(road(scene.fillDash, scene.maxzoom, scene.demMaxzoom));
    const auto stand = [&] {
        for (const auto* id : {"casing", "fill"}) {
            map.getStyle().getLayer(id)->setDrawnOverTerrain(scene.drawnOver);
            map.getStyle().getLayer(id)->setHiddenByTerrain(scene.hidden);
        }
    };
    if (!scene.switched) {
        stand();
    }
    map.jumpTo(CameraOptions().withCenter(LatLng{46.0, scene.longitude}).withZoom(scene.zoom).withPitch(scene.pitch));

    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }
    if (scene.switched) {
        stand();
        for (int i = 0; i < 4; ++i) {
            loop.runOnce();
            image = frontend.render(map).image;
        }
    }
    return image;
}

// Yellow pixels and pale pixels down the middle column, where the road crosses it
struct Count {
    int yellow = 0;
    int pale = 0;
};

Count middle(const PremultipliedImage& image) {
    Count count;
    for (uint32_t y = 0; y < image.size.height; ++y) {
        for (uint32_t x = image.size.width / 2 - 8; x < image.size.width / 2 + 8; ++x) {
            const uint8_t* px = image.data.get() + (y * image.size.width + x) * 4;
            count.yellow += px[0] > 200 && px[1] > 160 && px[2] < 80 ? 1 : 0;
            count.pale += px[0] > 220 && px[1] > 220 && px[2] > 220 ? 1 : 0;
        }
    }
    return count;
}

void expectLikeDraped(const Scene& scene) {
    auto draped = scene;
    draped.drawnOver = false;
    draped.hidden = false;
    const auto flat = middle(render(draped));
    const auto over = middle(render(scene));
    ASSERT_GT(flat.yellow, 40) << "the draped road shows no fill";
    EXPECT_GE(over.yellow, flat.yellow * scene.keptTenths / 10) << "the fill lost its colour or sits under the casing";
    EXPECT_LE(over.pale, flat.pale * 13 / 10 + 32) << "the casing drew wider or over the fill";
}

} // namespace

#if MLN_RENDER_BACKEND_METAL
#define METAL_ONLY()
#else
#define METAL_ONLY() GTEST_SKIP() << "only Metal's line shaders read the height model"
#endif

// 220 ABkW a road standing on the terrain looks as it did draped
TEST(TerrainRoadOver, AStandingRoadKeepsItsFillOverItsCasing) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true});
}

// 220 ABkW tipped, from z14 tiles as the base map's, the casing's depth hid half the fill
TEST(TerrainRoadOver, ATippedHiddenRoadKeepsItsFillOverItsCasing) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true, .hidden = true, .pitch = 60.0, .maxzoom = 14});
}

// 220 ABkW the app stands the roads once the terrain lifts, over tiles already drawn
TEST(TerrainRoadOver, ARoadStoodUpAfterItWasDrawnKeepsItsFill) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true, .hidden = true, .pitch = 45.0, .maxzoom = 14, .switched = true});
}

// 220 ABkW a dashed path's dashes stay over its casing; their phase differs from the drape's
TEST(TerrainRoadOver, ATippedPathKeepsItsDashesOverItsCasing) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true,
                      .hidden = true,
                      .pitch = 60.0,
                      .fillDash = R"(, "line-dasharray": [2, 1])",
                      .maxzoom = 14,
                      .keptTenths = 5});
}

// 220 ABkW road 503 runs 400 m up in the Malé Karpaty
TEST(TerrainRoadOver, ARoadHighUpKeepsItsFill) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true, .hidden = true, .metres = 400.0, .zoom = 14.5});
}

// 220 ABkW the height model goes to z16 and the roads stop at z14: no DEM tile covered a
// road tile, so it was drawn at sea level, under the ground
TEST(TerrainRoadOver, ARoadFromCoarserTilesThanItsHeightsStandsOnTheGround) {
    METAL_ONLY();
    expectLikeDraped(
        {.drawnOver = true, .hidden = true, .metres = 400.0, .zoom = 14.5, .maxzoom = 12, .demMaxzoom = 16});
}

// 220 ABkW on TuTuTu the tile masks, flat at sea level, cut every road on high ground away
TEST(TerrainRoadOver, ARoadHighUpUnderManyTilesStaysInView) {
    METAL_ONLY();
    expectLikeDraped({.drawnOver = true, .pitch = 60.0, .metres = 400.0, .zoom = 15.5, .demMaxzoom = 14, .size = 1024});
}
