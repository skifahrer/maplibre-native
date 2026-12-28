#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/image.hpp>
#include <mln/style/layers/fill_layer.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/projection.hpp>
#include <mln/util/run_loop.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <thread>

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

// Half red relief on white ground. The point's tile is of zoom 12, the ground's of zoom 13, so the
// point asks for heights one level coarser than those loaded.
std::string style(const LatLng& middle, bool point) {
    const auto at = std::to_string(middle.longitude()) + ", " + std::to_string(middle.latitude());
    return R"STYLE({
  "version": 8,
  "transition": {"duration": 0, "delay": 0},
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"], "encoding": "mapbox",
            "maxzoom": 13, "tileSize": 256},
    "point": {"type": "geojson", "maxzoom": 12, "data": {"type": "Point", "coordinates": [)STYLE" +
           at + R"STYLE(]}},
    "land": {"type": "geojson", "data": {"type": "Polygon", "coordinates":
             [[[5, 42], [17, 42], [17, 50], [5, 50], [5, 42]]]}}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "#ffffff"}},
    {"id": "land", "type": "fill", "source": "land", "paint": {"fill-color": "#ffffff", "fill-opacity": 0.5}},
    {"id": "relief", "type": "color-relief", "source": "dem", "paint": {"color-relief-color":
     ["interpolate", ["linear"], ["elevation"], -100, "rgba(255, 0, 0, 0.5)", 100, "rgba(255, 0, 0, 0.5)"]}})STYLE" +
           (point ? R"STYLE(,
    {"id": "point", "type": "symbol", "source": "point", "layout": {"icon-image": "clear"}})STYLE"
                  : "") +
           R"STYLE(
  ]})STYLE";
}

struct Seen {
    int most = 0;            // pixels under two reliefs, in the frame that has most of them
    int single = 0;          // pixels under one, in the last frame
    std::set<int> demZooms; // zooms of the heights asked for
};

Seen look(bool point) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    Seen seen;
    fileSource->tileResponse = [&, dem = seaLevel()](const Resource& resource) {
        seen.demZooms.insert(resource.tileData->z);
        Response res;
        res.data = std::make_shared<std::string>(dem);
        return res;
    };
    HeadlessFrontend frontend{{1024, 1024}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.setPrefetchZoomDelta(0);
    // the middle of one tile of zoom 12, so that all four of its children are in the view
    const LatLngBounds tile(CanonicalTileID(12, 2173, 1457));
    const LatLng middle{(tile.north() + tile.south()) / 2, (tile.east() + tile.west()) / 2};
    map.getStyle().loadJSON(style(middle, point));
    PremultipliedImage clear({8, 8});
    clear.fill(0);
    map.getStyle().addImage(std::make_unique<style::Image>("clear", std::move(clear), 1.0f));
    map.jumpTo(CameraOptions().withCenter(middle).withZoom(12.3));

    for (int i = 0; i < 80; ++i) {
        // the land's new look paints each square again, as a layer that arrives late does
        static_cast<style::FillLayer*>(map.getStyle().getLayer("land"))->setFillOpacity(i % 2 ? 0.5f : 0.6f);
        for (int turn = 0; turn < 3; ++turn) {
            loop.runOnce();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        gfx::BackendScope scope{*frontend.getBackend()};
        frontend.renderFrame();
        const auto image = frontend.readStillImage();
        int doubled = 0;
        seen.single = 0;
        for (size_t at = 0; at < image.bytes(); at += 4) {
            // half red over white leaves 128 of the green, twice leaves 64
            doubled += image.data[at + 1] < 96 && image.data[at] > 200 ? 1 : 0;
            seen.single += image.data[at + 1] >= 96 && image.data[at + 1] < 160 ? 1 : 0;
        }
        seen.most = std::max(seen.most, doubled);
    }
    return seen;
}

} // namespace

// 336 a point asks for its own tile's heights, which lay over the four finer ones already drawn
TEST(TerrainDrape, HeightsUnderFinerOnesAreNotDrawnOverThem) {
    const auto plain = look(/*point=*/false);
    ASSERT_GT(plain.single, 1024 * 1024 / 2) << "the relief does not cover the view";
    ASSERT_EQ(plain.demZooms.count(12), 0u) << "the coarse heights are asked for without the point";
    EXPECT_EQ(plain.most, 0);

    const auto asked = look(/*point=*/true);
    ASSERT_EQ(asked.demZooms.count(12), 1u) << "the point did not ask for its tile's heights";
    ASSERT_GT(asked.single, 1024 * 1024 / 2);
    EXPECT_EQ(asked.most, 0) << "pixels under two reliefs";
}
