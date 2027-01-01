#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/bound_options.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/map/mode.hpp>
#include <mln/storage/resource.hpp>
#include <mln/storage/response.hpp>
#include <mln/style/style.hpp>
#include <mln/style/terrain.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <thread>

using namespace mln;

namespace {

const LatLng center{38.2, -120.6};
constexpr uint32_t viewSize = 256;
// The style's background, #806040
constexpr uint8_t background[3] = {0x80, 0x60, 0x40};

const char* groundStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["https://t.test/dem/{z}/{x}/{y}.png"],
            "encoding": "terrarium", "tileSize": 256, "maxzoom": 14},
    "imagery": {"type": "raster", "tiles": ["https://t.test/imagery/{z}/{x}/{y}.png"],
                "tileSize": 256, "maxzoom": 14}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "#806040"}},
    {"id": "imagery", "type": "raster", "source": "imagery"}
  ]
})STYLE";

// Hills: 1500 m, give or take 300 m, two of them across a tile at zoom 13 each way.
double groundMeters(double x, double y) {
    constexpr double perWorld = 8192.0;
    return 1500.0 +
           300.0 * std::sin(2.0 * std::numbers::pi * x * perWorld) * std::cos(2.0 * std::numbers::pi * y * perWorld);
}

// Terrarium: (r * 256 + g + b / 256) - 32768
std::string demTile(const CanonicalTileID& id, double (*ground)(double x, double y) = groundMeters) {
    PremultipliedImage image({256, 256});
    const double scale = static_cast<double>(1u << id.z);
    for (uint32_t row = 0; row < 256; ++row) {
        for (uint32_t col = 0; col < 256; ++col) {
            const double stored = ground((id.x + (col + 0.5) / 256.0) / scale, (id.y + (row + 0.5) / 256.0) / scale) +
                                  32768.0;
            uint8_t* px = image.data.get() + (row * 256 + col) * 4;
            px[0] = static_cast<uint8_t>(stored / 256.0);
            px[1] = static_cast<uint8_t>(std::fmod(stored, 256.0));
            px[2] = static_cast<uint8_t>(std::fmod(stored * 256.0, 256.0));
            px[3] = 255;
        }
    }
    return encodePNG(image);
}

// "https://t.test/<source>/<z>/<x>/<y>.png"
CanonicalTileID tileOf(const std::string& url) {
    const size_t start = url.find('/', std::string("https://t.test/").size());
    unsigned z = 0, x = 0, y = 0;
    std::sscanf(url.c_str() + start + 1, "%u/%u/%u", &z, &x, &y);
    return {static_cast<uint8_t>(z), x, y};
}

// The frame once it stays the same for a second; invalid if it does not within a minute.
PremultipliedImage settledFrame(util::RunLoop& loop, HeadlessFrontend& frontend) {
    const auto read = [&] {
        gfx::BackendScope guard{*frontend.getBackend()};
        return frontend.readStillImage();
    };
    PremultipliedImage image;
    int unchanged = 0;
    const auto start = std::chrono::steady_clock::now();
    while (unchanged < 4 && std::chrono::steady_clock::now() - start < std::chrono::seconds(60)) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while (std::chrono::steady_clock::now() < end) {
            loop.runOnce();
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        PremultipliedImage now = read();
        unchanged = image.valid() && std::memcmp(now.data.get(), image.data.get(), now.bytes()) == 0 ? unchanged + 1
                                                                                                     : 0;
        image = std::move(now);
    }
    return unchanged == 4 ? std::move(image) : PremultipliedImage{};
}

} // namespace

