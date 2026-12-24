#include <mln/test/util.hpp>
#include <mln/test/stub_file_source.hpp>
#include <mln/test/map_adapter.hpp>

#include <mln/gfx/headless_frontend.hpp>
#include <mln/map/camera.hpp>
#include <mln/map/map_options.hpp>
#include <mln/renderer/buckets/raster_bucket.hpp>
#include <mln/renderer/solid_cover.hpp>
#include <mln/style/layer.hpp>
#include <mln/style/style.hpp>
#include <mln/util/image.hpp>
#include <mln/util/run_loop.hpp>

#include <cstring>
#include <set>

using namespace mln;

namespace {

PremultipliedImage image(std::array<uint8_t, 4> colour, uint32_t side = 64) {
    PremultipliedImage made({side, side});
    for (uint32_t i = 0; i < side * side; ++i) {
        std::copy(colour.begin(), colour.end(), made.data.get() + i * 4);
    }
    return made;
}

PremultipliedImage photoWithAHole() {
    auto photo = image({40, 90, 60, 255});
    std::fill_n(photo.data.get() + (64 * 32 + 32) * 4, 4, uint8_t{0});
    return photo;
}

const auto everywhere = [](const UnwrappedTileID&) {
    return true;
};

/// A slope, so that the shading under a photo shows wherever the photo does not hide it.
std::string slope() {
    PremultipliedImage dem({64, 64});
    for (uint32_t i = 0; i < 64 * 64; ++i) {
        const std::array<uint8_t, 4> height = {{132, static_cast<uint8_t>(i % 64 * 4), 0, 255}};
        std::copy(height.begin(), height.end(), dem.data.get() + i * 4);
    }
    return encodePNG(dem);
}

struct PhotoMap {
    util::RunLoop loop;
    std::shared_ptr<StubFileSource> fileSource = std::make_shared<StubFileSource>(ResourceOptions::Default(),
                                                                                  ClientOptions());
    HeadlessFrontend frontend{{512, 512}, 1};
    MapAdapter map{frontend,
                   MapObserver::nullObserver(),
                   fileSource,
                   MapOptions().withMapMode(MapMode::Static).withSize(frontend.getSize())};

    /// `missing` are the photo tiles, as z-x-y, that the server does not have.
    PhotoMap(const std::string& layers,
             const PremultipliedImage& photo,
             int photoTileSize = 256,
             const std::set<std::string>& missing = {}) {
        fileSource->tileResponse = [dem = slope(), photoTile = encodePNG(photo), missing](
                                       const Resource& resource) -> std::optional<Response> {
            Response response;
            if (resource.url.find("photo") == std::string::npos) {
                response.data = std::make_shared<std::string>(dem);
            } else if (missing.contains(resource.url.substr(resource.url.rfind('/') + 1))) {
                response.noContent = true;
            } else {
                response.data = std::make_shared<std::string>(photoTile);
            }
            return response;
        };
        map.getStyle().loadJSON(
            R"({"version": 8, "sources": {
              "dem": {"type": "raster-dem", "encoding": "terrarium", "tiles": ["http://example.com/dem/{z}-{x}-{y}"],
                      "tileSize": 256, "maxzoom": 9},
              "photo": {"type": "raster", "tiles": ["http://example.com/photo/{z}-{x}-{y}"], "tileSize": )" +
            std::to_string(photoTileSize) + R"(}}, "layers": [)" + layers + "]}");
        map.jumpTo(CameraOptions().withCenter(LatLng{47.2692, 11.4041}).withZoom(5.3).withBearing(20.0));
    }

    int drawCalls() {
        for (int i = 0; i < 4; ++i) {
            (void)frontend.render(map);
        }
        const auto before = frontend.render(map).stats.totalDrawCalls;
        return frontend.render(map).stats.totalDrawCalls - before;
    }

    PremultipliedImage picture() { return frontend.render(map).image; }
};

const std::string colours = R"({"id": "colours", "type": "color-relief", "source": "dem", "paint": {
  "color-relief-color": ["interpolate", ["linear"], ["elevation"], 0, "#ff0000", 2000, "#0000ff"]}},)";
