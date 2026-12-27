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
#include <mln/style/layers/fill_layer.hpp>
#include <mln/style/sources/geojson_source.hpp>
#include <mln/style/style.hpp>
#include <mln/util/geojson.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <algorithm>
#include <chrono>
#include <memory>
#include <span>
#include <string>
#include <thread>

using namespace mln;

namespace {

// One tile of the area covers the whole view, so nothing that lands later paints the ground again.
// No transition either, which would paint it on every frame.
std::string style(bool hillshade) {
    return std::string(R"STYLE({
  "version": 8,
  "transition": {"duration": 0, "delay": 0},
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

// Ridges of 3000 m in Terrain-RGB, so that the relief has something to shade.
std::string ridges() {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        const uint32_t step = i % 16;
        const uint32_t value = 100000 + 3750 * (step < 8 ? step : 16 - step);
        image.data[i * 4 + 0] = static_cast<uint8_t>(value >> 16);
        image.data[i * 4 + 1] = static_cast<uint8_t>(value >> 8);
        image.data[i * 4 + 2] = static_cast<uint8_t>(value);
        image.data[i * 4 + 3] = 255;
    }
    return encodePNG(image);
}

enum class Scene {
    Area,
    AreaOnRidges,
    AreaAndRelief,
    /// A square is laid on the ground once the area is painted.
    SquareLater,
};

struct Settled {
    PremultipliedImage image;
    uint64_t waited = 0;
    uint64_t waitedLater = 0;
    /// Drapes painted by the last still frame, which should be none.
    int stillPainted = 0;
};

Settled settle(bool async, Scene scene) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string area = tile(230, 200, 0);
    // 0 m in Terrain-RGB
    const std::string dem = scene == Scene::AreaAndRelief || scene == Scene::AreaOnRidges ? ridges()
                                                                                          : tile(1, 134, 160);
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
    map.getStyle().loadJSON(style(scene == Scene::AreaAndRelief));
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
    const auto waitedSoFar = [&] {
        gfx::BackendScope scope{*frontend.getBackend()};
        return frontend.getBackend()->getContext().getDrawsWaitedOnCompile();
    };
    const auto untilStill = [&] {
        const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (int quiet = 0; quiet < 20 && std::chrono::steady_clock::now() < giveUp;) {
            const auto before = painted();
            frame();
            quiet = painted() > 0 && painted() == before ? quiet + 1 : 0;
        }
    };
    untilStill();
    Settled settled;
    settled.waited = waitedSoFar();
    if (scene == Scene::SquareLater) {
        auto source = std::make_unique<style::GeoJSONSource>("square");
        const mapbox::geometry::polygon<double> outline{
            {{10.9, 45.9}, {11.1, 45.9}, {11.1, 46.1}, {10.9, 46.1}, {10.9, 45.9}}};
        source->setGeoJSON(mapbox::geometry::geometry<double>{outline});
        map.getStyle().addSource(std::move(source));
        auto square = std::make_unique<style::FillLayer>("square", "square");
        square->setFillColor(Color{0.0f, 0.0f, 1.0f, 1.0f});
        map.getStyle().addLayer(std::move(square));
        untilStill();
        settled.waitedLater = waitedSoFar() - settled.waited;
    }
    const auto before = painted();
    frame();
    settled.stillPainted = static_cast<int>(painted() - before);
    gfx::BackendScope scope{*frontend.getBackend()};
    settled.image = frontend.readStillImage();
    return settled;
}

void expectTheSameGround(Scene scene) {
    const auto waited = settle(/*async=*/true, scene);
    const auto whole = settle(/*async=*/false, scene);
    ASSERT_GT(waited.waited, 0u) << "no draw was skipped, so this tests nothing";
    EXPECT_EQ(whole.waited, 0u);
    ASSERT_EQ(waited.image.size, whole.image.size);
    const auto blue = [&](uint32_t x, uint32_t y) {
        return int{whole.image.data[(y * 256 + x) * 4 + 2]};
    };
    // the area's yellow has no blue, the square is nothing but blue
    EXPECT_LT(blue(20, 240), 128);
    if (scene == Scene::AreaAndRelief) {
        const auto bare = settle(/*async=*/false, Scene::AreaOnRidges);
        EXPECT_FALSE(std::ranges::equal(std::span(whole.image.data.get(), whole.image.bytes()),
                                        std::span(bare.image.data.get(), bare.image.bytes())))
            << "the relief shades nothing";
    }
    if (scene == Scene::SquareLater) {
        ASSERT_GT(waited.waitedLater, 0u) << "the square's draw was not skipped";
        EXPECT_GT(blue(128, 128), 128);
    }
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
    expectTheSameGround(Scene::Area);
}

// 331 the relief's own texture is drawn once, and the ground samples it
TEST(TerrainDrape, ReliefIsPaintedAgainOnceItsShadersAreThere) {
    expectTheSameGround(Scene::AreaAndRelief);
}

// 331 ground that is whole already keeps its area and gains the layer that came later
TEST(TerrainDrape, PaintedGroundGainsALayerOnceItsShadersAreThere) {
    expectTheSameGround(Scene::SquareLater);
}

// 331 twenty squares of four new layers each waited 4 ms per draw, a third of a second in one frame
TEST(TerrainDrape, AFrameWaitsForOneShaderOnly) {
    // without a loop of its own the frontend stops the next test's
    util::RunLoop loop;
    HeadlessFrontend frontend{{64, 64}, 1};
    gfx::BackendScope scope{*frontend.getBackend()};
    auto& context = frontend.getBackend()->getContext();
    const std::chrono::microseconds full{4000};
    context.takeDrawWaitedOnCompile();
    EXPECT_EQ(context.compileWaitLeft(full), full);
    context.noteDrawWaitingOnCompile();
    EXPECT_EQ(context.compileWaitLeft(full).count(), 0);
    context.noteDrawWaitingOnCompile();
    EXPECT_EQ(context.compileWaitLeft(full).count(), 0);
    EXPECT_TRUE(context.takeDrawWaitedOnCompile());
    EXPECT_EQ(context.compileWaitLeft(full), full);
}

#endif