// The imagery never comes: the ground has nothing to draw. It is the style's background that colors it,
// and the sky above the horizon stays clear, as in GL JS, which draws the background into the terrain's
// textures only. The background was the clear color of the whole view, so the sky took it as well, and a
// map that shows its own sky behind a clear view could only leave the background out, and then showed
// that sky through all the ground whose imagery had not come.
TEST(TerrainGround, TheBackgroundColorsTheGroundWhoseImageryHasNotComeAndNotTheSky) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) -> std::optional<Response> {
        if (resource.url.find("/dem/") == std::string::npos) {
            return std::nullopt; // the imagery is on its way for good
        }
        Response res;
        res.data = std::make_shared<std::string>(demTile(tileOf(resource.url)));
        return res;
    };
    HeadlessFrontend frontend({viewSize, viewSize}, 1);
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.setBounds(BoundOptions().withMaxPitch(85.0));
    map.setCenterClampedToGround(true);
    map.getStyle().loadJSON(groundStyle);
    // Steep enough to see the horizon
    map.jumpTo(CameraOptions().withCenter(center).withZoom(13.0).withPitch(80.0));

    const PremultipliedImage image = settledFrame(loop, frontend);
    ASSERT_TRUE(image.valid()) << "the frame did not settle";

    const auto alpha = [&](uint32_t x, uint32_t y) {
        return image.data[(y * viewSize + x) * 4 + 3];
    };
    // The sky: the top row, above the horizon
    size_t sky = 0;
    for (uint32_t x = 0; x < viewSize; ++x) sky += alpha(x, 0) > 0 ? 1 : 0;
    // Ground that shows what is behind the view: clear below the first drawn pixel of a column
    size_t seeThrough = 0;
    for (uint32_t x = 0; x < viewSize; ++x) {
        bool ground = false;
        for (uint32_t y = 0; y < viewSize; ++y) {
            ground = ground || alpha(x, y) == 255;
            seeThrough += ground && alpha(x, y) < 255 ? 1 : 0;
        }
    }
    const uint8_t* mid = image.data.get() + ((viewSize / 2) * viewSize + viewSize / 2) * 4;
    std::printf("sky drawn on %zu of %u pixels of the top row; %zu see-through ground pixels; center %u %u %u %u\n",
                sky,
                viewSize,
                seeThrough,
                mid[0],
                mid[1],
                mid[2],
                mid[3]);

    EXPECT_EQ(sky, 0u) << "the background colored the sky";
    EXPECT_EQ(seeThrough, 0u);
    // The ground has the background's color
    EXPECT_EQ(mid[3], 255);
    for (int channel = 0; channel < 3; ++channel) {
        EXPECT_NEAR(mid[channel], background[channel], 2) << "channel " << channel;
    }
}

namespace {

// Hills 200 m high around the center, falling to a basin floor 400 m below sea level from one to
// two and a half kilometers north of it, as the hills west of the Dead Sea fall to its shore.
double hillsOverABasinMeters(double, double y) {
    const double latRad = center.latitude() * std::numbers::pi / 180.0;
    const double centerY = 0.5 - std::log(std::tan(std::numbers::pi / 4.0 + latRad / 2.0)) / (2.0 * std::numbers::pi);
    const double northMeters = (centerY - y) * 40075016.686 * std::cos(latRad);
    const double t = std::clamp((northMeters - 1000.0) / 1500.0, 0.0, 1.0);
    return 200.0 + t * (-400.0 - 200.0);
}

// Rows from the top of `image` with a pixel the ground does not cover
uint32_t clearRowsAtTheTop(const PremultipliedImage& image) {
    uint32_t rows = 0;
    for (uint32_t y = 0; y < image.size.height; ++y) {
        bool clear = false;
        for (uint32_t x = 0; x < image.size.width; ++x) {
            clear = clear || image.data[(y * image.size.width + x) * 4 + 3] < 255;
        }
        if (!clear) break;
        ++rows;
    }
    return rows;
}

// Looking north from the hills over the basin, in a map of the given mode: the rows at the top of the
// view that are not ground.
uint32_t clearRowsOverTheBasin(MapMode mode) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        if (resource.url.find("/dem/") == std::string::npos) {
            res.noContent = true; // no imagery: the background colors the ground
        } else {
            res.data = std::make_shared<std::string>(demTile(tileOf(resource.url), hillsOverABasinMeters));
        }
        return res;
    };
    HeadlessFrontend frontend({viewSize, viewSize}, 1);
    MapAdapter map(
        frontend, MapObserver::nullObserver(), fileSource, MapOptions().withMapMode(mode).withSize(frontend.getSize()));
    map.setCenterClampedToGround(true);
    map.getStyle().loadJSON(groundStyle);
    // The top edge of the view short of the horizon, on the basin floor
    map.jumpTo(CameraOptions().withCenter(center).withZoom(13.0).withPitch(60.0));

    const PremultipliedImage image = mode == MapMode::Static ? frontend.render(map).image
                                                             : settledFrame(loop, frontend);
    EXPECT_TRUE(image.valid()) << "the frame did not settle";
    EXPECT_GT(map.getCameraOptions().centerAltitude.value_or(0.0), 0.0) << "the center has to be on the hills";
    if (!image.valid()) {
        return viewSize;
    }
    const uint32_t rows = clearRowsAtTheTop(image);
    std::printf("%u rows at the top of the view are not ground\n", rows);
    return rows;
}

} // namespace

