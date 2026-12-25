#include <mln/test/util.hpp>

#include <mln/util/image.hpp>
#include <mln/util/tileset.hpp>
#include <mln/geometry/dem_data.hpp>

#include <functional>

using namespace mln;

auto fakeImage = [](Size s) {
    PremultipliedImage img = PremultipliedImage(s);

    for (size_t i = 0; i < img.bytes(); i++) {
        img.data[i] = (i + 1) % 4 == 0 ? 1 : std::rand() % 255;
    }
    return img;
};

TEST(DEMData, ConstructorMapbox) {
    PremultipliedImage image = fakeImage({16, 16});
    DEMData demdata(image, Tileset::RasterEncoding::Mapbox);

    EXPECT_EQ(demdata.dim, 16);
    EXPECT_EQ(demdata.stride, 20);
    EXPECT_EQ(demdata.getImage()->bytes(), size_t(20 * 20 * 4));
};

TEST(DEMData, ConstructorTerrarium) {
    PremultipliedImage image = fakeImage({16, 16});
    DEMData demdata(image, Tileset::RasterEncoding::Terrarium);

    EXPECT_EQ(demdata.dim, 16);
    EXPECT_EQ(demdata.stride, 20);
    EXPECT_EQ(demdata.getImage()->bytes(), size_t(20 * 20 * 4));
};

namespace {
// A plane rising 3 m a pixel to the east and 5 m to the south, from 1000 m.
PremultipliedImage slopeImage(Tileset::RasterEncoding encoding) {
    PremultipliedImage img({4, 4});
    for (uint32_t y = 0; y < 4; y++) {
        for (uint32_t x = 0; x < 4; x++) {
            const double elevation = 1000.0 + 3.0 * x + 5.0 * y;
            uint8_t* pixel = img.data.get() + (y * 4 + x) * 4;
            if (encoding == Tileset::RasterEncoding::Terrarium) {
                const double v = elevation + 32768.0;
                pixel[0] = static_cast<uint8_t>(static_cast<uint32_t>(v) / 256);
                pixel[1] = static_cast<uint8_t>(static_cast<uint32_t>(v) % 256);
                pixel[2] = 0;
            } else {
                const auto v = static_cast<uint32_t>((elevation + 10000.0) * 10.0);
                pixel[0] = static_cast<uint8_t>(v >> 16);
                pixel[1] = static_cast<uint8_t>(v >> 8);
                pixel[2] = static_cast<uint8_t>(v);
            }
            pixel[3] = 255;
        }
    }
    return img;
}
} // namespace

// AFX6: a copied edge halved the slope there and drew a lighter line along the tile's edge.
TEST(DEMData, InitialBorderCarriesTheSlope) {
    for (auto encoding : {Tileset::RasterEncoding::Mapbox, Tileset::RasterEncoding::Terrarium}) {
        DEMData dem(slopeImage(encoding), encoding);
        for (int y = -2; y < 6; y++) {
            for (int x = -2; x < 6; x++) {
                EXPECT_NEAR(dem.get(x, y), 1000 + 3 * x + 5 * y, 1) << x << "," << y;
            }
        }
    }
}

// A slope that runs below the encoding's floor is held at the floor, not wrapped round.
TEST(DEMData, InitialBorderStaysInRange) {
    PremultipliedImage img({4, 4});
    for (uint32_t y = 0; y < 4; y++) {
        for (uint32_t x = 0; x < 4; x++) {
            uint8_t* pixel = img.data.get() + (y * 4 + x) * 4;
            pixel[0] = 0;
            pixel[1] = 0;
            pixel[2] = static_cast<uint8_t>(x == 0 ? 1 : 100);
            pixel[3] = 255;
        }
    }
    DEMData dem(img, Tileset::RasterEncoding::Mapbox);
    EXPECT_EQ(dem.get(-1, 1), -10000);
    EXPECT_EQ(dem.get(-2, 1), -10000);
}

namespace {
PremultipliedImage terrariumImage(uint32_t size, const std::function<double(uint32_t, uint32_t)>& height) {
    PremultipliedImage img({size, size});
    for (uint32_t y = 0; y < size; y++) {
        for (uint32_t x = 0; x < size; x++) {
            const auto v = static_cast<uint32_t>((height(x, y) + 32768.0) * 256.0);
            uint8_t* pixel = img.data.get() + (y * size + x) * 4;
            pixel[0] = static_cast<uint8_t>(v >> 16);
            pixel[1] = static_cast<uint8_t>(v >> 8);
            pixel[2] = static_cast<uint8_t>(v);
            pixel[3] = 255;
        }
    }
    return img;
}
} // namespace