const std::string shading = R"({"id": "shading", "type": "hillshade", "source": "dem"},)";
const std::string photo = R"({"id": "photo", "type": "raster", "source": "photo"})";
const std::string palePhoto =
    R"({"id": "photo", "type": "raster", "source": "photo", "paint": {"raster-opacity": 0.9}})";

bool same(const PremultipliedImage& a, const PremultipliedImage& b) {
    return a.size == b.size && std::memcmp(a.data.get(), b.data.get(), a.bytes()) == 0;
}

} // namespace

// 318 one transparent pixel anywhere, and the image hides nothing
TEST(SolidCover, AnImageIsSolidOnlyWithoutATransparentPixel) {
    EXPECT_TRUE(isSolid(image({1, 2, 3, 255})));
    EXPECT_FALSE(isSolid(photoWithAHole()));
    EXPECT_FALSE(isSolid(image({1, 2, 3, 254})));
    EXPECT_FALSE(isSolid(PremultipliedImage()));

    auto last = image({1, 2, 3, 255});
    last.data.get()[64 * 64 * 4 - 1] = 0;
    EXPECT_FALSE(isSolid(last));
}

// 318 a tile that draws only a part, its rest left to its children, is not solid whole
TEST(SolidCover, ABucketIsSolidWholeWithoutAMask) {
    RasterBucket bucket{image({1, 2, 3, 255})};
    EXPECT_TRUE(bucket.isSolidWhole());
    bucket.releaseImage();
    EXPECT_TRUE(bucket.isSolidWhole()) << "read before the pixels were let go";
    bucket.setMask({{1, 0, 0}});
    EXPECT_FALSE(bucket.isSolidWhole());
    EXPECT_FALSE(RasterBucket{photoWithAHole()}.isSolidWhole());
}

// 318 the photo's own tile, one above it, or all of its parts
TEST(SolidCover, HidesWhatItsTilesCover) {
    const UnwrappedTileID tile{0, {3, 4, 2}};
    EXPECT_FALSE(SolidCover().hides(tile, everywhere));

    SolidCover same;
    same.add(tile);
    EXPECT_TRUE(same.hides(tile, everywhere));
    EXPECT_FALSE(same.hides(UnwrappedTileID(1, tile.canonical), everywhere)) << "the next world's";
    EXPECT_FALSE(same.hides(UnwrappedTileID(0, {3, 5, 2}), everywhere));

    SolidCover parent;
    parent.add(UnwrappedTileID(0, {1, 1, 0}));
    EXPECT_TRUE(parent.hides(tile, everywhere));

    SolidCover parts;
    const auto children = tile.children();
    parts.add(children[0]);
    parts.add(children[1]);
    parts.add(children[2]);
    EXPECT_FALSE(parts.hides(tile, everywhere)) << "a quarter is open";
    EXPECT_TRUE(parts.hides(tile, [&](const UnwrappedTileID& id) { return id != children[3]; }))
        << "the open quarter is off the screen";
    for (const auto& id : children[3].children()) {
        parts.add(id);
    }
    EXPECT_TRUE(parts.hides(tile, everywhere));
}

// 318 a tile beyond one edge of the screen cannot show; one around it or across it can
TEST(SolidCover, ATileOffTheScreenMayNotShow) {
    const auto placed = [](double x, double y, double size) {
        mat4 matrix;
        matrix::identity(matrix);
        matrix::translate(matrix, matrix, x, y, 0);
        matrix::scale(matrix, matrix, size / util::EXTENT, size / util::EXTENT, 1);
        return matrix;
    };
    EXPECT_TRUE(tileMayShow(placed(-0.5, -0.5, 1)));
    EXPECT_TRUE(tileMayShow(placed(-5, -5, 10)));
    EXPECT_TRUE(tileMayShow(placed(0.9, 0.9, 1)));
    EXPECT_FALSE(tileMayShow(placed(1.1, 0, 1)));
    EXPECT_FALSE(tileMayShow(placed(-2.1, 0, 1)));
    EXPECT_FALSE(tileMayShow(placed(0, 1.1, 1)));
    EXPECT_FALSE(tileMayShow(placed(0, -2.1, 1)));

    const auto turned = [](double x, double y) {
        mat4 matrix;
        matrix::identity(matrix);
        matrix::translate(matrix, matrix, x, y, 0);
        matrix::rotate_z(matrix, matrix, M_PI / 4);
        matrix::scale(matrix, matrix, 1.0 / util::EXTENT, 1.0 / util::EXTENT, 1);
        return matrix;
    };
    EXPECT_FALSE(tileMayShow(turned(1.6, 0.9))) << "its box reaches the screen's corner, it does not";
    EXPECT_TRUE(tileMayShow(turned(1.2, 0.2)));

    mat4 behind = placed(-0.5, -0.5, 1);
    behind[7] = -2.0 / util::EXTENT;
    EXPECT_TRUE(tileMayShow(behind)) << "half of it is behind the camera";
}