// Looking north from the hills over a basin below sea level, the basin floor fills the top of the
// view. The far plane was measured to sea level, so the farthest of that floor lay past it and was cut
// away, and the top of the view stayed clear. It reaches down to the lowest ground the mesh draws.
TEST(TerrainGround, GroundBelowSeaLevelIsDrawnToTheTopOfTheView) {
    EXPECT_EQ(clearRowsOverTheBasin(MapMode::Continuous), 0u);
}

// A still image is drawn again once the heights it loaded lower the far plane.
TEST(TerrainGround, GroundBelowSeaLevelIsDrawnToTheTopOfAStillImage) {
    EXPECT_EQ(clearRowsOverTheBasin(MapMode::Static), 0u);
}

namespace {

// Land 700 m high from half a kilometre north of the center on, and no ground (0) south of it.
double landCutOffMeters(double, double y) {
    const double latRad = center.latitude() * std::numbers::pi / 180.0;
    const double centerY = 0.5 - std::log(std::tan(std::numbers::pi / 4.0 + latRad / 2.0)) / (2.0 * std::numbers::pi);
    return (centerY - y) * 40075016.686 * std::cos(latRad) > 500.0 ? 700.0 : 0.0;
}

} // namespace

// 330 Where the land ends nothing was drawn between its rim and the plane below, so the sky
// stood in the ground as a blue patch. The wall there takes the style's background.
TEST(TerrainGround, TheWallWhereTheLandEndsIsNoHoleToTheSky) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        if (resource.url.find("/dem/") == std::string::npos) {
            res.noContent = true;
        } else {
            res.data = std::make_shared<std::string>(demTile(tileOf(resource.url), landCutOffMeters));
        }
        return res;
    };
    HeadlessFrontend frontend({viewSize, viewSize}, 1);
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    std::string style = groundStyle;
    const std::string exaggeration = "\"exaggeration\": 1.0";
    style.replace(style.find(exaggeration), exaggeration.size(), exaggeration + ", \"plane\": 0");
    map.getStyle().loadJSON(style);
    map.jumpTo(CameraOptions().withCenter(center).withZoom(13.0).withPitch(60.0));

    const PremultipliedImage image = settledFrame(loop, frontend);
    ASSERT_TRUE(image.valid()) << "the frame did not settle";
    size_t holes = 0;
    size_t ground = 0;
    for (uint32_t x = 0; x < viewSize; ++x) {
        bool below = false;
        for (uint32_t y = 0; y < viewSize; ++y) {
            const uint8_t* px = image.data.get() + (y * viewSize + x) * 4;
            below = below || px[3] == 255;
            holes += below && px[3] < 255 ? 1 : 0;
            ground += px[3] == 255 && std::abs(px[0] - background[0]) <= 2 ? 1 : 0;
        }
    }
    std::printf("330: %zu see-through pixels in the ground, %zu of the background's color\n", holes, ground);
    EXPECT_EQ(holes, 0u);
    EXPECT_GT(ground, viewSize * viewSize / 2u);
}

