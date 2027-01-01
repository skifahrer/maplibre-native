#include <mln/test/util.hpp>

#include <mln/renderer/terrain_curtain.hpp>
#include <mln/shaders/gl/prelude.hpp>
#include <mln/shaders/gl/terrain.hpp>
#include <mln/shaders/gl/terrain_depth.hpp>

#if MLN_RENDER_BACKEND_METAL
#include <mln/shaders/mtl/common.hpp>
#include <mln/shaders/mtl/terrain.hpp>
#include <mln/shaders/mtl/terrain_depth.hpp>
#elif MLN_RENDER_BACKEND_VULKAN
#include <mln/shaders/vulkan/common.hpp>
#include <mln/shaders/vulkan/terrain.hpp>
#include <mln/shaders/vulkan/terrain_depth.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace mln;
using namespace mln::terrain;

namespace {
const CanonicalTileID tile{13, 4552, 2807};
const double size = 1.0 / 8192.0;
const double east = (4552 + 1) * size;
} // namespace

// 117 Ground all round: every edge hangs its curtain, as before.
TEST(TerrainCurtain, GroundAllRoundHangsEveryCurtain) {
    EXPECT_EQ(0, curtainlessEdges(tile, [](double, double) { return std::optional<bool>(true); }));
}

// 117 At the Tatras border a curtain hung into the void past its edge, a spike.
TEST(TerrainCurtain, NoGroundPastAnEdgeHangsNoCurtainThere) {
    const auto polandEast = [](double x, double) {
        return std::optional<bool>(x < east);
    };
    EXPECT_EQ(RightEdge, curtainlessEdges(tile, polandEast));
}

// 117 A short gap near a corner, between the old nine samples, still kept its curtain.
TEST(TerrainCurtain, AGapNearACornerIsFound) {
    const double top = 2807 * size;
    const auto gap = [&](double x, double y) {
        return std::optional<bool>(!(x >= east && y < top + size / 100));
    };
    EXPECT_EQ(RightEdge, curtainlessEdges(tile, gap) & RightEdge);
}

// 117 Where no height model is loaded nothing is known, so the curtain stays.
TEST(TerrainCurtain, UnknownGroundKeepsTheCurtain) {
    EXPECT_EQ(0, curtainlessEdges(tile, [](double, double) { return std::optional<bool>(); }));
}

// 117 The edges ride in the DEM size's fraction and leave the size whole.
TEST(TerrainCurtain, TheEdgesRideInTheFraction) {
    const float packed = withGroundFlags(256.0f, RightEdge | BottomEdge | LacksGround);
    EXPECT_EQ(256.0f, std::floor(packed));
    EXPECT_EQ(RightEdge | BottomEdge | LacksGround,
              static_cast<int>(std::lround((packed - std::floor(packed)) * 32.0f)));
    EXPECT_EQ(512.0f, withGroundFlags(512.0f, 0));
    // 359 every flag set still leaves the largest height tile's size whole
    EXPECT_EQ(1024.0f, std::floor(withGroundFlags(1024.0f, 31)));
}

namespace {
// Terrain-RGB: 0.1 m a step from -10000 m
DEMData demOf(int32_t dim, const std::function<float(int32_t, int32_t)>& height) {
    PremultipliedImage image({static_cast<uint32_t>(dim), static_cast<uint32_t>(dim)});
    for (int32_t y = 0; y < dim; ++y) {
        for (int32_t x = 0; x < dim; ++x) {
            const auto value = static_cast<uint32_t>(std::lround((height(x, y) + 10000.0f) * 10.0f));
            uint8_t* pixel = image.data.get() + 4 * (static_cast<std::size_t>(y) * dim + x);
            pixel[0] = static_cast<uint8_t>(value >> 16);
            pixel[1] = static_cast<uint8_t>(value >> 8);
            pixel[2] = static_cast<uint8_t>(value);
            pixel[3] = 255;
        }
    }
    return {image, Tileset::RasterEncoding::Mapbox};
}
const auto wholeTile = [](int32_t dim) {
    return std::array<float, 4>{{1.0f / 8192.0f, 0.0f, 0.0f, static_cast<float>(dim)}};
};
} // namespace

