#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/image.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/projection.hpp>
#include <mln/util/run_loop.hpp>

#include <cmath>
#include <string>
#include <utility>

using namespace mln;

namespace {

// Symbol occlusion behind 3D terrain, checked in pixels on a scene whose DEM is generated here, so
// it does not depend on fixture tiles (the terrain/occlusion-debug render test asks for DEM tiles
// no fixture set has). A flat plain at sea level with a 3000 m ridge across it 2-3 km north of the
// centre; the camera looks north at pitch 60 from ~5 km up. One red icon stands at the centre, in
// front of the ridge, and one 5 km north, behind it: the line of sight to it passes the ridge
// about 1 km up, so the depth pass must hide it.
constexpr double centreLat = 46.0;
constexpr double centreLon = 10.0;
constexpr double metresPerDegreeLat = 111195.0;
constexpr double ridgeSouthLat = centreLat + 2000.0 / metresPerDegreeLat;
constexpr double ridgeNorthLat = centreLat + 3000.0 / metresPerDegreeLat;
constexpr double ridgeMetres = 3000.0;
constexpr double behindLat = centreLat + 5000.0 / metresPerDegreeLat;
constexpr uint32_t demTileSize = 256;

// Terrain-RGB: elevation = -10000 + (R * 65536 + G * 256 + B) * 0.1
void encodeHeight(uint8_t* px, double metres) {
    const auto value = static_cast<uint32_t>(std::lround((metres + 10000.0) * 10.0));
    px[0] = static_cast<uint8_t>(value >> 16);
    px[1] = static_cast<uint8_t>((value >> 8) & 0xff);
    px[2] = static_cast<uint8_t>(value & 0xff);
    px[3] = 255;
}

std::string makeRidgeTile(const CanonicalTileID& id, double height = ridgeMetres) {
    PremultipliedImage image({demTileSize, demTileSize});
    const double tiles = std::pow(2.0, id.z);
    for (uint32_t y = 0; y < demTileSize; ++y) {
        // Latitude of the texel row's centre
        const double worldY = (id.y + (y + 0.5) / demTileSize) / tiles;
        const double lat = util::rad2deg(std::atan(std::sinh(M_PI * (1.0 - 2.0 * worldY))));
        const double metres = lat >= ridgeSouthLat && lat <= ridgeNorthLat ? height : 0.0;
        for (uint32_t x = 0; x < demTileSize; ++x) {
            encodeHeight(image.data.get() + (y * demTileSize + x) * 4, metres);
        }
    }
    return encodePNG(image);
}

const std::string occlusionStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {
      "type": "raster-dem",
      "tiles": ["http://example.com/{z}-{x}-{y}.png"],
      "encoding": "mapbox",
      "maxzoom": 12,
      "tileSize": 256
    },
    "icons": {
      "type": "geojson",
      "data": {
        "type": "FeatureCollection",
        "features": [
          {"type": "Feature", "properties": {}, "geometry": {"type": "Point", "coordinates": [10.0, 46.0]}},
          {"type": "Feature", "properties": {}, "geometry": {"type": "Point", "coordinates": [10.0, BEHIND_LAT]}}
        ]
      }
    }
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "white"}},
    {"id": "icons", "type": "symbol", "source": "icons",
     "layout": {"icon-image": "dot", "icon-allow-overlap": true, "icon-ignore-placement": true}}
  ]
})STYLE";

