#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/context.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/renderer_backend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <chrono>
#include <string>
#include <thread>

using namespace mln;

namespace {

const char* rasterStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"], "encoding": "mapbox",
            "maxzoom": 12, "tileSize": 256},
    "ground": {"type": "raster", "tiles": ["http://example.com/ground/{z}-{x}-{y}.png"], "maxzoom": 16,
               "tileSize": 256}
  },
  "layers": [
    {"id": "ground", "type": "raster", "source": "ground", "paint": {"raster-fade-duration": 0}},
    {"id": "ground-2", "type": "raster", "source": "ground", "paint": {"raster-fade-duration": 0, "raster-opacity": 0.5}},
    {"id": "relief", "type": "color-relief", "source": "dem",
     "paint": {"color-relief-color": ["interpolate", ["linear"], ["elevation"], 0, "blue", 1000, "red"]}}
  ]
})STYLE";

std::string tile(bool dem) {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        uint8_t* px = image.data.get() + i * 4;
        // 500 m in Terrain-RGB for the DEM, a pattern for the raster
        px[0] = dem ? 1 : static_cast<uint8_t>(i % 256);
        px[1] = dem ? 153 : 120;
        px[2] = dem ? 136 : static_cast<uint8_t>(i / 256);
        px[3] = 255;
    }
    return encodePNG(image);
}

} // namespace

// 213 7CA1 raster and colour relief layers handed every drawable its attributes again each frame,
// which rebuilt its bindings and vertex arrays for every tile of every layer though nothing changed
TEST(RasterLayerFrames, ASettledMapRebuildsNoDrawable) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string dem = tile(true);
    const std::string ground = tile(false);
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(resource.url.find("/dem/") != std::string::npos ? dem : ground);
        return res;
    };
    HeadlessFrontend frontend{{256, 256}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.getStyle().loadJSON(rasterStyle);
    map.jumpTo(CameraOptions().withCenter(LatLng{49.18, 20.12}).withZoom(12.5));
    const auto frame = [&] {
        for (int i = 0; i < 3; ++i) {
            loop.runOnce();
        }
        frontend.renderFrame();
    };
    const auto builds = [&] {
        // 216 the context is only there in its backend's scope; Metal asserts outside it
        gfx::BackendScope scope{*frontend.getBackend()};
        return frontend.getBackend()->getContext().renderingStats().numAttributeBuilds;
    };

    // settled once loading has built drawables and a few frames in a row build none
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (int quiet = 0; quiet < 5 && std::chrono::steady_clock::now() < giveUp;) {
        const auto before = builds();
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        quiet = builds() > 0 && builds() == before ? quiet + 1 : 0;
    }
    ASSERT_GT(builds(), 0) << "the layers drew nothing";

    const auto settled = builds();
    for (int i = 0; i < 10; ++i) {
        frame();
    }
    EXPECT_EQ(builds(), settled) << "frames with nothing changed rebuilt drawables";
}