// 359 the ground's shader read this grid for every vertex: 3D drew 15 frames a second on Android
TEST(TerrainCurtain, GroundEverywhereIsNotBare) {
    const auto dem = demOf(256, [](int32_t, int32_t) { return 1200.0f; });
    EXPECT_FALSE(BarePixels(dem, -100.0f).any(wholeTile(256)));
    EXPECT_FALSE(BarePixels(dem, std::nullopt).any(wholeTile(256)));
}

// 359 a model that ends inside the tile, and the child tiles on either side of its edge
TEST(TerrainCurtain, ATileIsBareWhereItsPartOfTheModelEnds) {
    const auto dem = demOf(256, [](int32_t x, int32_t) { return x < 128 ? 1200.0f : -100.0f; });
    const BarePixels bare(dem, -100.0f);
    EXPECT_TRUE(bare.any(wholeTile(256)));
    const auto child = [](float x) {
        return std::array<float, 4>{{0.25f / 8192.0f, x, 0.0f, 256.0f}};
    };
    EXPECT_FALSE(bare.any(child(0.0f)));
    EXPECT_TRUE(bare.any(child(0.25f)));
    EXPECT_TRUE(bare.any(child(0.5f)));
    // no plane known: no place counts as bare, as when the shader had none
    EXPECT_FALSE(BarePixels(dem, std::nullopt).any(wholeTile(256)));
    EXPECT_FALSE(BarePixels(dem, -50.0f).any(wholeTile(256)));
}

namespace {
// What every vertex worked out in the shader before, read for read
bool bareAsTheShaderSaid(const DEMData& dem, float plane, const std::array<float, 4>& coords) {
    const int32_t hi = dem.dim + 3;
    for (int y = 0; y <= 8; ++y) {
        for (int x = 0; x <= 8; ++x) {
            const float px = static_cast<float>(x) * 1024.0f * coords[0] + coords[1];
            const float py = static_cast<float>(y) * 1024.0f * coords[0] + coords[2];
            const auto cx = std::clamp(static_cast<int32_t>(std::floor(px * coords[3] + 2.0f)), 0, hi);
            const auto cy = std::clamp(static_cast<int32_t>(std::floor(py * coords[3] + 2.0f)), 0, hi);
            if (std::abs(dem.getElevation(cx - 2, cy - 2) - plane) <= 0.002f) {
                return true;
            }
        }
    }
    return false;
}
} // namespace

// 359 a hole, an edge across the tile, a model all gone, and ground at the plane's own height
TEST(TerrainCurtain, ATileIsBareWhereTheShaderSaidSo) {
    const std::vector<std::function<float(int32_t, int32_t)>> models = {
        [](int32_t x, int32_t y) { return std::hypot(x - 130, y - 66) < 9 ? -100.0f : 900.0f; },
        [](int32_t x, int32_t y) { return x + 2 * y > 400 ? -100.0f : 900.0f; },
        [](int32_t, int32_t) { return -100.0f; },
        [](int32_t x, int32_t y) { return static_cast<float>((x * 7 + y * 13) % 400) - 200.0f; },
        [](int32_t, int32_t) { return -99.0f; },
    };
    int bareTiles = 0;
    int groundTiles = 0;
    for (std::size_t model = 0; model < models.size(); ++model) {
        for (const bool late : {false, true}) {
            auto dem = demOf(256, models[model]);
            if (late) {
                // a neighbour's heights that arrive after the tile's own
                dem.backfillBorder(demOf(256, [](int32_t, int32_t) { return -100.0f; }), 0, 1);
            }
            const BarePixels bare(dem, -100.0f);
            // the tile itself, then each tile one to four levels deeper that is drawn from it
            for (int depth = 0; depth <= 4; ++depth) {
                const int across = 1 << depth;
                for (int y = 0; y < across; ++y) {
                    for (int x = 0; x < across; ++x) {
                        const float part = 1.0f / static_cast<float>(across);
                        const std::array<float, 4> coords{
                            {part / 8192.0f, static_cast<float>(x) * part, static_cast<float>(y) * part, 256.0f}};
                        const bool expected = bareAsTheShaderSaid(dem, -100.0f, coords);
                        EXPECT_EQ(expected, bare.any(coords))
                            << "model " << model << " late " << late << " depth " << depth << " " << x << "," << y;
                        ++(expected ? bareTiles : groundTiles);
                    }
                }
            }
        }
    }
    EXPECT_GT(bareTiles, 100);
    EXPECT_GT(groundTiles, 100);
}