// Whether any pixel within `radius` of `point` is the icons' red
bool redNear(const PremultipliedImage& image, const ScreenCoordinate& point, int radius) {
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const int x = static_cast<int>(std::lround(point.x)) + dx;
            const int y = static_cast<int>(std::lround(point.y)) + dy;
            if (x < 0 || y < 0 || std::cmp_greater_equal(x, image.size.width) ||
                std::cmp_greater_equal(y, image.size.height)) {
                continue;
            }
            const uint8_t* px = image.data.get() + (static_cast<size_t>(y) * image.size.width + x) * 4;
            if (px[0] > 200 && px[1] < 80 && px[2] < 80) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

TEST(TerrainOcclusion, AnIconBehindARidgeIsHidden) {
    // 120: off Metal the depth test against terrain culled the icon in front of the ridge too.
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(makeRidgeTile({static_cast<uint8_t>(resource.tileData->z),
                                                                static_cast<uint32_t>(resource.tileData->x),
                                                                static_cast<uint32_t>(resource.tileData->y)}));
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));

    std::string style = occlusionStyle;
    style.replace(style.find("BEHIND_LAT"), std::string("BEHIND_LAT").size(), std::to_string(behindLat));
    map.getStyle().loadJSON(style);
    PremultipliedImage dot({12, 12});
    for (uint32_t i = 0; i < 12 * 12; ++i) {
        dot.data[i * 4 + 0] = 255;
        dot.data[i * 4 + 1] = 0;
        dot.data[i * 4 + 2] = 0;
        dot.data[i * 4 + 3] = 255;
    }
    map.getStyle().addImage(std::make_unique<style::Image>("dot", std::move(dot), 1.0f));
    map.jumpTo(
        CameraOptions().withCenter(LatLng{centreLat, centreLon}).withZoom(12.0).withPitch(60.0).withBearing(0.0));

    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }

    // Both stand on sea-level ground, so their sea-level positions are where they are drawn
    const ScreenCoordinate front = map.pixelForLatLng(LatLng{centreLat, centreLon});
    const ScreenCoordinate behind = map.pixelForLatLng(LatLng{behindLat, centreLon});
    ASSERT_GT(front.y - behind.y, 20.0); // the far icon sits higher up the screen, inside it
    ASSERT_GT(behind.y, 10.0);

    EXPECT_TRUE(redNear(image, front, 4)) << "the icon in front of the ridge is drawn";
    EXPECT_FALSE(redNear(image, behind, 4)) << "the icon behind the ridge is hidden";
}

namespace {

// The same two points drawn as red circles ...
const std::string circleLayer = R"({"id": "icons", "type": "circle", "source": "icons",
     "paint": {"circle-color": "#ff0000", "circle-radius": 6, "circle-opacity": 1}})";

// ... and as a heatmap: a kernel behind the ridge must not add to the density that is drawn
const std::string heatmapLayer = R"JSON({"id": "icons", "type": "heatmap", "source": "icons",
     "paint": {"heatmap-radius": 12, "heatmap-intensity": 8, "heatmap-opacity": 1,
               "heatmap-color": ["interpolate", ["linear"], ["heatmap-density"],
                                 0, "rgba(255,0,0,0)", 0.3, "rgb(255,0,0)", 1, "rgb(255,0,0)"]}})JSON";

// Renders the scene above with `layer` in place of the symbol layer and checks the near point is drawn and the far
// one hidden
void expectOnlyTheNearPointIsDrawn(const std::string& layer) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(makeRidgeTile({static_cast<uint8_t>(resource.tileData->z),
                                                                static_cast<uint32_t>(resource.tileData->x),
                                                                static_cast<uint32_t>(resource.tileData->y)}));
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));

    std::string style = occlusionStyle;
    const size_t layerStart = style.find(R"({"id": "icons")");
    const size_t layerEnd = style.find("}}\n  ]", layerStart);
    ASSERT_NE(layerStart, std::string::npos);
    ASSERT_NE(layerEnd, std::string::npos);
    style.replace(layerStart, layerEnd + 2 - layerStart, layer);
    style.replace(style.find("BEHIND_LAT"), std::string("BEHIND_LAT").size(), std::to_string(behindLat));
    map.getStyle().loadJSON(style);
    map.jumpTo(
        CameraOptions().withCenter(LatLng{centreLat, centreLon}).withZoom(12.0).withPitch(60.0).withBearing(0.0));

    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }

    const ScreenCoordinate front = map.pixelForLatLng(LatLng{centreLat, centreLon});
    const ScreenCoordinate behind = map.pixelForLatLng(LatLng{behindLat, centreLon});
    ASSERT_GT(front.y - behind.y, 20.0);
    ASSERT_GT(behind.y, 10.0);

    EXPECT_TRUE(redNear(image, front, 4)) << "the point in front of the ridge is drawn";
    EXPECT_FALSE(redNear(image, behind, 4)) << "the point behind the ridge is hidden";
}

} // namespace