namespace {

// A red map, a cover for ground without height over the part west of the center, a blue route on top
const char* coveredStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["https://t.test/dem/{z}/{x}/{y}.png"],
            "encoding": "terrarium", "tileSize": 256, "maxzoom": 14},
    "all": {"type": "geojson", "data": {"type": "Polygon", "coordinates":
            [[[-121.6, 37.2], [-119.6, 37.2], [-119.6, 39.2], [-121.6, 39.2], [-121.6, 37.2]]]}},
    "west": {"type": "geojson", "data": {"type": "Polygon", "coordinates":
             [[[-121.6, 37.2], [-120.6, 37.2], [-120.6, 39.2], [-121.6, 39.2], [-121.6, 37.2]]]}},
    "route": {"type": "geojson", "data": {"type": "Polygon", "coordinates":
              [[[-120.606, 37.2], [-120.604, 37.2], [-120.604, 39.2], [-120.606, 39.2], [-120.606, 37.2]]]}}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0, "plane": 0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "#806040"}},
    {"id": "map", "type": "fill", "source": "all", "paint": {"fill-color": "#ff0000"}},
    {"id": "cover", "type": "fill", "source": "west", "metadata": {"covers-missing-ground": true},
     "paint": {"fill-color": "rgba(0, 0, 0, 0)"}},
    {"id": "route", "type": "fill", "source": "route", "paint": {"fill-color": "#0000ff"}}
  ]
})STYLE";

struct Seen {
    size_t map = 0;
    size_t background = 0;
    size_t route = 0;
    size_t clear = 0;
};

// What the rows from `top` to `bottom` show in the columns from `left` to `right`
Seen seen(const PremultipliedImage& image, uint32_t left, uint32_t right, uint32_t top, uint32_t bottom) {
    Seen found;
    const auto is = [](const uint8_t* px, int r, int g, int b) {
        return std::abs(px[0] - r) <= 3 && std::abs(px[1] - g) <= 3 && std::abs(px[2] - b) <= 3;
    };
    for (uint32_t y = top; y < bottom; ++y) {
        for (uint32_t x = left; x < right; ++x) {
            const uint8_t* px = image.data.get() + (y * image.size.width + x) * 4;
            found.map += is(px, 255, 0, 0) ? 1 : 0;
            found.background += is(px, background[0], background[1], background[2]) ? 1 : 0;
            found.route += is(px, 0, 0, 255) ? 1 : 0;
            found.clear += px[3] < 255 ? 1 : 0;
        }
    }
    return found;
}

PremultipliedImage coveredFrame(const std::string& style, bool terrain = true) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(demTile(tileOf(resource.url), landCutOffMeters));
        return res;
    };
    HeadlessFrontend frontend({viewSize, viewSize}, 1);
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.getStyle().loadJSON(style);
    if (!terrain) {
        map.getStyle().setTerrain(nullptr);
    }
    map.jumpTo(CameraOptions().withCenter(center).withZoom(13.0).withPitch(45.0));
    return settledFrame(loop, frontend);
}

} // namespace

// 334 TestFlight ALvb: past a range's edge a strip of the map lay at sea level, far below the range.
TEST(TerrainGround, AMarkedFillCoversOnlyTheGroundWithoutHeight) {
    const PremultipliedImage image = coveredFrame(coveredStyle);
    ASSERT_TRUE(image.valid()) << "the frame did not settle";
    constexpr uint32_t half = viewSize / 2;
    // South of the land's end, at the bottom of the view, nothing has height
    const Seen low = seen(image, 0, half - 4, viewSize - 60, viewSize);
    const Seen uncovered = seen(image, half + 4, viewSize, viewSize - 60, viewSize);
    // North of it, in the top rows above the wall, all has
    const Seen high = seen(image, 0, half - 4, 0, 8);
    std::printf("334: low map %zu background %zu route %zu; uncovered map %zu; high map %zu route %zu\n",
                low.map,
                low.background,
                low.route,
                uncovered.map,
                high.map,
                high.route);
    EXPECT_EQ(low.map, 0u) << "the map shows where there is no height";
    EXPECT_GT(low.background, 1000u);
    EXPECT_GT(low.route, 100u) << "the cover took what is drawn over it";
    EXPECT_GT(uncovered.map, 1000u) << "ground the fill does not reach was covered";
    EXPECT_GT(high.map, 500u);
    EXPECT_EQ(high.background, 0u) << "raised ground was covered";
    EXPECT_GT(high.route, 20u);
    EXPECT_EQ(seen(image, 0, viewSize, viewSize - 60, viewSize).clear, 0u);
}