// 359 the last row of the grid lies in the border, which a neighbour without ground fills
TEST(TerrainCurtain, ABareNeighbourIsSeenThroughTheBorder) {
    auto dem = demOf(256, [](int32_t, int32_t) { return 1200.0f; });
    const auto beside = demOf(256, [](int32_t, int32_t) { return -100.0f; });
    EXPECT_FALSE(BarePixels(dem, -100.0f).any(wholeTile(256)));
    dem.backfillBorder(beside, 1, 0);
    EXPECT_TRUE(BarePixels(dem, -100.0f).any(wholeTile(256)));
}

#if MLN_RENDER_BACKEND_METAL
// 117 Both Metal terrain passes read the size whole and the flagged edges.
// 122, 125 Only Metal builds this, and under -Werror.
// 143 a flagged edge hangs its curtain to the table, the clay face, rather than none.
TEST(TerrainCurtain, TheMetalShadersReadTheEdges) {
    EXPECT_NE(std::string::npos, std::string(shaders::prelude).find("inline bool faces_no_ground("));
    EXPECT_NE(std::string::npos, std::string(shaders::prelude).find("inline float curtain_depth("));
    EXPECT_NE(std::string::npos, std::string(shaders::prelude).find("inline bool lacks_ground("));
    using Terrain = shaders::ShaderSource<shaders::BuiltIn::TerrainShader, gfx::Backend::Type::Metal>;
    using Depth = shaders::ShaderSource<shaders::BuiltIn::TerrainDepthShader, gfx::Backend::Type::Metal>;
    for (const std::string& source : {std::string(Terrain::source), std::string(Depth::source)}) {
        EXPECT_NE(std::string::npos, source.find("floor(drawable.dem_coords.w)"));
        EXPECT_NE(std::string::npos, source.find("faces_no_ground(pos, drawable.dem_coords.w)"));
        EXPECT_NE(std::string::npos, source.find("curtain_depth(elevation, to_table,"));
    }
}
#endif

// 310 On OpenGL and Vulkan the plane a model writes where it has no ground stood as real ground.
namespace {
template <gfx::Backend::Type backend>
void expectNoGroundIsKnown(const std::string& demCoords) {
    using namespace shaders;
    const std::string prelude(ShaderSource<BuiltIn::Prelude, backend>::vertex);
    for (const auto* helper : {"bool dem_has_ground(", "bool faces_no_ground(", "bool lacks_ground("}) {
        EXPECT_NE(std::string::npos, prelude.find(helper)) << helper;
    }
    // Symbols and other raised layers stand on the same ground: dem_coords.w is the plane
    EXPECT_NE(std::string::npos, prelude.find("dem_exaggeration, dem_coords.w);"));

    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, backend>::vertex);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, backend>::vertex);
    for (const auto& source : {terrain, depth}) {
        EXPECT_NE(std::string::npos, source.find("no_ground, ground);"));
        EXPECT_NE(std::string::npos, source.find("curtain_depth("));
    }
    EXPECT_NE(std::string::npos, terrain.find("floor(" + demCoords + ".w)"));
    EXPECT_NE(std::string::npos, terrain.find("faces_no_ground(pos, " + demCoords + ".w)"));
}
} // namespace

TEST(TerrainCurtain, TheOpenGLShadersKnowNoGround) {
    expectNoGroundIsKnown<gfx::Backend::Type::OpenGL>("u_dem_tile_coords");
}

#if MLN_RENDER_BACKEND_VULKAN
TEST(TerrainCurtain, TheVulkanShadersKnowNoGround) {
    expectNoGroundIsKnown<gfx::Backend::Type::Vulkan>("drawable.dem_coords");
}
#endif