TEST(TerrainOcclusion, ACircleBehindARidgeIsHidden) {
    expectOnlyTheNearPointIsDrawn(circleLayer);
}

TEST(TerrainOcclusion, AHeatmapBehindARidgeIsHidden) {
    expectOnlyTheNearPointIsDrawn(heatmapLayer);
}

namespace {

struct Scene {
    double ridgeMetres = 0.0;
    double drawDistance = 0.0;
    std::string layer{};
    std::string points{}; // GeoJSON features
};

std::string pointAt(double metresNorth, double metresEast) {
    const double lat = centreLat + metresNorth / metresPerDegreeLat;
    const double lon = centreLon + metresEast / (metresPerDegreeLat * std::cos(util::deg2rad(centreLat)));
    return R"({"type": "Feature", "properties": {}, "geometry": {"type": "Point", "coordinates": [)" +
           std::to_string(lon) + "," + std::to_string(lat) + "]}}";
}

// The scene above with a ridge of any height; `check` is given the last frame and the map that drew it.
template <typename Check>
void renderScene(const Scene& scene, Check check) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(makeRidgeTile({static_cast<uint8_t>(resource.tileData->z),
                                                                static_cast<uint32_t>(resource.tileData->x),
                                                                static_cast<uint32_t>(resource.tileData->y)},
                                                               scene.ridgeMetres));
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    map.getStyle().loadJSON(
        R"({"version": 8, "sources": {
            "dem": {"type": "raster-dem", "tiles": ["http://example.com/{z}-{x}-{y}.png"],
                    "encoding": "mapbox", "maxzoom": 12, "tileSize": 256},
            "icons": {"type": "geojson", "data": {"type": "FeatureCollection", "features": [)" +
        scene.points + R"(]}}},
          "terrain": {"source": "dem", "exaggeration": 1.0},
          "layers": [{"id": "background", "type": "background", "paint": {"background-color": "white"}},)" +
        scene.layer + "]}");
    PremultipliedImage dot({8, 8});
    for (uint32_t i = 0; i < 8 * 8; ++i) {
        dot.data[i * 4 + 0] = 255;
        dot.data[i * 4 + 1] = 0;
        dot.data[i * 4 + 2] = 0;
        dot.data[i * 4 + 3] = 255;
    }
    map.getStyle().addImage(std::make_unique<style::Image>("dot", std::move(dot), 1.0f));
    map.setDrawDistance(scene.drawDistance);
    map.jumpTo(
        CameraOptions().withCenter(LatLng{centreLat, centreLon}).withZoom(12.0).withPitch(60.0).withBearing(0.0));
    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }
    check(image, map);
}

int redPixels(const PremultipliedImage& image) {
    int count = 0;
    for (size_t i = 0; i < image.bytes(); i += 4) {
        count += image.data[i] > 200 && image.data[i + 1] < 80 && image.data[i + 2] < 80;
    }
    return count;
}

const std::string iconLayer = R"({"id": "icons", "type": "symbol", "source": "icons",
     "layout": {"icon-image": "dot", "icon-allow-overlap": true, "icon-ignore-placement": true}})";
const std::string smallCircleLayer = R"({"id": "icons", "type": "circle", "source": "icons",
     "paint": {"circle-color": "#ff0000", "circle-radius": 4, "circle-opacity": 1,
               "circle-pitch-scale": "viewport"}})";

