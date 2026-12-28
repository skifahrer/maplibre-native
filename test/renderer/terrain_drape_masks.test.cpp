#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <cstdint>
#include <memory>
#include <string>

using namespace mln;

namespace {

// 0 m in Terrain-RGB
std::string seaLevel() {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        image.data[i * 4 + 0] = 1;
        image.data[i * 4 + 1] = 134;
        image.data[i * 4 + 2] = 160;
        image.data[i * 4 + 3] = 255;
    }
    return encodePNG(image);
}

// A vector tile whose layer "a" is one polygon over the whole tile.
std::string fullTile() {
    const unsigned char bytes[] = {0x1A, 0x1C, 0x0A, 0x01, 'a',  0x12, 0x12, 0x18, 0x03, 0x22,
                                   0x0E, 0x09, 0x00, 0x00, 0x1A, 0x80, 0x40, 0x00, 0x00, 0x80,
                                   0x40, 0xFF, 0x3F, 0x00, 0x0F, 0x28, 0x80, 0x20, 0x78, 0x02};
    return {reinterpret_cast<const char*>(bytes), sizeof(bytes)};
}

// Land under a source with one small tile, and a layer over both: the first mask of a frame has a
// buffer of its own. Only the land is strong enough to see.
std::string style(double north, bool patch) {
    const auto at = [](double degrees) {
        return std::to_string(degrees);
    };
    return R"STYLE({
  "version": 8,
  "transition": {"duration": 0, "delay": 0},
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"], "encoding": "mapbox",
            "maxzoom": 12, "tileSize": 512},
    "patch": {"type": "vector", "tiles": ["http://example.com/patch/{z}-{x}-{y}.pbf"], "minzoom": 16, "maxzoom": 16,
              "bounds": [11.0, )STYLE" +
           at(north) + ", 11.0005, " + at(north + 0.0005) + R"STYLE(]},
    "over": {"type": "geojson", "maxzoom": 2, "data": {"type": "Polygon", "coordinates":
             [[[5, 42], [17, 42], [17, 50], [5, 50], [5, 42]]]}},
    "land": {"type": "geojson", "maxzoom": 1, "data": {"type": "Polygon", "coordinates":
             [[[5, 42], [17, 42], [17, 50], [5, 50], [5, 42]]]}}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "#ffffff"}},
    {"id": "land", "type": "fill", "source": "land", "paint": {"fill-color": "#ff0000", "fill-opacity": 0.5}})STYLE" +
           (patch ? R"STYLE(,
    {"id": "patch", "type": "fill", "source": "patch", "source-layer": "a",
     "paint": {"fill-color": "#ff0000", "fill-opacity": 0.02}})STYLE"
                  : "") +
           R"STYLE(,
    {"id": "over", "type": "fill", "source": "over", "paint": {"fill-color": "#ff0000", "fill-opacity": 0.02}}
  ]})STYLE";
}

struct Land {
    int bare = 0;
    int patchTiles = 0;
};

Land landWith(double north, bool patch) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    Land land;
    fileSource->tileResponse = [&, dem = seaLevel(), tile = fullTile()](const Resource& resource) {
        const bool isPatch = resource.url.find("/patch/") != std::string::npos;
        land.patchTiles += isPatch ? 1 : 0;
        Response res;
        res.data = std::make_shared<std::string>(isPatch ? tile : dem);
        return res;
    };
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    // the ground's squares stop at z14, so a z16 tile covers a sixteenth of one
    map.setTerrainLoadMode(TerrainLoadMode::Performance);
    map.getStyle().loadJSON(style(north, patch));
    map.jumpTo(CameraOptions().withCenter(LatLng{46.0, 11.0}).withZoom(16.2).withPitch(60.0));
    const auto image = frontend.render(map).image;
    for (size_t i = 0; i < image.bytes(); i += 4) {
        // land over white is a light red, bare ground is white
        land.bare += image.data[i + 1] > 200 ? 1 : 0;
    }
    return land;
}

} // namespace

// 335 the land's mask was painted where the mask of the small tile above it was
TEST(TerrainDrape, OneSmallTileLeavesTheLandUnderItWhole) {
    ASSERT_EQ(landWith(46.0, /*patch=*/false).bare, 0) << "the land itself does not cover the view";
    for (const double north : {45.9985, 46.0, 46.0015, 46.004}) {
        const auto land = landWith(north, /*patch=*/true);
        EXPECT_EQ(land.patchTiles, 1) << "at " << north;
        EXPECT_EQ(land.bare, 0) << "at " << north;
    }
}
