#include <mln/test/util.hpp>

#include <mln/geometry/dem_data.hpp>
#include <mln/geometry/hillshade_slopes.hpp>
#include <mln/util/image.hpp>
#include <mln/util/tileset.hpp>

#include <functional>

using namespace mln;

namespace {

PremultipliedImage terrarium(uint32_t side, const std::function<double(uint32_t, uint32_t)>& metres) {
    PremultipliedImage img({side, side});
    for (uint32_t y = 0; y < side; y++) {
        for (uint32_t x = 0; x < side; x++) {
            const double v = metres(x, y) + 32768.0;
            uint8_t* pixel = img.data.get() + (y * side + x) * 4;
            pixel[0] = static_cast<uint8_t>(static_cast<int>(v) / 256);
            pixel[1] = static_cast<uint8_t>(static_cast<int>(v) % 256);
            pixel[2] = static_cast<uint8_t>((v - static_cast<int>(v)) * 256);
            pixel[3] = 255;
        }
    }
    return img;
}

std::array<uint8_t, 4> at(const PremultipliedImage& img, uint32_t x, uint32_t y) {
    const uint8_t* p = img.data.get() + (y * img.size.width + x) * 4;
    return {p[0], p[1], p[2], p[3]};
}

bool sameEverywhere(const PremultipliedImage& img, std::array<uint8_t, 4> expected) {
    for (uint32_t y = 0; y < img.size.height; y++) {
        for (uint32_t x = 0; x < img.size.width; x++) {
            if (at(img, x, y) != expected) return false;
        }
    }
    return true;
}

} // namespace

// 196 the tile and a one-pixel ring, as the prepare pass's target
TEST(HillshadeSlopes, CoversTheTileAndItsRing) {
    const DEMData dem(terrarium(16, [](auto, auto) { return 700.0; }), Tileset::RasterEncoding::Terrarium);
    const auto slopes = HillshadeSlopes::make(dem, 12);
    EXPECT_EQ(slopes.size, Size(18, 18));
    EXPECT_TRUE(sameEverywhere(slopes, {128, 128, 255, 255})) << "level ground has no slope";
}

// 196 the prepare shader's numbers: Sobel sums scaled to world slope, east in red, south in green
TEST(HillshadeSlopes, PlaneEncodesAsTheShaderDoes) {
    const auto plane = [](uint32_t x, uint32_t y) {
        return 1000.0 + 3.0 * x + 5.0 * y;
    };
    const DEMData dem(terrarium(4, plane), Tileset::RasterEncoding::Terrarium);
    EXPECT_TRUE(sameEverywhere(HillshadeSlopes::make(dem, 22), {168, 195, 255, 255}));
}

// 196 under z15 the shader steepens the slope, as it does here
TEST(HillshadeSlopes, LowZoomsAreExaggerated) {
    const auto plane = [](uint32_t x, uint32_t y) {
        return 1000.0 + 120.0 * x + 200.0 * y;
    };
    const DEMData dem(terrarium(4, plane), Tileset::RasterEncoding::Terrarium);
    EXPECT_TRUE(sameEverywhere(HillshadeSlopes::make(dem, 12), {131, 133, 255, 255}));
}

// 320 a slope and the same slope the other way are as far from level, which is 128 in every shader
TEST(HillshadeSlopes, LevelIsHalfwayBetweenOppositeSlopes) {
    const auto facing = [](double rise) {
        const DEMData dem(terrarium(4, [&](uint32_t x, uint32_t) { return 1000.0 + rise * x; }),
                          Tileset::RasterEncoding::Terrarium);
        return static_cast<int>(at(HillshadeSlopes::make(dem, 22), 2, 2)[0]);
    };
    EXPECT_EQ(facing(0), 128);
    for (const double rise : {1.0, 2.0, 5.0}) {
        EXPECT_GT(facing(rise), 128);
        EXPECT_EQ(facing(rise) - 128, 128 - facing(-rise)) << rise;
    }
}

// 196 a neighbour's border changes the two outer pixels, and remaking them equals a fresh image
TEST(HillshadeSlopes, RemadeEdgesMatchAFreshImage) {
    DEMData west(terrarium(8, [](auto, auto) { return 1000.0; }), Tileset::RasterEncoding::Terrarium);
    const DEMData east(terrarium(8, [](uint32_t x, auto) { return 1000.0 + 40.0 * x; }),
                       Tileset::RasterEncoding::Terrarium);
    auto slopes = HillshadeSlopes::make(west, 16);
    west.backfillBorder(east, 1, 0);
    HillshadeSlopes::remakeEdges(slopes, west, 16);
    const auto fresh = HillshadeSlopes::make(west, 16);
    EXPECT_EQ(slopes.size, fresh.size);
    for (uint32_t y = 0; y < fresh.size.height; y++) {
        for (uint32_t x = 0; x < fresh.size.width; x++) {
            EXPECT_EQ(at(slopes, x, y), at(fresh, x, y)) << x << "," << y;
        }
    }
    EXPECT_NE(at(fresh, 9, 4)[0], 128) << "the east edge reads the border's rise";
    EXPECT_EQ(at(fresh, 4, 4)[0], 128) << "the middle reads none of it";
}

// 224 south first is north first upside down, as Metal's render target stored it
TEST(HillshadeSlopes, SouthFirstIsNorthFirstUpsideDown) {
    const DEMData dem(terrarium(8, [](uint32_t x, uint32_t y) { return 1000.0 + 7.0 * x * y + 30.0 * y; }),
                      Tileset::RasterEncoding::Terrarium);
    const auto north = HillshadeSlopes::make(dem, 14);
    const auto south = HillshadeSlopes::make(dem, 14, HillshadeSlopes::Rows::SouthFirst);
    ASSERT_EQ(north.size, south.size);
    for (uint32_t y = 0; y < north.size.height; y++) {
        for (uint32_t x = 0; x < north.size.width; x++) {
            EXPECT_EQ(at(south, x, north.size.height - 1 - y), at(north, x, y)) << x << "," << y;
        }
    }
}

// 224 a backfilled border remade south first lands in the rows it fills, not the north's
TEST(HillshadeSlopes, RemadeEdgesSouthFirstMatchAFreshImage) {
    DEMData middle(terrarium(8, [](auto, auto) { return 1000.0; }), Tileset::RasterEncoding::Terrarium);
    const DEMData below(terrarium(8, [](auto, uint32_t y) { return 1000.0 + 40.0 * y; }),
                        Tileset::RasterEncoding::Terrarium);
    constexpr auto rows = HillshadeSlopes::Rows::SouthFirst;
    auto slopes = HillshadeSlopes::make(middle, 16, rows);
    middle.backfillBorder(below, 0, 1);
    HillshadeSlopes::remakeEdges(slopes, middle, 16, rows);
    const auto fresh = HillshadeSlopes::make(middle, 16, rows);
    for (uint32_t y = 0; y < fresh.size.height; y++) {
        for (uint32_t x = 0; x < fresh.size.width; x++) {
            EXPECT_EQ(at(slopes, x, y), at(fresh, x, y)) << x << "," << y;
        }
    }
    EXPECT_NE(at(fresh, 4, 0)[1], 128) << "the south border's rise is in the first row";
    EXPECT_EQ(at(fresh, 4, fresh.size.height - 1)[1], 128) << "the north row reads none of it";
}