// A row of points on the plain, from hidden by the ridge to in sight above its crest.
void expectEachWholeOrGone(const std::string& layer) {
    constexpr int points = 32;
    const auto metresNorth = [](int i) {
        return 8000.0 + i * 150.0;
    };
    const auto metresEast = [](int i) {
        return (i - points / 2) * 280.0;
    };
    Scene scene{.ridgeMetres = 2000.0, .layer = layer};
    for (int i = 0; i < points; ++i) {
        scene.points += (i ? "," : "") + pointAt(metresNorth(i), metresEast(i));
    }
    renderScene(scene, [&](const PremultipliedImage& image, const Map& map) {
        int whole = 0;
        int gone = 0;
        for (int i = 0; i < points; ++i) {
            const auto at = map.pixelForLatLng(
                {centreLat + metresNorth(i) / metresPerDegreeLat,
                 centreLon + metresEast(i) / (metresPerDegreeLat * std::cos(util::deg2rad(centreLat)))});
            ASSERT_GT(at.x, 0.0);
            ASSERT_LT(at.x, 511.0);
            ASSERT_GT(at.y, 0.0);
            const auto offset = (static_cast<size_t>(at.y) * image.size.width + static_cast<size_t>(at.x)) * 4;
            const int green = image.data[offset + 1];
            EXPECT_TRUE(green < 30 || green > 225) << "point " << i << " is drawn at part strength: " << green;
            whole += green < 30;
            gone += green > 225;
        }
        EXPECT_GT(whole, 3) << "points in sight above the crest are drawn";
        EXPECT_GT(gone, 3) << "points behind the ridge are hidden";
    });
}

// A point past the draw distance stands on ground that is not drawn.
void expectNoneOverTheSky(const std::string& layer) {
    Scene scene{.layer = layer, .points = pointAt(12000.0, 0.0)};
    renderScene(scene, [](const PremultipliedImage& image, const Map&) {
        EXPECT_GT(redPixels(image), 20) << "the point is drawn while its ground is";
    });
    scene.drawDistance = 12000.0;
    renderScene(scene, [](const PremultipliedImage& image, const Map&) {
        EXPECT_EQ(redPixels(image), 0) << "the point floats in the sky";
    });
}

} // namespace

// 323: on OpenGL and Vulkan a name just under a ridge's crest showed at half strength
TEST(TerrainOcclusion, AnIconBehindACrestIsWholeOrGone) {
    expectEachWholeOrGone(iconLayer);
}

// 323
TEST(TerrainOcclusion, ACircleBehindACrestIsWholeOrGone) {
    expectEachWholeOrGone(smallCircleLayer);
}

// 323: a name goes with its ground, never left in the sky past the draw distance
TEST(TerrainOcclusion, AnIconOverNoDrawnTerrainIsHidden) {
    expectNoneOverTheSky(iconLayer);
}

// 323
TEST(TerrainOcclusion, ACircleOverNoDrawnTerrainIsHidden) {
    expectNoneOverTheSky(smallCircleLayer);
}

// 323: the ground a name stands on never hides it, on a slope's edge too
TEST(TerrainOcclusion, AnIconOnTheCrestIsWhole) {
    for (const double metresNorth : {2100.0, 2500.0, 2900.0}) {
        Scene scene{.ridgeMetres = 2000.0, .layer = iconLayer, .points = pointAt(metresNorth, 0.0)};
        renderScene(scene, [&](const PremultipliedImage& image, const Map&) {
            EXPECT_GE(redPixels(image), 49) << metresNorth << " m north";
        });
    }
}

