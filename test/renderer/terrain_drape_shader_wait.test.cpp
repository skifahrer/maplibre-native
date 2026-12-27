// Only Metal compiles its shaders in the background
#if MLN_RENDER_BACKEND_METAL

#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/context.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/mtl/renderer_backend.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>

using namespace mln;

namespace {

// One tile of the area covers the whole view, so nothing that lands later paints the ground again.
std::string style(bool hillshade) {
    return std::string(R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"], "encoding": "mapbox",
            "maxzoom": 4, "tileSize": 256},
    "area": {"type": "raster", "tiles": ["http://example.com/area/{z}-{x}-{y}.png"], "maxzoom": 4, "tileSize": 256}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "white"}},
    {"id": "area", "type": "raster", "source": "area", "paint": {"raster-fade-duration": 0}})STYLE") +
           (hillshade ? R"STYLE(,{"id": "relief", "type": "hillshade", "source": "dem"})STYLE" : "") + "]}";
}

std::string tile(uint8_t red, uint8_t green, uint8_t blue) {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        image.data[i * 4 + 0] = red;
        image.data[i * 4 + 1] = green;
        image.data[i * 4 + 2] = blue;
        image.data[i * 4 + 3] = 255;
    }
    return encodePNG(image);
}

struct Settled {
    PremultipliedImage image;
    uint64_t waited = 0;
    /// Drapes painted by the last still frame, which should be none.
    int stillPainted = 0;
};

Settled settle(bool async, bool hillshade) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string area = tile(230, 200, 0);
    // 0 m in Terrain-RGB
    const std::string dem = tile(1, 134, 160);
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(resource.url.find("/dem/") == std::string::npos ? area : dem);
        return res;
    };
    HeadlessFrontend frontend{{256, 256}, 1};
    auto& backend = static_cast<mtl::RendererBackend&>(*frontend.getBackend());
    backend.setCompilesShadersAsynchronously(async);
    backend.setCompileWait(std::chrono::microseconds{0});
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.getStyle().loadJSON(style(hillshade));
    map.jumpTo(CameraOptions().withCenter(LatLng{46.0, 11.0}).withZoom(8.0).withPitch(30.0));

    const auto painted = [&] {
        gfx::BackendScope scope{*frontend.getBackend()};
        return frontend.getBackend()->getContext().renderingStats().numDrapeTargetsRendered;
    };
    const auto frame = [&] {
        for (int i = 0; i < 3; ++i) {
            loop.runOnce();
        }
        frontend.renderFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    };
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (int quiet = 0; quiet < 20 && std::chrono::steady_clock::now() < giveUp;) {
        const auto before = painted();
        frame();
        quiet = painted() > 0 && painted() == before ? quiet + 1 : 0;
    }
    Settled settled;
    const auto before = painted();
    frame();
    settled.stillPainted = static_cast<int>(painted() - before);
    gfx::BackendScope scope{*frontend.getBackend()};
    settled.waited = frontend.getBackend()->getContext().getDrawsWaitedOnCompile();
    settled.image = frontend.readStillImage();
    return settled;
}

void expectTheSameGround(bool hillshade) {
    const auto waited = settle(/*async=*/true, hillshade);
    const auto whole = settle(/*async=*/false, hillshade);
    ASSERT_GT(waited.waited, 0u) << "no draw was skipped, so this tests nothing";
    EXPECT_EQ(whole.waited, 0u);
    ASSERT_EQ(waited.image.size, whole.image.size);
    // the ground under the middle of the view wears the area's yellow
    const uint8_t* middle = whole.image.data.get() + (128 * 256 + 128) * 4;
    EXPECT_LT(middle[2], 128);
    size_t different = 0;
    for (size_t i = 0; i < whole.image.bytes(); ++i) {
        different += std::abs(int{whole.image.data[i]} - int{waited.image.data[i]}) > 2 ? 1 : 0;
    }
    EXPECT_EQ(different, 0u);
    EXPECT_EQ(waited.stillPainted, 0) << "the ground is painted for ever";
}

} // namespace

// 331 a layer skipped while its shader compiled stayed off the ground until the camera moved
TEST(TerrainDrape, GroundIsPaintedAgainOnceItsShadersAreThere) {
    expectTheSameGround(/*hillshade=*/false);
}

// 331 the relief's own texture is drawn once, and the ground samples it
TEST(TerrainDrape, ReliefIsPaintedAgainOnceItsShadersAreThere) {
    expectTheSameGround(/*hillshade=*/true);
}

#endif