// 321 spikes at Javorina: the drop to the height past the model was carried on, upwards.
TEST(DEMData, InitialBorderEndsAtAStepOffFlatGround) {
    // Ground in the outer column and row, the flat height past the model inside them
    const auto ground = [](uint32_t x, uint32_t y) { return 1000.0 + 0.3 * x + 0.7 * y; };
    DEMData edges(terrariumImage(8,
                                 [&](uint32_t x, uint32_t y) {
                                     return x == 0 || y == 0 || x == 7 || y == 7 ? ground(x, y) : 891.0;
                                 }),
                  Tileset::RasterEncoding::Terrarium);
    // The flat height at the edge, ground inside: nothing is carried on downwards either
    DEMData inside(terrariumImage(8,
                                  [&](uint32_t x, uint32_t y) {
                                      return x == 0 || y == 0 || x == 7 || y == 7 ? 891.0 : ground(x, y);
                                  }),
                   Tileset::RasterEncoding::Terrarium);
    for (int y = -2; y < 10; y++) {
        for (int x = -2; x < 10; x++) {
            EXPECT_GE(edges.get(x, y), 891) << x << "," << y;
            EXPECT_LE(edges.get(x, y), 1010) << x << "," << y;
            if (x < 0 || y < 0 || x > 7 || y > 7) {
                EXPECT_EQ(inside.get(x, y), 891) << x << "," << y;
            }
        }
    }
}

// 321 a steep slope is no such step: its border still carries it on.
TEST(DEMData, InitialBorderCarriesASteepSlope) {
    DEMData dem(terrariumImage(8, [](uint32_t x, uint32_t y) { return 1000.0 + 25.0 * x + 40.0 * y; }),
                Tileset::RasterEncoding::Terrarium);
    for (int y = -2; y < 10; y++) {
        for (int x = -2; x < 10; x++) {
            EXPECT_EQ(dem.get(x, y), 1000 + 25 * x + 40 * y) << x << "," << y;
        }
    }
}

TEST(DEMData, BackfillNeighbor) {
    PremultipliedImage image1 = fakeImage({4, 4});
    DEMData dem0(image1, Tileset::RasterEncoding::Mapbox);

    PremultipliedImage image2 = fakeImage({4, 4});
    DEMData dem1(image2, Tileset::RasterEncoding::Mapbox);

    // Each neighbour fills two pixels deep, so the border carries the neighbour's two
    // nearest columns/rows rather than just its edge.
    dem0.backfillBorder(dem1, -1, 0);
    for (int y = 0; y < 4; y++) {
        // dx = -1, dy = 0: the left border of dem0 is the right edge of dem1
        EXPECT_EQ(dem0.get(-1, y), dem1.get(3, y));
        EXPECT_EQ(dem0.get(-2, y), dem1.get(2, y));
    }

    dem0.backfillBorder(dem1, 0, -1);
    // backfills TopCenter neighbor
    for (int x = 0; x < 4; x++) {
        EXPECT_EQ(dem0.get(x, -1), dem1.get(x, 3));
        EXPECT_EQ(dem0.get(x, -2), dem1.get(x, 2));
    }

    dem0.backfillBorder(dem1, 1, 0);
    // backfills Right neighbor
    for (int y = 0; y < 4; y++) {
        EXPECT_EQ(dem0.get(4, y), dem1.get(0, y));
        EXPECT_EQ(dem0.get(5, y), dem1.get(1, y));
    }

    dem0.backfillBorder(dem1, 0, 1);
    // backfills BottomCenter neighbor
    for (int x = 0; x < 4; x++) {
        EXPECT_EQ(dem0.get(x, 4), dem1.get(x, 0));
        EXPECT_EQ(dem0.get(x, 5), dem1.get(x, 1));
    }

    dem0.backfillBorder(dem1, -1, 1);
    // backfills BottomLeft neighbor
    EXPECT_EQ(dem0.get(-1, 4), dem1.get(3, 0));
    EXPECT_EQ(dem0.get(-2, 5), dem1.get(2, 1));

    dem0.backfillBorder(dem1, 1, 1);
    // backfills BottomRight neighbor
    EXPECT_EQ(dem0.get(4, 4), dem1.get(0, 0));
    EXPECT_EQ(dem0.get(5, 5), dem1.get(1, 1));

    dem0.backfillBorder(dem1, -1, -1);
    // backfills TopLeft neighbor
    EXPECT_EQ(dem0.get(-1, -1), dem1.get(3, 3));
    EXPECT_EQ(dem0.get(-2, -2), dem1.get(2, 2));

    dem0.backfillBorder(dem1, 1, -1);
    // backfills TopRight neighbor
    EXPECT_EQ(dem0.get(4, -1), dem1.get(0, 3));
    EXPECT_EQ(dem0.get(5, -2), dem1.get(1, 2));
};

TEST(DEMData, TerrariumNoData) {
    // A fresh image is all zeroes, i.e. terrarium no-data, bar one pixel put at a real
    // 256 m (129 * 256 - 32768). 128 would decode to 0 m and prove nothing.
    PremultipliedImage image({4, 4});
    for (size_t i = 3; i < image.bytes(); i += 4) {
        image.data[i] = 1; // alpha, as fakeImage does
    }
    image.data[(1 * 4 + 1) * 4] = 129;

    DEMData terrarium(image, Tileset::RasterEncoding::Terrarium);
    EXPECT_EQ(terrarium.get(0, 0), 0);
    EXPECT_EQ(terrarium.get(1, 1), 256);
    // No-data must not drag the tile's elevation range below sea level.
    EXPECT_EQ(terrarium.getMinElevation(), 0);
    EXPECT_EQ(terrarium.getMaxElevation(), 256);

    // Mapbox encoding has no no-data value; the same pixels decode as they always did.
    DEMData mapbox(image, Tileset::RasterEncoding::Mapbox);
    EXPECT_EQ(mapbox.get(0, 0), -10000);
};