// 323: the ground decides by the anchor alone, so a nearer slope cuts nothing off
TEST(TerrainOcclusion, AnIconHangingOverANearerRidgeIsWhole) {
    const std::string hanging = R"({"id": "icons", "type": "symbol", "source": "icons",
         "layout": {"icon-image": "dot", "icon-offset": [0, 12], "icon-allow-overlap": true,
                    "icon-ignore-placement": true}})";
    // in sight just above the crest, its icon hanging over the ridge
    Scene scene{.layer = hanging, .points = pointAt(12000.0, 0.0)};
    int flat = 0;
    renderScene(scene, [&](const PremultipliedImage& image, const Map&) { flat = redPixels(image); });
    EXPECT_GT(flat, 20);
    scene.ridgeMetres = 2000.0;
    renderScene(scene, [&](const PremultipliedImage& image, const Map&) { EXPECT_EQ(redPixels(image), flat); });
}

// 332 with data to z13 and the ground drawn at z15 no height tile of the icon's own zoom ever loaded,
// so a summit's name lay deep inside its mountain and was hidden
TEST(TerrainOcclusion, AnIconFromCoarserTilesThanItsGroundStandsOnIt) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    // a mountain that coarse tiles flatten
    fileSource->tileResponse = [](const Resource& resource) {
        PremultipliedImage image({demTileSize, demTileSize});
        for (uint32_t i = 0; i < demTileSize * demTileSize; ++i) {
            encodeHeight(image.data.get() + i * 4, resource.tileData->z < 13 ? 0.0 : 200.0);
        }
        Response res;
        res.data = std::make_shared<std::string>(encodePNG(image));
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));

    std::string style = occlusionStyle;
    const auto put = [&](const std::string& from, const std::string& to) {
        style.replace(style.find(from), from.size(), to);
    };
    put("BEHIND_LAT", std::to_string(behindLat));
    put("\"maxzoom\": 12", "\"maxzoom\": 15");
    put("\"type\": \"geojson\",", "\"type\": \"geojson\", \"maxzoom\": 13,");
    map.getStyle().loadJSON(style);
    PremultipliedImage dot({12, 12});
    for (uint32_t i = 0; i < 12 * 12; ++i) {
        dot.data[i * 4 + 0] = 255;
        dot.data[i * 4 + 1] = 0;
        dot.data[i * 4 + 2] = 0;
        dot.data[i * 4 + 3] = 255;
    }
    map.getStyle().addImage(std::make_unique<style::Image>("dot", std::move(dot), 1.0f));
    map.jumpTo(CameraOptions().withCenter(LatLng{centreLat, centreLon}).withZoom(15.0).withPitch(60.0));

    PremultipliedImage image;
    for (int i = 0; i < 8; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }
    EXPECT_GE(redPixels(image), 90);
}

