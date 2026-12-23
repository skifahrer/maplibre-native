#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/context.hpp>
#include <mln/gfx/headless_frontend.hpp>
#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/renderer_backend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/math/angles.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <chrono>
#include <cmath>
#include <optional>
#include <string>
#include <thread>

using namespace mln;

namespace {

constexpr double peakLat = 49.18;
constexpr double peakLon = 20.12;

const char* orbitStyle = R"STYLE({
  "version": 8,
  "sources": {
    "dem": {"type": "raster-dem", "tiles": ["http://example.com/dem/{z}-{x}-{y}.png"], "encoding": "mapbox",
            "maxzoom": 13, "tileSize": 256},
    "ground": {"type": "raster", "tiles": ["http://example.com/ground/{z}-{x}-{y}.png"], "maxzoom": 18,
               "tileSize": 256}
  },
  "terrain": {"source": "dem", "exaggeration": 1.0},
  "layers": [{"id": "ground", "type": "raster", "source": "ground", "paint": {"raster-fade-duration": 0}}]
})STYLE";

// A cone 2500 m high and about 10 km across at the peak, in Terrain-RGB.
std::string demTile(uint32_t z, uint32_t tx, uint32_t ty) {
    PremultipliedImage image({256, 256});
    const double tiles = std::exp2(z);
    for (uint32_t y = 0; y < 256; ++y) {
        for (uint32_t x = 0; x < 256; ++x) {
            const double lon = (tx + (x + 0.5) / 256.0) / tiles * 360.0 - 180.0;
            const double merc = M_PI - 2.0 * M_PI * (ty + (y + 0.5) / 256.0) / tiles;
            const double lat = std::atan(std::sinh(merc)) * 180.0 / M_PI;
            const double km = std::hypot((lon - peakLon) * 72.8, (lat - peakLat) * 111.2);
            const double metres = std::max(0.0, 2500.0 * (1.0 - km / 5.0)) + 800.0;
            const auto v = static_cast<uint32_t>((metres + 10000.0) / 0.1);
            uint8_t* px = image.data.get() + (y * 256 + x) * 4;
            px[0] = static_cast<uint8_t>(v >> 16);
            px[1] = static_cast<uint8_t>(v >> 8);
            px[2] = static_cast<uint8_t>(v);
            px[3] = 255;
        }
    }
    return encodePNG(image);
}

std::string groundTile() {
    PremultipliedImage image({256, 256});
    for (uint32_t i = 0; i < 256 * 256; ++i) {
        image.data[i * 4 + 0] = static_cast<uint8_t>((i % 256) ^ (i / 256));
        image.data[i * 4 + 1] = 160;
        image.data[i * 4 + 2] = 90;
        image.data[i * 4 + 3] = 255;
    }
    return encodePNG(image);
}

int causes(const gfx::RenderingStats& stats) {
    return stats.numDrapeRepaintsNew + stats.numDrapeRepaintsForZoom + stats.numDrapeRepaintsForFar +
           stats.numDrapeRepaintsForRevision + stats.numDrapeRepaintsForTiles + stats.numDrapeRepaintsForData +
           stats.numDrapeRepaintsForUpgrade;
}

struct OrbitCounts {
    int made = 0;
    int resized = 0;
    int rendered = 0;
    int64_t texels = 0;
    int frames = 0;
    int byCause = 0;
    int forZoom = 0;
    /// Once the camera has rested after the orbit: drapes remade at another size, texels painted.
    int restResized = 0;
    int64_t restTexels = 0;
    /// Drapes a still frame after that rest remade, which should be none.
    int stillResized = 0;
    /// 289 FTR-004C Drapes made from their children's while moving.
    int composed = 0;
    /// Drapes painted by a still frame after the rest, which should be none.
    int stillRendered = 0;
    /// 293 FTR-004C Drapes made from their children still in the cover on that still frame.
    int stillProvisional = 0;
    /// 290 FTR-005C Drapes made at rest, before the orbit, for ground a turn would bring in.
    int ahead = 0;
};