// 318 shading and height colours were drawn under a photo that hides them
TEST(SolidCover, NothingIsDrawnUnderASolidPhoto) {
    const auto solid = image({40, 90, 60, 255});
    PhotoMap alone(photo, solid);
    PhotoMap covered(colours + shading + photo, solid);
    const int expected = alone.drawCalls();
    ASSERT_GT(expected, 0);
    EXPECT_EQ(covered.drawCalls(), expected);
    EXPECT_TRUE(same(covered.picture(), alone.picture()));
}

// 318 the app's photo tiles are smaller than the height model's, and some of theirs are off the screen
TEST(SolidCover, SmallerPhotoTilesHideALargerOne) {
    const auto solid = image({40, 90, 60, 255});
    PhotoMap alone(photo, solid, 128);
    PhotoMap covered(colours + shading + photo, solid, 128);
    EXPECT_EQ(covered.drawCalls(), alone.drawCalls());
    EXPECT_TRUE(same(covered.picture(), alone.picture()));
}

// 318 where the photo lets something through, all under it stays drawn
TEST(SolidCover, WhatShowsThroughAPhotoIsDrawn) {
    const auto solid = image({40, 90, 60, 255});
    PhotoMap alone(photo, solid);
    PhotoMap relief(colours + R"({"id": "shading", "type": "hillshade", "source": "dem"})", solid);
    const int all = alone.drawCalls() + relief.drawCalls();

    PhotoMap hole(colours + shading + photo, photoWithAHole());
    EXPECT_EQ(hole.drawCalls(), all);
    PhotoMap holeAlone(photo, photoWithAHole());
    EXPECT_FALSE(same(hole.picture(), holeAlone.picture())) << "the relief shows through the holes";

    PhotoMap pale(colours + shading + palePhoto, solid);
    EXPECT_EQ(pale.drawCalls(), all);
}

// 318 a photo tile that is missing leaves the relief in its place, and only there
TEST(SolidCover, AMissingPhotoTileShowsTheReliefThere) {
    const auto solid = image({40, 90, 60, 255});
    const std::set<std::string> missing = {"6-34-22", "5-17-11", "4-8-5", "3-4-2", "2-2-1", "1-1-0", "0-0-0"};
    PhotoMap alone(photo, solid, 256, missing);
    PhotoMap covered(colours + photo, solid, 256, missing);
    EXPECT_EQ(covered.drawCalls(), alone.drawCalls() + 1);
    EXPECT_FALSE(same(covered.picture(), alone.picture()));
}

// 318 a coarser photo tile that stands in for a missing one looks as before
TEST(SolidCover, ACoarserPhotoTileStandsInAsBefore) {
    const auto solid = image({40, 90, 60, 255});
    PhotoMap alone(photo, solid, 256, {"6-34-22"});
    PhotoMap covered(colours + photo, solid, 256, {"6-34-22"});
    EXPECT_TRUE(same(covered.picture(), alone.picture()));
}

// 318 the photo switched off, the relief is back at once
TEST(SolidCover, WithoutThePhotoTheReliefIsBack) {
    const auto solid = image({40, 90, 60, 255});
    PhotoMap relief(colours + R"({"id": "shading", "type": "hillshade", "source": "dem"})", solid);
    PhotoMap covered(colours + shading + photo, solid);
    (void)covered.drawCalls();
    covered.map.getStyle().getLayer("photo")->setVisibility(style::VisibilityType::None);
    EXPECT_EQ(covered.drawCalls(), relief.drawCalls());
    EXPECT_TRUE(same(covered.picture(), relief.picture()));
}