namespace {

// An icon on a pointed summit against the sky, or as far `behind` it (a share of the distance) on a
// needle the coarser mesh misses, just under the line from the eye over the summit.
PremultipliedImage iconOverAPointedSummit(double behind) {
    constexpr double summitMetres = 3500.0;
    constexpr double eyeMetres = 1770.0;
    constexpr double eyeToCentre = 10050.0;
    // no grid of the mesh has a point on the summit
    constexpr double summitNorth = 4370.0;
    constexpr double summitEast = 430.0;
    const double needleNorth = (eyeToCentre + summitNorth) * (1.0 + behind) - eyeToCentre;
    const double needleEast = summitEast * (1.0 + behind);
    const double needleMetres = eyeMetres + (summitMetres - 40.0 - eyeMetres) * (1.0 + behind);
    const double metresPerDegreeLon = metresPerDegreeLat * std::cos(util::deg2rad(centreLat));
    const auto cone = [](double north, double east, double metres, double foot) {
        return metres * (1.0 - std::hypot(north, east) / foot);
    };
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        PremultipliedImage image({demTileSize, demTileSize});
        const double tiles = std::pow(2.0, resource.tileData->z);
        for (uint32_t y = 0; y < demTileSize; ++y) {
            const double worldY = (resource.tileData->y + (y + 0.5) / demTileSize) / tiles;
            const double lat = util::rad2deg(std::atan(std::sinh(M_PI * (1.0 - 2.0 * worldY))));
            const double north = (lat - centreLat) * metresPerDegreeLat;
            for (uint32_t x = 0; x < demTileSize; ++x) {
                const double lon = (resource.tileData->x + (x + 0.5) / demTileSize) / tiles * 360.0 - 180.0;
                const double east = (lon - centreLon) * metresPerDegreeLon;
                double metres = std::max(0.0, cone(north - summitNorth, east - summitEast, summitMetres, 2500.0));
                if (behind > 0.0 && std::hypot(north - needleNorth, east - needleEast) < 60.0) {
                    metres = needleMetres;
                }
                encodeHeight(image.data.get() + (y * demTileSize + x) * 4, metres);
            }
        }
        Response res;
        res.data = std::make_shared<std::string>(encodePNG(image));
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    std::string style = occlusionStyle;
    const std::string first = "[10.0, 46.0]";
    style.replace(style.find(first),
                  first.size(),
                  "[" + std::to_string(centreLon + needleEast / metresPerDegreeLon) + ", " +
                      std::to_string(centreLat + needleNorth / metresPerDegreeLat) + "]");
    style.replace(style.find("BEHIND_LAT"), std::string("BEHIND_LAT").size(), std::to_string(centreLat - 1.0));
    map.getStyle().loadJSON(style);
    PremultipliedImage dot({12, 12});
    for (uint32_t i = 0; i < 12 * 12; ++i) {
        dot.data[i * 4 + 0] = 255;
        dot.data[i * 4 + 1] = 0;
        dot.data[i * 4 + 2] = 0;
        dot.data[i * 4 + 3] = 255;
    }
    map.getStyle().addImage(std::make_unique<style::Image>("dot", std::move(dot), 1.0f));
    map.setBounds(BoundOptions().withMaxPitch(85.0));
    map.jumpTo(CameraOptions().withCenter(LatLng{centreLat, centreLon}).withZoom(12.0).withPitch(80.0));
    PremultipliedImage image;
    for (int i = 0; i < 4; ++i) {
        loop.runOnce();
        image = frontend.render(map).image;
    }
    return image;
}

int redOverAPointedSummit(double behind) {
    return redPixels(iconOverAPointedSummit(behind));
}

// 255 where the icon is whole, less where it is faded, over white ground and empty sky alike.
int strongestRedOverAPointedSummit(double behind) {
    const auto image = iconOverAPointedSummit(behind);
    int strongest = 0;
    for (size_t i = 0; i < image.bytes(); i += 4) {
        strongest = std::max(strongest, static_cast<int>(image.data[i]) - static_cast<int>(image.data[i + 1]));
    }
    return strongest;
}

} // namespace

// 332 a pointed summit rises over the coarser mesh that decides what hides names: its name stood over
// the sky, and Kežmarský štít lost it as soon as nothing was behind it
TEST(TerrainOcclusion, AnIconOnAPointedSummitAgainstTheSkyIsWhole) {
    EXPECT_GE(redOverAPointedSummit(0.0), 90);
}

// 332 the ground looked for ever lower is the summit's, too near for a hut behind it
TEST(TerrainOcclusion, AnIconBehindAPointedSummitStaysHidden) {
    EXPECT_EQ(redOverAPointedSummit(0.2), 0);
}

// 338 bug: "Okruhla", a little farther than the ground below it, stood half faded against the sky.
TEST(TerrainOcclusion, AnIconAgainstTheSkyIsNeverHalfFaded) {
    const auto whole = strongestRedOverAPointedSummit(0.0);
    EXPECT_GE(whole, 250);
    for (const double behind : {0.04, 0.05, 0.06, 0.07, 0.08, 0.09}) {
        const auto red = strongestRedOverAPointedSummit(behind);
        EXPECT_TRUE(red <= 2 || red >= whole - 2) << behind << ": " << red;
    }
}