// Round the peak at `pitch` by `turn` degrees in `steps` frames, an iPad's view at pixel ratio 2,
// after it has settled; with `endZoom`, the camera zooms there over the steps as well, and with
// `stopAtCompose` it stops on the first frame that makes a drape from its children.
OrbitCounts orbit(double zoom,
                  double pitch,
                  int steps,
                  bool halved = false,
                  double turn = 360.0,
                  std::optional<double> endZoom = std::nullopt,
                  bool fromChildren = false,
                  Size view = {512, 384},
                  bool stopAtCompose = false,
                  bool ahead = false) {
    util::RunLoop loop;
    auto fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions());
    const std::string ground = groundTile();
    fileSource->tileResponse = [&](const Resource& resource) {
        Response res;
        if (resource.url.find("/dem/") != std::string::npos) {
            res.data = std::make_shared<std::string>(
                demTile(resource.tileData->z, resource.tileData->x, resource.tileData->y));
        } else {
            res.data = std::make_shared<std::string>(ground);
        }
        return res;
    };
    HeadlessFrontend frontend{view, 2};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Continuous).withSize(frontend.getSize()));
    map.getStyle().loadJSON(orbitStyle);
    map.setDrapesHalvedWhileMoving(halved);
    map.setDrapesFromChildrenWhileMoving(fromChildren);
    map.setDrapesAheadAtRest(ahead);
    // a map tips no further than 60 degrees unless told
    map.setBounds(BoundOptions().withMaxPitch(std::max(pitch, 60.0)));
    const auto look = [&](double bearing, double at) {
        map.jumpTo(
            CameraOptions().withCenter(LatLng{peakLat, peakLon}).withZoom(at).withPitch(pitch).withBearing(bearing));
    };
    // a frame drawn now, as the device draws one a display tick after the camera moved
    const auto frame = [&] {
        for (int i = 0; i < 3; ++i) {
            loop.runOnce();
        }
        frontend.renderFrame();
    };
    const auto totals = [&] {
        // 216 the context is only there in its backend's scope; Metal asserts outside it
        gfx::BackendScope scope{*frontend.getBackend()};
        return frontend.getBackend()->getContext().renderingStats();
    };
    look(0.0, zoom);
    // settled once drapes were painted and a few frames in a row paint none, as on a still map
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (int quiet = 0; quiet < 5 && std::chrono::steady_clock::now() < giveUp;) {
        const auto painted = totals().numDrapeTargetsRendered;
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const bool loaded = totals().numDrapeTargetsRendered > 0;
        quiet = loaded && totals().numDrapeTargetsRendered == painted ? quiet + 1 : 0;
    }
    // 290 FTR-005C the drapes ahead are made once the camera has rested
    if (ahead) {
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (int quiet = 0; quiet < 40 && std::chrono::steady_clock::now() < stop;) {
            const auto painted = totals().numDrapeTargetsRendered;
            frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            quiet = totals().numDrapeTargetsRendered == painted ? quiet + 1 : 0;
        }
    }
    const auto before = totals();
    for (int step = 1; step <= steps; ++step) {
        const double through = static_cast<double>(step) / steps;
        look(steps == 1 ? 0.0 : turn * through, endZoom ? zoom + (*endZoom - zoom) * through : zoom);
        frame();
        if (stopAtCompose && totals().numDrapeTargetsComposed > before.numDrapeTargetsComposed) {
            break;
        }
    }
    const auto after = totals();
    // the rest the renderer waits for, then frames until nothing more is painted
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    const auto settle = [&] {
        const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (int quiet = 0; quiet < 5 && std::chrono::steady_clock::now() < stop;) {
            const auto painted = totals().numDrapeTargetsRendered;
            frame();
            quiet = totals().numDrapeTargetsRendered == painted ? quiet + 1 : 0;
        }
    };
    settle();
    const auto rested = totals();
    frame();
    const auto still = totals();
    return {.made = after.numDrapeTargetsMade - before.numDrapeTargetsMade,
            .resized = after.numDrapeTargetsResized - before.numDrapeTargetsResized,
            .rendered = after.numDrapeTargetsRendered - before.numDrapeTargetsRendered,
            .texels = after.drapeTexelsRendered - before.drapeTexelsRendered,
            .frames = steps,
            .byCause = causes(after) - causes(before),
            .forZoom = after.numDrapeRepaintsForZoom - before.numDrapeRepaintsForZoom,
            .restResized = rested.numDrapeTargetsResized - after.numDrapeTargetsResized,
            .restTexels = rested.drapeTexelsRendered - after.drapeTexelsRendered,
            .stillResized = still.numDrapeTargetsResized - rested.numDrapeTargetsResized,
            .composed = after.numDrapeTargetsComposed - before.numDrapeTargetsComposed,
            .stillRendered = still.numDrapeTargetsRendered - rested.numDrapeTargetsRendered,
            .stillProvisional = still.numDrapeTargetsProvisional,
            .ahead = before.numDrapeTargetsAhead};
}

} // namespace

