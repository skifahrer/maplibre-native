#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/io.hpp>
#include <mln/util/run_loop.hpp>

#include <string>

using namespace mln;

namespace {

const std::string renderTests = "metrics/integration/render-tests/terrain/";

// The render tests' own style and tiles, read from disk by a file source of this map's own.
PremultipliedImage renderOnce(const std::string& test, const std::string& from = "", const std::string& to = "") {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const auto fromDisk = [](const Resource& resource) -> std::optional<Response> {
        const std::string local = "local://";
        if (resource.url.compare(0, local.size(), local) != 0) {
            return {};
        }
        Response res;
        try {
            res.data = std::make_shared<std::string>(
                util::read_file("metrics/integration/" + resource.url.substr(local.size())));
        } catch (...) {
            res.noContent = true;
        }
        return res;
    };
    fileSource->tileResponse = fromDisk;
    fileSource->sourceResponse = fromDisk;
    fileSource->imageResponse = fromDisk;
    fileSource->glyphsResponse = fromDisk;
    fileSource->spriteJSONResponse = fromDisk;
    fileSource->spriteImageResponse = fromDisk;
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    std::string style = util::read_file(renderTests + test + "/style.json");
    if (!from.empty()) {
        style.replace(style.find(from), from.size(), to);
    }
    map.getStyle().loadJSON(style);
    return frontend.render(map).image;
}

std::size_t differingPixels(const PremultipliedImage& a, const PremultipliedImage& b) {
    std::size_t differing = 0;
    for (std::size_t i = 0; i + 3 < a.bytes() && i + 3 < b.bytes(); i += 4) {
        if (std::abs(int(a.data[i]) - int(b.data[i])) > 16 || std::abs(int(a.data[i + 1]) - int(b.data[i + 1])) > 16) {
            ++differing;
        }
    }
    return differing;
}

} // namespace

// 208 a new map's DEM source loaded the tiles of the mesh another map drew last, so its first
// frame drew a far tile from the wrong ground
TEST(TerrainSecondMap, DrawsAsTheFirstMapWould) {
    const auto alone = renderOnce("heatmap");
    EXPECT_EQ(differingPixels(alone, renderOnce("heatmap")), 0u) << "the map draws the same twice";
    (void)renderOnce("center-clamped-to-ground");
    EXPECT_LT(differingPixels(alone, renderOnce("heatmap")), 100u);
}