// 334 without the mark, or with it and no terrain, the clear fill draws nothing
TEST(TerrainGround, AClearFillCoversNothingWithoutItsMarkOrTheTerrain) {
    std::string unmarked = coveredStyle;
    const std::string mark = "\"covers-missing-ground\": true";
    unmarked.replace(unmarked.find(mark), mark.size(), "\"covers-missing-ground\": false");
    for (const bool terrain : {true, false}) {
        const PremultipliedImage image = coveredFrame(terrain ? unmarked : coveredStyle, terrain);
        ASSERT_TRUE(image.valid()) << "the frame did not settle";
        const Seen low = seen(image, 0, viewSize / 2 - 4, viewSize - 60, viewSize);
        EXPECT_GT(low.map, 1000u) << "terrain " << terrain;
        EXPECT_EQ(low.background, 0u) << "terrain " << terrain;
        EXPECT_EQ(low.clear, 0u) << "terrain " << terrain;
    }
}

namespace {

// Ground ends at the centre's latitude: north of it the model holds its plane, and a red square lies west
const char* endingStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["https://t.test/dem/{z}/{x}/{y}.png"],
            "encoding": "terrarium", "tileSize": 256, "maxzoom": 14},
    "drawn": {"type": "geojson", "data": {"type": "Polygon", "coordinates":
              [[[-120.62, 38.19], [-120.6, 38.19], [-120.6, 38.22], [-120.62, 38.22], [-120.62, 38.19]]]}}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0, "plane": -1000.0},
  "layers": [
    {"id": "background", "type": "background", "paint": {"background-color": "#806040"}},
    {"id": "drawn", "type": "fill", "source": "drawn", "paint": {"fill-color": "#ff0000", "fill-antialias": false}}
  ]
})STYLE";

double endingMeters(double, double y) {
    const double latRad = center.latitude() * std::numbers::pi / 180.0;
    const double centerY = 0.5 - std::log(std::tan(std::numbers::pi / 4.0 + latRad / 2.0)) / (2.0 * std::numbers::pi);
    return y < centerY ? -1000.0 : 20.0;
}

} // namespace

// 365 Past a range the map's light paper stood as a white wall before a night sky; taking all of it
// in one colour hid what the map draws there.
TEST(TerrainGround, AColourPastTheModelThatIsNotOpaqueTakesTheEmptyGroundAlone) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        res.data = std::make_shared<std::string>(demTile(tileOf(resource.url), endingMeters));
        return res;
    };
    HeadlessFrontend frontend({viewSize, viewSize}, 1);
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.getStyle().loadJSON(endingStyle);
    map.jumpTo(CameraOptions().withCenter(center).withZoom(13.0));

    struct Seen {
        std::array<int, 3> empty, drawn, ground;
    };
    const auto seen = [&](const Color& past) {
        map.setPastModelColor(past);
        const PremultipliedImage image = settledFrame(loop, frontend);
        EXPECT_TRUE(image.valid()) << "the frame did not settle";
        const auto at = [&](uint32_t x, uint32_t y) {
            const uint8_t* px = image.data.get() + (y * viewSize + x) * 4;
            return image.valid() ? std::array<int, 3>{px[0], px[1], px[2]} : std::array<int, 3>{-1, -1, -1};
        };
        return Seen{.empty = at(192, 48), .drawn = at(64, 48), .ground = at(192, 208)};
    };
    const auto near = [](const std::array<int, 3>& is, const std::array<int, 3>& wanted) {
        for (size_t channel = 0; channel < 3; ++channel) EXPECT_NEAR(is[channel], wanted[channel], 3) << channel;
    };
    const std::array<int, 3> paper{0x80, 0x60, 0x40}, red{255, 0, 0}, blue{0, 0, 255};

    const Seen plain = seen(Color{0.0f, 0.0f, 0.0f, 0.0f});
    near(plain.empty, paper);
    near(plain.drawn, red);
    near(plain.ground, paper);

    const Seen half = seen(Color{0.0f, 0.0f, 0.5f, 0.5f});
    near(half.empty, {0x40, 0x30, 0x20 + 0x80});
    near(half.drawn, red);
    near(half.ground, paper);

    const Seen most = seen(Color{0.0f, 0.0f, 0.98f, 0.98f});
    near(most.empty, {3, 2, 251});
    near(most.drawn, red);

    const Seen all = seen(Color{0.0f, 0.0f, 1.0f, 1.0f});
    near(all.empty, blue);
    near(all.drawn, blue);
    near(all.ground, paper);
}