// 326 A range ended in a wall down to sea level: no backend draws a triangle into no ground.
namespace {
template <gfx::Backend::Type backend>
void expectNoTriangleIntoNoGround(const std::string& discards) {
    using namespace shaders;
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, backend>::fragment);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, backend>::fragment);
    for (const auto& source : {terrain, depth}) {
        EXPECT_NE(std::string::npos, source.find(discards)) << discards;
    }
}
} // namespace

TEST(TerrainCurtain, TheOpenGLShadersDrawNoTriangleIntoNoGround) {
    expectNoTriangleIntoNoGround<gfx::Backend::Type::OpenGL>("v_none > 0.001 && v_none < 0.999");
}

#if MLN_RENDER_BACKEND_VULKAN
TEST(TerrainCurtain, TheVulkanShadersDrawNoTriangleIntoNoGround) {
    expectNoTriangleIntoNoGround<gfx::Backend::Type::Vulkan>("frag_none > 0.001 && frag_none < 0.999");
}
#endif

#if MLN_RENDER_BACKEND_METAL
TEST(TerrainCurtain, TheMetalShadersDrawNoTriangleIntoNoGround) {
    using namespace shaders;
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::Metal>::source);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::Metal>::source);
    for (const auto& source : {terrain, depth}) {
        EXPECT_NE(std::string::npos, source.find("on_clay_face(in.none)"));
        // 330 left undrawn only without a background: the sky stood in the ground as a blue patch
        EXPECT_NE(std::string::npos, source.find("props.wall_color.a <= 0.0"));
    }
}
#endif

// 330 The wall takes the map's background; the depth pass draws it too, so it hides labels.
TEST(TerrainCurtain, TheOpenGLWallTakesTheMapsBackground) {
    using namespace shaders;
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::OpenGL>::fragment);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::OpenGL>::vertex);
    EXPECT_NE(std::string::npos, terrain.find("wall && v_wall.a <= 0.0"));
    EXPECT_NE(std::string::npos, depth.find("u_wall_color.a <= 0.0 &&"));
}

// 364 Turning 3D worked every tile's edges out again as soon as one height tile came or went.
namespace {
/// A world whose height tiles are all at zoom 13; those in `bare` have no ground.
struct HeightTiles {
    std::set<UnwrappedTileID> loaded;
    std::set<UnwrappedTileID> bare;
    mutable std::set<CanonicalTileID> asked;

    void update(CurtainlessTiles& tiles, const std::set<UnwrappedTileID>& mesh, std::optional<float> plane = 0.0f) {
        asked.clear();
        tiles.update(mesh,
                     {loaded.begin(), loaded.end()},
                     plane,
                     [&](const CanonicalTileID& from, double x, double y) -> std::optional<bool> {
                         asked.insert(from);
                         const UnwrappedTileID at(13, static_cast<int64_t>(x * 8192), static_cast<int64_t>(y * 8192));
                         if (!loaded.contains(at)) return std::nullopt;
                         return !bare.contains(at);
                     });
    }
};
UnwrappedTileID at13(int64_t x, int64_t y) {
    return {13, x, y};
}
} // namespace

TEST(TerrainCurtain, EdgesAreWorkedOutOnceWhileNothingChanges) {
    HeightTiles world{.loaded = {at13(10, 10), at13(11, 10)}, .bare = {at13(11, 10)}, .asked = {}};
    CurtainlessTiles tiles;
    world.update(tiles, {at13(10, 10)});
    EXPECT_EQ(RightEdge, tiles.of(at13(10, 10)));
    EXPECT_EQ(1u, world.asked.size());
    world.update(tiles, {at13(10, 10)});
    EXPECT_TRUE(world.asked.empty());
    EXPECT_EQ(RightEdge, tiles.of(at13(10, 10)));
}

