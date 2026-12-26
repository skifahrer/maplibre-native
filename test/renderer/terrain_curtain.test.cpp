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

#include <optional>
#include <string>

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
    const float packed = withCurtainlessEdges(256.0f, RightEdge | BottomEdge);
    EXPECT_EQ(256.0f, std::floor(packed));
    EXPECT_EQ(RightEdge | BottomEdge, static_cast<int>(std::lround((packed - std::floor(packed)) * 16.0f)));
    EXPECT_EQ(512.0f, withCurtainlessEdges(512.0f, 0));
}

#if MLN_RENDER_BACKEND_METAL
// 117 Both Metal terrain passes read the size whole and the flagged edges.
// 122, 125 Only Metal builds this, and under -Werror.
// 143 a flagged edge hangs its curtain to the table, the clay face, rather than none.
TEST(TerrainCurtain, TheMetalShadersReadTheEdges) {
    EXPECT_NE(std::string::npos, std::string(shaders::prelude).find("inline bool faces_no_ground("));
    EXPECT_NE(std::string::npos, std::string(shaders::prelude).find("inline float curtain_depth("));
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
    for (const auto* helper : {"bool dem_has_ground(", "bool faces_no_ground(", "bool ground_throughout("}) {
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