// 209 6CA1 an orbit round a peak counts what the drapes cost: made, remade at another size, painted
TEST(TerrainDrapeOrbit, AnOrbitCountsItsDrapes) {
    const auto still = orbit(14.5, 60.0, 1);
    EXPECT_EQ(still.made, 0) << "a settled map makes no drape";
    EXPECT_EQ(still.rendered, 0) << "and paints none";

    const auto round = orbit(14.5, 60.0, 36);
    EXPECT_GT(round.rendered, 0) << "an orbit brings new ground into view";
    EXPECT_GE(round.made, round.resized) << "a resize is counted among the targets made";
    EXPECT_GT(round.texels, int64_t{round.rendered} * 512 * 512 - 1) << "no drape is under 512 a side";
}

// 211 6CA2 a drape is no wider than the screen: in a view 1024 pixels wide, none over 1024 a side
TEST(TerrainDrapeOrbit, NoDrapeIsWiderThanTheScreen) {
    const auto round = orbit(14.5, 60.0, 36);
    ASSERT_GT(round.rendered, 0);
    EXPECT_LE(round.texels, int64_t{round.rendered} * 1024 * 1024) << "a drape painted off-screen texels";
    EXPECT_EQ(round.resized, 0) << "drapes the screen caps do not change size as the camera turns";
}

// 212 6CA3 an orbit re-paints the drapes of ground it brings into view and no others: an ancestor
// tile coming and going under drapes whose own tile is drawn re-painted them all
TEST(TerrainDrapeOrbit, AnOrbitRePaintsOnlyNewGround) {
    const auto round = orbit(14.5, 60.0, 36);
    ASSERT_GT(round.rendered, 0);
    // before, every frame re-painted several drapes; the new ground's few paints fit under one a frame
    EXPECT_LE(round.rendered, round.frames) << "drapes re-painted though their ground stayed in view";
}

// 230 6CA3 each re-paint has one cause, and an orbit at one zoom re-paints none for zoom
TEST(TerrainDrapeOrbit, EachRepaintHasACause) {
    const auto round = orbit(14.5, 60.0, 36);
    ASSERT_GT(round.rendered, 0);
    EXPECT_EQ(round.byCause, round.rendered) << "the causes do not add up to the re-paints";
    EXPECT_EQ(round.forZoom, 0) << "the camera stayed at zoom 14.5";
}

// 284 FTR-003C halved while the camera turns, the drapes paint fewer texels than whole ones
TEST(TerrainDrapeOrbit, ATurningCameraPaintsHalvedDrapes) {
    const auto whole = orbit(14.5, 60.0, 36);
    const auto halved = orbit(14.5, 60.0, 36, true);
    ASSERT_GT(whole.rendered, 0);
    ASSERT_GT(halved.rendered, 0);
    EXPECT_LT(halved.texels, whole.texels) << "halved drapes painted as many texels";
    EXPECT_EQ(whole.restResized, 0) << "whole drapes have nothing to grow at rest";
}

// 284 FTR-003C once the camera rests the halved drapes grow back whole, and then stay as they are;
// half a turn, as a whole one ends on the ground it started on, drawn whole before it moved
TEST(TerrainDrapeOrbit, RestedDrapesGrowBackWhole) {
    const auto halved = orbit(14.5, 60.0, 18, true, 180.0);
    ASSERT_GT(halved.rendered, 0);
    EXPECT_GT(halved.restResized, 0) << "no halved drape grew back at rest";
    EXPECT_GT(halved.restTexels, 0);
    EXPECT_EQ(halved.stillResized, 0) << "a drape kept changing size on a still map";
}

// 284 FTR-003C halving is the map's to set, and off by default
TEST(TerrainDrapeOrbit, HalvingIsTheMapsAndOffByDefault) {
    util::RunLoop loop;
    HeadlessFrontend frontend{{64, 64}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions()),
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    EXPECT_FALSE(map.getDrapesHalvedWhileMoving());
    map.setDrapesHalvedWhileMoving(true);
    EXPECT_TRUE(map.getDrapesHalvedWhileMoving());
    map.setDrapesHalvedWhileMoving(false);
    EXPECT_FALSE(map.getDrapesHalvedWhileMoving());
}