TEST(TerrainCurtain, OnlyTilesBesideAChangedHeightTileAreWorkedOutAgain) {
    HeightTiles world{.loaded = {at13(10, 10), at13(20, 10)}, .bare = {at13(11, 10)}, .asked = {}};
    CurtainlessTiles tiles;
    const std::set<UnwrappedTileID> mesh{at13(10, 10), at13(20, 10)};
    world.update(tiles, mesh);
    EXPECT_EQ(0, tiles.of(at13(10, 10)));
    // The neighbour loads later: its tile learns of it, the far one is not asked
    world.loaded.insert(at13(11, 10));
    world.update(tiles, mesh);
    EXPECT_EQ(RightEdge, tiles.of(at13(10, 10)));
    EXPECT_EQ(std::set<CanonicalTileID>{at13(10, 10).canonical}, world.asked);
    // And it is forgotten when the neighbour goes
    world.loaded.erase(at13(11, 10));
    world.update(tiles, mesh);
    EXPECT_EQ(0, tiles.of(at13(10, 10)));
}

TEST(TerrainCurtain, AnotherPlaneWorksAllEdgesOutAgain) {
    HeightTiles world{.loaded = {at13(10, 10)}, .bare = {}, .asked = {}};
    CurtainlessTiles tiles;
    world.update(tiles, {at13(10, 10), at13(11, 10)}, 0.0f);
    world.update(tiles, {at13(10, 10), at13(11, 10)}, std::nullopt);
    EXPECT_EQ(2u, world.asked.size());
}

TEST(TerrainCurtain, KeptEdgesAreTheOnesAFreshStartFinds) {
    HeightTiles world{.loaded = {}, .bare = {}, .asked = {}};
    CurtainlessTiles kept;
    std::minstd_rand turn(364);
    const auto some = [&] {
        return at13(100 + turn() % 7, 100 + turn() % 7);
    };
    for (int i = 0; i < 49; i += 3) world.bare.insert(at13(100 + i % 7, 100 + i / 7));
    for (int step = 0; step < 300; ++step) {
        const auto id = some();
        if (!world.loaded.erase(id)) world.loaded.insert(id);
        std::set<UnwrappedTileID> mesh;
        while (mesh.size() < 12) mesh.insert(some());
        // A coarser tile of the mesh has several of them along each edge
        mesh.insert(UnwrappedTileID(11, 25, 25));
        world.update(kept, mesh);
        CurtainlessTiles fresh;
        world.update(fresh, mesh);
        for (const auto& tileID : mesh) {
            ASSERT_EQ(fresh.of(tileID), kept.of(tileID)) << "step " << step;
        }
    }
}

// 362 bug: near a range's end white gaps stood between tiles. Their curtain over the cracks was a
// sixteenth, 61 m at zoom 13; the wall that is drawn there now hides a full one.
TEST(TerrainCurtain, TheOpenGLCurtainIsShortOnlyWithoutAWall) {
    using namespace shaders;
    const std::string rule = "lip_or(u_elevation_offset, edge_tile && u_wall_color.a <= 0.0)";
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::OpenGL>::vertex);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::OpenGL>::vertex);
    EXPECT_NE(std::string::npos, terrain.find(rule));
    EXPECT_NE(std::string::npos, depth.find(rule));
}

#if MLN_RENDER_BACKEND_VULKAN
TEST(TerrainCurtain, TheVulkanCurtainIsShortOnlyWithoutAWall) {
    using namespace shaders;
    const std::string rule = "lip_or(props.elevation_offset, edge_tile && props.wall_color.a <= 0.0)";
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::Vulkan>::vertex);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::Vulkan>::vertex);
    EXPECT_NE(std::string::npos, terrain.find(rule));
    EXPECT_NE(std::string::npos, depth.find(rule));
}
#endif

#if MLN_RENDER_BACKEND_METAL
TEST(TerrainCurtain, TheMetalCurtainIsShortOnlyWithoutAWall) {
    using namespace shaders;
    const std::string rule = "lip_or(props.elevation_offset, edge_tile && props.wall_color.a <= 0.0)";
    const std::string terrain(ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::Metal>::source);
    const std::string depth(ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::Metal>::source);
    EXPECT_NE(std::string::npos, terrain.find(rule));
    EXPECT_NE(std::string::npos, depth.find(rule));
}
#endif