// 289 FTR-004C making drapes from their children is the map's to set, and off by default
TEST(TerrainDrapeOrbit, DrapesFromChildrenAreTheMapsAndOffByDefault) {
    util::RunLoop loop;
    HeadlessFrontend frontend{{64, 64}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions()),
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    EXPECT_FALSE(map.getDrapesFromChildrenWhileMoving());
    map.setDrapesFromChildrenWhileMoving(true);
    EXPECT_TRUE(map.getDrapesFromChildrenWhileMoving());
    EXPECT_FALSE(map.getDrapesHalvedWhileMoving()) << "the two settings are one";
    map.setDrapesFromChildrenWhileMoving(false);
    EXPECT_FALSE(map.getDrapesFromChildrenWhileMoving());
}

// 293 FTR-004C zooming out on a whole iPad screen, the coarser ground takes its children's drapes,
// and none of them is left once the camera rests: the layers paint those still in the cover; when
// tiles load late the cover can change after the stop, so their paints are not counted
TEST(TerrainDrapeOrbit, AZoomOutMakesDrapesFromChildren) {
    const Size iPad{1024, 768};
    const auto painted = orbit(16.0, 60.0, 24, false, 0.0, 15.4, false, iPad, true);
    const auto made = orbit(16.0, 60.0, 24, false, 0.0, 15.4, true, iPad, true);
    ASSERT_GT(painted.rendered, 0) << "the zoom-out brought no new ground";
    EXPECT_EQ(painted.composed, 0) << "a drape was made from its children with the setting off";
    EXPECT_GT(made.composed, 0) << "no drape was made from its children";
    EXPECT_EQ(made.stillProvisional, 0) << "a drape made from its children was left at rest";
    EXPECT_EQ(made.stillRendered, 0) << "drapes kept being painted on a still map";
}

// 290 FTR-005C at rest the ground a turn either way would bring in has its drapes made, so a turn
// within that reach makes and paints fewer drapes as it goes
TEST(TerrainDrapeOrbit, ATurnFindsDrapesMadeAtRest) {
    const auto plain = orbit(15.0, 60.0, 12, false, 25.0, std::nullopt, false, {1024, 768});
    const auto ahead = orbit(15.0, 60.0, 12, false, 25.0, std::nullopt, false, {1024, 768}, false, true);
    ASSERT_GT(plain.made, 0) << "the turn brought in no new ground";
    EXPECT_EQ(plain.ahead, 0) << "drapes were made ahead with the setting off";
    EXPECT_GT(ahead.ahead, 0) << "no drape was made ahead at rest";
    EXPECT_LT(ahead.made, plain.made) << "the turn made as many drapes with them made ahead";
    EXPECT_LT(ahead.rendered, plain.rendered) << "the turn painted as many drapes with them made ahead";
}

// 290 FTR-005C
TEST(TerrainDrapeOrbit, DrapesAheadAreTheMapsAndOffByDefault) {
    util::RunLoop loop;
    HeadlessFrontend frontend{{64, 64}, 1};
    MapAdapter map(frontend,
                   MapObserver::nullObserver(),
                   std::make_shared<StubFileSource>(ResourceOptions::Default(), ClientOptions()),
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize()));
    EXPECT_FALSE(map.getDrapesAheadAtRest());
    map.setDrapesAheadAtRest(true);
    EXPECT_TRUE(map.getDrapesAheadAtRest());
    EXPECT_FALSE(map.getDrapesFromChildrenWhileMoving()) << "the settings are one";
    map.setDrapesAheadAtRest(false);
    EXPECT_FALSE(map.getDrapesAheadAtRest());
}

// 306 FTR-013C near the horizon the ground is seen edge-on, so drapes paint under half the texels
// they did (3.6 million a drape), and a turn seldom changes their size
TEST(TerrainDrapeOrbit, NearTheHorizonDrapesAreSmallerAndKeepTheirSize) {
    // an iPad's view, where drapes are wide enough to shrink
    const Size iPad{1112, 834};
    for (const double pitch : {85.0, 90.0}) {
        const auto level = orbit(14.5, pitch, 36, false, 360.0, std::nullopt, false, iPad);
        ASSERT_GT(level.rendered, 0) << pitch;
        EXPECT_LT(level.texels / level.rendered, 1'800'000) << pitch;
        EXPECT_LE(level.resized, level.frames / 3) << "drapes changed size as the camera turned, " << pitch;
        EXPECT_EQ(level.stillResized, 0) << "a still map settles on a size, " << pitch;
    }
}
