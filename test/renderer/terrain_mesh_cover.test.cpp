#include <mln/test/util.hpp>

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/context.hpp>
#include <mln/gfx/headless_backend.hpp>

#include <mln/map/camera.hpp>
#include <mln/map/transform.hpp>
#include <mln/renderer/drape_budget.hpp>
#include <mln/renderer/render_terrain.hpp>
#include <mln/util/tile_cover.hpp>
#include <mln/tile/tile_id.hpp>
#include <mln/util/constants.hpp>
#include <mln/math/angles.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <set>

using namespace mln;

namespace {
UnwrappedTileID z2(uint32_t x, uint32_t y) {
    return UnwrappedTileID(0, CanonicalTileID(2, x, y));
}

// The whole z2 world: a 4x4 grid, small enough to work out distances by hand.
std::set<UnwrappedTileID> wholeZ2() {
    std::set<UnwrappedTileID> tiles;
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            tiles.insert(z2(x, y));
        }
    }
    return tiles;
}

constexpr std::array<double, 2> worldCentre{{0.5, 0.5}};

// A 512 px map centred on the equator at 90°E (x = 0.75, y = 0.5 in normalized mercator).
void look(Transform& transform, double pitch, double bearing) {
    transform.resize({512, 512});
    transform.jumpTo(
        CameraOptions().withCenter(LatLng{0.0, 90.0}).withZoom(10.0).withPitch(pitch).withBearing(bearing));
}

// The camera's position from the free-camera API: where the ground under it is, worked out
// independently of RenderTerrain.
std::array<double, 2> cameraGround(const Transform& transform) {
    const vec3 position = *transform.getFreeCameraOptions().position;
    return {{position[0], position[1]}};
}

UnwrappedTileID z10At(double x, double y) {
    return UnwrappedTileID(0, CanonicalTileID(10, static_cast<uint32_t>(x * 1024), static_cast<uint32_t>(y * 1024)));
}
} // namespace

TEST(TerrainMeshCover, CapKeepsTheTilesNearestTheOrigin) {
    const std::set<UnwrappedTileID> middle{z2(1, 1), z2(2, 1), z2(1, 2), z2(2, 2)};
    EXPECT_EQ(middle, RenderTerrain::nearestMeshTiles(wholeZ2(), 4, worldCentre));
}

TEST(TerrainMeshCover, CapKeepsTheTilesThatBeginNearest) {
    // The z1 tile reaches the origin, though its centre is farther than the z3 tile's; ranked
    // by centre it would be dropped and leave a hole between the origin and the z3 tile.
    const UnwrappedTileID big(0, CanonicalTileID(1, 0, 0));
    const UnwrappedTileID small(0, CanonicalTileID(3, 5, 4));
    EXPECT_EQ(std::set<UnwrappedTileID>{big}, RenderTerrain::nearestMeshTiles({big, small}, 1, worldCentre));
}

TEST(TerrainMeshCover, CapBreaksTiesByTileID) {
    // Past the middle four, the eight edge tiles beside them lie equally far from the centre;
    // the two with the lowest IDs stay, so the same view always keeps the same tiles.
    const std::set<UnwrappedTileID> expected{z2(1, 1), z2(2, 1), z2(1, 2), z2(2, 2), z2(0, 1), z2(0, 2)};
    EXPECT_EQ(expected, RenderTerrain::nearestMeshTiles(wholeZ2(), 6, worldCentre));
}

TEST(TerrainMeshCover, NoCapOrRoomToSpareKeepsEveryTile) {
    EXPECT_EQ(wholeZ2(), RenderTerrain::nearestMeshTiles(wholeZ2(), 0, worldCentre));
    EXPECT_EQ(wholeZ2(), RenderTerrain::nearestMeshTiles(wholeZ2(), 16, worldCentre));
    EXPECT_EQ(wholeZ2(), RenderTerrain::nearestMeshTiles(wholeZ2(), 64, worldCentre));
}

namespace {
std::vector<OverscaledTileID> overscaled(const std::set<UnwrappedTileID>& tiles) {
    std::vector<OverscaledTileID> out;
    for (const auto& id : tiles) {
        out.emplace_back(id.canonical.z, id.wrap, id.canonical);
    }
    return out;
}

OverscaledTileID z1(uint32_t x, uint32_t y) {
    return {1, 0, CanonicalTileID(1, x, y)};
}

OverscaledTileID z2o(uint32_t x, uint32_t y) {
    return {2, 0, CanonicalTileID(2, x, y)};
}
} // namespace

// Over the budget the far tiles go coarser rather than missing: the ground stays whole to the
// edge, the tiles nearest the origin keep their level. Here the origin is in the top-left tile,
// and the three far quarters each become one z1 tile.
TEST(TerrainMeshCover, OverTheBudgetTheFarTilesMergeIntoTheirParents) {
    auto tiles = overscaled(wholeZ2());
    util::mergeFarthestTiles(tiles, 7, {{0.1, 0.1}}, 0);
    const std::set<OverscaledTileID> merged(tiles.begin(), tiles.end());
    const std::set<OverscaledTileID> expected{z2o(0, 0), z2o(1, 0), z2o(0, 1), z2o(1, 1), z1(1, 0), z1(0, 1), z1(1, 1)};
    EXPECT_EQ(expected, merged);
}

// A source cannot go coarser than its minzoom: there the nearest are kept, as before.
TEST(TerrainMeshCover, MergingStopsAtTheMinzoom) {
    auto tiles = overscaled(wholeZ2());
    util::mergeFarthestTiles(tiles, 7, {{0.1, 0.1}}, 2);
    EXPECT_EQ(tiles.size(), 7u);
    for (const auto& id : tiles) {
        EXPECT_EQ(id.overscaledZ, 2);
    }
}

// A deep cover far over the budget merged its far tiles until the parents spanned the origin,
// swallowing the near ground: a merged tile is never wider than twice its distance from it.
TEST(TerrainMeshCover, MergingNeverCoarsensTheGroundAtTheOrigin) {
    std::vector<OverscaledTileID> tiles;
    for (uint32_t x = 0; x < 64; x++) {
        for (uint32_t y = 0; y < 64; y++) {
            tiles.emplace_back(6, 0, CanonicalTileID(6, x, y));
        }
    }
    const std::array<double, 2> origin{{0.5 / 64, 0.5 / 64}};
    util::mergeFarthestTiles(tiles, 40, origin, 0);
    EXPECT_LE(tiles.size(), 40u);
    const OverscaledTileID atOrigin{6, 0, CanonicalTileID(6, 0, 0)};
    EXPECT_NE(std::find(tiles.begin(), tiles.end(), atOrigin), tiles.end());
    for (const auto& id : tiles) {
        const double size = 1.0 / (1 << id.canonical.z);
        if (id.canonical.z < 6) {
            EXPECT_LE(size * size, 4 * util::nearestPointDistance2(id.canonical, id.wrap, origin))
                << util::toString(id);
        }
    }
}

TEST(TerrainMeshCover, RoomToSpareMergesNothing) {
    auto tiles = overscaled(wholeZ2());
    util::mergeFarthestTiles(tiles, 16, {{0.1, 0.1}}, 0);
    EXPECT_EQ(tiles.size(), 16u);
}

TEST(TerrainMeshCover, CapOriginWithoutTiltIsTheMapCentre) {
    Transform transform;
    transform.resize({512, 512});
    transform.jumpTo(CameraOptions().withCenter(LatLng{0.0, 90.0}).withZoom(10.0));

    const auto origin = RenderTerrain::meshTileCapOrigin(transform.getState());
    EXPECT_NEAR(0.75, origin[0], 1e-9);
    EXPECT_NEAR(0.5, origin[1], 1e-9);
}

TEST(TerrainMeshCover, CapOriginIsTheGroundUnderATiltedCamera) {
    for (const double bearing : {0.0, 90.0, 225.0}) {
        Transform transform;
        look(transform, 60.0, bearing);

        const auto origin = RenderTerrain::meshTileCapOrigin(transform.getState());
        const auto camera = cameraGround(transform);
        // 1e-7 of the world is a few metres, well inside a z10 tile.
        EXPECT_NEAR(camera[0], origin[0], 1e-7) << "bearing " << bearing;
        EXPECT_NEAR(camera[1], origin[1], 1e-7) << "bearing " << bearing;
    }
}

TEST(TerrainMeshCover, CapKeepsTheTileUnderATiltedCamera) {
    // Facing north at a 60° tilt, the camera stands south of the centre. Of two tiles as far
    // from the centre, one under the camera and one as far ahead of the centre, the cap keeps
    // the one under the camera: the biggest on screen, where the other is near the horizon.
    Transform transform;
    look(transform, 60.0, 0.0);
    const auto origin = RenderTerrain::meshTileCapOrigin(transform.getState());
    const double behind = origin[1] - 0.5;
    ASSERT_GT(behind, 1.0 / 1024) << "the camera should stand more than a z10 tile behind the centre";

    const UnwrappedTileID underTheCamera = z10At(0.75, 0.5 + behind);
    const UnwrappedTileID ahead = z10At(0.75, 0.5 - behind);
    const std::set<UnwrappedTileID> kept = RenderTerrain::nearestMeshTiles({underTheCamera, ahead}, 1, origin);
    EXPECT_EQ(std::set<UnwrappedTileID>{underTheCamera}, kept);
}

namespace {
int meshMaxZoom(TerrainLoadMode mode, uint8_t demMaxZoom) {
    return RenderTerrain::meshMaxZoom(mode, demMaxZoom);
}

constexpr TerrainLoadMode allModes[] = {
    TerrainLoadMode::Quality, TerrainLoadMode::Balanced, TerrainLoadMode::Performance, TerrainLoadMode::CloseUp};
} // namespace

TEST(TerrainMeshCover, MeshGoesPastACoarseDEMAsFarAsTheModeAffords) {
    // A z12 DEM: Performance meshes to z14 and Balanced to z15.
    EXPECT_EQ(14, meshMaxZoom(TerrainLoadMode::Performance, 12));
    EXPECT_EQ(15, meshMaxZoom(TerrainLoadMode::Balanced, 12));
}

TEST(TerrainMeshCover, ADeepDEMGetsFewOrNoExtraLevels) {
    // A z15 DEM (lidar) is already as deep as Performance and Balanced go.
    EXPECT_EQ(15, meshMaxZoom(TerrainLoadMode::Performance, 15));
    EXPECT_EQ(15, meshMaxZoom(TerrainLoadMode::Balanced, 15));
}

TEST(TerrainMeshCover, QualityFollowsTheViewAsGlJsDoes) {
    // maplibre-gl-js's TerrainSourceCache covers to z22 whatever the DEM's maxzoom, clamping only
    // the DEM lookup; in Quality only the tile cap (and the coarsening before it) bounds the mesh.
    for (const uint8_t demMaxZoom : {6, 12, 15, 18, 22}) {
        EXPECT_EQ(util::DEFAULT_MAX_ZOOM, meshMaxZoom(TerrainLoadMode::Quality, demMaxZoom));
    }
}

TEST(TerrainMeshCover, CloseUpFollowsTheViewOnPerformancesBudget) {
    for (const uint8_t demMaxZoom : {6, 12, 15}) {
        EXPECT_EQ(util::DEFAULT_MAX_ZOOM, meshMaxZoom(TerrainLoadMode::CloseUp, demMaxZoom));
    }
    const auto closeUp = terrainLoadBudget(TerrainLoadMode::CloseUp);
    const auto performance = terrainLoadBudget(TerrainLoadMode::Performance);
    EXPECT_EQ(performance.maxMeshTiles, closeUp.maxMeshTiles);
    EXPECT_EQ(performance.newTileBuildsPerFrame, closeUp.newTileBuildsPerFrame);
    EXPECT_EQ(performance.drapeRerendersPerFrame, closeUp.drapeRerendersPerFrame);
}

// 78: steeply tipped, Performance's 24M texels blurred the photos halfway to the horizon; the
// fewer mesh tiles and builds a frame keep it fast, not a smaller drape.
TEST(TerrainMeshCover, EveryBudgetedModeDrapesAsSharpAsBalanced) {
    const auto balanced = terrainLoadBudget(TerrainLoadMode::Balanced).drapeTexels;
    EXPECT_EQ(balanced, terrainLoadBudget(TerrainLoadMode::Performance).drapeTexels);
    EXPECT_EQ(balanced, terrainLoadBudget(TerrainLoadMode::CloseUp).drapeTexels);
    EXPECT_LT(balanced, terrainLoadBudget(TerrainLoadMode::Quality).drapeTexels);
}

TEST(TerrainMeshCover, MeshIsNeverShallowerThanTheDEM) {
    for (const auto mode : allModes) {
        EXPECT_LE(18, meshMaxZoom(mode, 18));
    }
    EXPECT_EQ(18, meshMaxZoom(TerrainLoadMode::Balanced, 18));
    EXPECT_EQ(18, meshMaxZoom(TerrainLoadMode::Performance, 18));
}

TEST(TerrainMeshCover, BalancedAndPerformanceGoAtMostThreeLevelsPastTheDEM) {
    EXPECT_EQ(9, meshMaxZoom(TerrainLoadMode::Balanced, 6));
    EXPECT_EQ(9, meshMaxZoom(TerrainLoadMode::Performance, 6));
}

namespace {
UnwrappedTileID tile(uint8_t z, uint32_t x, uint32_t y) {
    return UnwrappedTileID(0, CanonicalTileID(z, x, y));
}

// Whether every tile of `original` lies inside a tile of `cover`.
bool coversAll(const std::set<UnwrappedTileID>& cover, const std::set<UnwrappedTileID>& original) {
    return std::ranges::all_of(original, [&](const UnwrappedTileID& id) {
        return std::ranges::any_of(cover, [&](const UnwrappedTileID& c) { return c == id || id.isChildOf(c); });
    });
}

constexpr std::array<double, 2> northWestCorner{{0.0, 0.0}};
} // namespace

TEST(TerrainMeshCover, CoarseningLeavesACoverWithinTheCapAlone) {
    EXPECT_EQ(wholeZ2(), RenderTerrain::coarsenFarMeshTiles(wholeZ2(), 16, 0, worldCentre));
    EXPECT_EQ(wholeZ2(), RenderTerrain::coarsenFarMeshTiles(wholeZ2(), 0, 0, worldCentre));
}

TEST(TerrainMeshCover, CoarseningMergesTheFarthestTilesFirst) {
    // Seen from the north-west corner, the south-east quarter is farthest: its four z2 tiles
    // become their z1 parent (13 tiles). Then the south-west and north-east quarters lie as far;
    // the lower ID, z1 (0,1), merges, which leaves 10. The northern half, nearer the corner,
    // keeps all its z2 tiles.
    const std::set<UnwrappedTileID> expected{tile(1, 1, 1),
                                             tile(1, 0, 1),
                                             tile(2, 0, 0),
                                             tile(2, 1, 0),
                                             tile(2, 2, 0),
                                             tile(2, 3, 0),
                                             tile(2, 0, 1),
                                             tile(2, 1, 1),
                                             tile(2, 2, 1),
                                             tile(2, 3, 1)};
    EXPECT_EQ(expected, RenderTerrain::coarsenFarMeshTiles(wholeZ2(), 10, 1, northWestCorner));
}

TEST(TerrainMeshCover, CoarseningNeverGoesShallowerThanTheMinimumZoom) {
    // All tiles already at the minimum zoom: nothing changes, and the cap is left to drop tiles.
    EXPECT_EQ(wholeZ2(), RenderTerrain::coarsenFarMeshTiles(wholeZ2(), 4, 2, worldCentre));
}

TEST(TerrainMeshCover, CoarseningKeepsAllTheGroundCoveredWithinTheCap) {
    // The 64 z4 tiles of z1 tile (0,0), seen from the north-west corner, down to 12 tiles, no
    // coarser than z2 (like a mesh three levels past a z2 DEM).
    std::set<UnwrappedTileID> original;
    for (uint32_t y = 0; y < 8; ++y) {
        for (uint32_t x = 0; x < 8; ++x) {
            original.insert(tile(4, x, y));
        }
    }
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 12, 2, northWestCorner);
    EXPECT_LE(coarse.size(), 12u);
    EXPECT_TRUE(coversAll(coarse, original));
    EXPECT_TRUE(coarse.contains(tile(4, 0, 0))) << "the tile nearest the camera keeps its zoom";
    // Detail falls off with distance: the four z4 tiles at the corner, z3 around them, z2 beyond.
    const std::set<UnwrappedTileID> expected{tile(4, 0, 0),
                                             tile(4, 1, 0),
                                             tile(4, 0, 1),
                                             tile(4, 1, 1),
                                             tile(3, 1, 0),
                                             tile(3, 0, 1),
                                             tile(3, 1, 1),
                                             tile(2, 1, 0),
                                             tile(2, 0, 1),
                                             tile(2, 1, 1)};
    EXPECT_EQ(expected, coarse);
}

TEST(TerrainMeshCover, CoarseningAWideCoverIsFast) {
    // A camera high over rising ground puts thousands of tiles in the cover (6,000 in a test
    // view), far more than the cap. Merging them took a pass over the whole cover for each merge,
    // seconds a frame. The 16,384 z7 tiles of the world go down to 64 in well under a second.
    std::set<UnwrappedTileID> original;
    for (uint32_t y = 0; y < 128; ++y) {
        for (uint32_t x = 0; x < 128; ++x) {
            original.insert(tile(7, x, y));
        }
    }
    const auto start = std::chrono::steady_clock::now();
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 64, 0, northWestCorner);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LE(coarse.size(), 64u);
    EXPECT_TRUE(coversAll(coarse, original));
    EXPECT_LT(elapsed, std::chrono::seconds(10)) << "coarsening the cover took too long";
}

TEST(TerrainMeshCover, CoarseningHandlesTilesWithoutTheirSiblings) {
    // The lone far tile becomes its parent, then its grandparent, without the count changing;
    // then the two near siblings merge, and the result fits.
    const std::set<UnwrappedTileID> original{tile(3, 0, 0), tile(3, 1, 0), tile(3, 7, 7)};
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 2, 1, northWestCorner);
    EXPECT_EQ((std::set<UnwrappedTileID>{tile(2, 0, 0), tile(1, 1, 1)}), coarse);
    EXPECT_TRUE(coversAll(coarse, original));
}

TEST(TerrainMeshCover, CoarseningKeepsTheTileUnderTheCameraFineEnoughForTheDEM) {
    // The 64 z4 tiles of z1 tile (0,0), from a camera over z4 tile (0,0), down to a cap of 4 no
    // coarser than a z2 DEM. Everything merged to the DEM's zoom: four z2 tiles, the one under the
    // camera too, whose mesh then skips every other height of a 256 px DEM. With the tile under the
    // camera held at z3, its z2 parent never merges, and the cover stays over the cap for
    // nearestMeshTiles to trim from the far side.
    std::set<UnwrappedTileID> original;
    for (uint32_t y = 0; y < 8; ++y) {
        for (uint32_t x = 0; x < 8; ++x) {
            original.insert(tile(4, x, y));
        }
    }
    constexpr std::array<double, 2> overTheFirstTile{{0.01, 0.01}};
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 4, 2, overTheFirstTile, 3);
    EXPECT_TRUE(coversAll(coarse, original));
    const std::set<UnwrappedTileID> expected{
        tile(3, 0, 0), tile(3, 1, 0), tile(3, 0, 1), tile(3, 1, 1), tile(2, 1, 0), tile(2, 0, 1), tile(2, 1, 1)};
    EXPECT_EQ(expected, coarse);
}

TEST(TerrainMeshCover, TheMeshHasAVertexForEveryDEMPixelOneOrTwoLevelsPastTheDEM) {
    // 128 cells to a mesh tile: one level past a 256 px DEM, two past a 512 px one, none for 128 px
    EXPECT_EQ(14, RenderTerrain::meshZoomForEveryDEMPixel(13, 256, 22));
    EXPECT_EQ(15, RenderTerrain::meshZoomForEveryDEMPixel(13, 512, 22));
    EXPECT_EQ(13, RenderTerrain::meshZoomForEveryDEMPixel(13, 128, 22));
    // Never past the deepest mesh the load mode allows
    EXPECT_EQ(14, RenderTerrain::meshZoomForEveryDEMPixel(13, 512, 14));
}

TEST(TerrainMeshCover, CoarseningKeepsTheNearGroundWithinTwoLevelsWhileFarTilesCannotMerge) {
    // A level-of-detail cover seen from the north-west corner: z5 at the corner, then rings of z4
    // and z3, and beyond them tiles at the minimum zoom (z2) and under it (z1), which cannot
    // merge. Down to 8 tiles, merging on would take the corner to z2, three levels under the z5 it
    // was given, to keep the far tiles. It stops at z3, two levels, and leaves the rest over the
    // cap for nearestMeshTiles to drop: the farthest, the z1 tiles.
    std::set<UnwrappedTileID> original{tile(5, 0, 0), tile(5, 1, 0), tile(5, 0, 1), tile(5, 1, 1)};
    for (const uint8_t z : {4, 3, 2, 1}) {
        original.insert({tile(z, 1, 0), tile(z, 0, 1), tile(z, 1, 1)});
    }
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 8, 2, northWestCorner);
    EXPECT_TRUE(coversAll(coarse, original));
    EXPECT_TRUE(coarse.contains(tile(3, 0, 0))) << "the corner merges two levels, to z3";
    EXPECT_FALSE(coarse.contains(tile(2, 0, 0))) << "and no further";
    EXPECT_EQ(10u, coarse.size());
    const auto capped = RenderTerrain::nearestMeshTiles(coarse, 8, northWestCorner);
    EXPECT_TRUE(capped.contains(tile(3, 0, 0)));
    EXPECT_FALSE(capped.contains(tile(1, 1, 1))) << "the cap drops the far tiles instead";
}

TEST(TerrainMeshCover, CoarseningWithoutTilesThatCannotMergeHasNoLevelLimit) {
    // The same cover without the tiles at and under the minimum zoom: nothing is left to drop
    // that would spare the near ground, so the corner merges as far as the cap needs (z2).
    std::set<UnwrappedTileID> original{tile(5, 0, 0), tile(5, 1, 0), tile(5, 0, 1), tile(5, 1, 1)};
    for (const uint8_t z : {4, 3}) {
        original.insert({tile(z, 1, 0), tile(z, 0, 1), tile(z, 1, 1)});
    }
    const auto coarse = RenderTerrain::coarsenFarMeshTiles(original, 1, 2, northWestCorner);
    EXPECT_EQ((std::set<UnwrappedTileID>{tile(2, 0, 0)}), coarse);
}

namespace {
// Where the DEM mapping puts a tile-local position, in the DEM tile's normalized coordinates.
std::array<float, 2> inDEM(const std::array<float, 3>& mapping, float x, float y) {
    return {{x * mapping[0] + mapping[1], y * mapping[0] + mapping[2]}};
}
} // namespace

TEST(TerrainMeshCover, ATileMapsOntoItsOwnDEMWhole) {
    const CanonicalTileID tile(12, 2200, 1400);
    const auto mapping = RenderTerrain::demTileMapping(tile, tile);
    EXPECT_EQ((std::array<float, 2>{{0.0f, 0.0f}}), inDEM(mapping, 0, 0));
    EXPECT_EQ((std::array<float, 2>{{1.0f, 1.0f}}), inDEM(mapping, util::EXTENT, util::EXTENT));
}

TEST(TerrainMeshCover, TilesPastTheDEMMapOntoTheirSubSquareOfTheAncestor) {
    // A mesh three levels past a z12 DEM: every descendant one to three levels down maps exactly
    // onto its own sub-square of the z12 tile, so neighbours meet without gaps or overlap.
    const CanonicalTileID dem(12, 2200, 1400);
    for (uint8_t depth = 1; depth <= 3; ++depth) {
        const uint32_t n = 1u << depth;
        for (uint32_t cy = 0; cy < n; ++cy) {
            for (uint32_t cx = 0; cx < n; ++cx) {
                const CanonicalTileID tile(12 + depth, (dem.x << depth) + cx, (dem.y << depth) + cy);
                const auto mapping = RenderTerrain::demTileMapping(tile, dem);
                const float side = 1.0f / static_cast<float>(n);
                EXPECT_EQ((std::array<float, 2>{{cx * side, cy * side}}), inDEM(mapping, 0, 0))
                    << "depth " << int(depth) << ", child " << cx << "," << cy;
                EXPECT_EQ((std::array<float, 2>{{(cx + 1) * side, (cy + 1) * side}}),
                          inDEM(mapping, util::EXTENT, util::EXTENT))
                    << "depth " << int(depth) << ", child " << cx << "," << cy;
            }
        }
    }
}

namespace {

// Elevation a flat plateau `meters` up, for a cover that is tested against terrain.
struct Plateau final : util::TileElevationProvider {
    explicit Plateau(double meters_)
        : meters(meters_) {}
    std::optional<Range<double>> getTileElevationRange(const CanonicalTileID&) const override {
        return Range<double>{meters, meters};
    }
    double meters;
};

// The zoom of the cover tile whose centre lies nearest `origin` (normalized web-mercator).
int zoomOfTileNearest(const std::vector<OverscaledTileID>& cover, const std::array<double, 2>& origin) {
    int zoom = -1;
    double nearest = std::numeric_limits<double>::max();
    for (const auto& id : cover) {
        const double scale = std::exp2(id.canonical.z);
        const double distance = std::hypot((id.canonical.x + 0.5) / scale - origin[0],
                                           (id.canonical.y + 0.5) / scale - origin[1]);
        if (distance < nearest) {
            nearest = distance;
            zoom = id.canonical.z;
        }
    }
    return zoom;
}

} // namespace

TEST(TerrainMeshCover, TheTilesUnderATiltedCameraKeepTheFinestZoom) {
    // A phone-sized view over a plateau 2800 m up, tilted to 80 degrees. The ground at the bottom of
    // the screen is the biggest on it, and the level of detail has to keep it at the zoom asked for.
    // Measured from where the centre ray meets sea level, tens of tiles past the plateau, it left the
    // tile nearest the camera four levels coarser (z12 at z16 asked for), which the mesh then draped
    // from 16 times fewer texels.
    Transform transform;
    transform.resize({402, 874});
    transform.setMaxPitch(85.0);
    transform.jumpTo(
        CameraOptions().withCenter(LatLng{38.684, -120.091}).withZoom(15.0).withPitch(80.0).withCenterAltitude(2800.0));
    const Plateau plateau(2800.0);
    const std::array<double, 2> underTheCamera = RenderTerrain::meshTileCapOrigin(transform.getState());

    util::TileCoverParameters parameters{.transformState = transform.getState(), .elevationProvider = &plateau};
    parameters.tileLodOrigin = underTheCamera;
    const auto cover = util::tileCover(parameters, 16, Range<uint8_t>{0, 16}, uint8_t(16));
    EXPECT_EQ(16, zoomOfTileNearest(cover, underTheCamera));
}

TEST(TerrainMeshCover, DilationSkipsNeighboursOverTilesTheCoverHas) {
    // A z2 tile with a z3 tile beside it, to its east: the z2 tile's east neighbour is the z2 tile
    // over the z3 one, and the z3 tile's west neighbours are inside the z2 tile. None of them is
    // new ground; each would be a second surface over ground that has one.
    const UnwrappedTileID coarse(0, CanonicalTileID(2, 1, 1));
    const UnwrappedTileID fine(0, CanonicalTileID(3, 4, 2));
    const std::set<UnwrappedTileID> dilated = RenderTerrain::dilateCover({coarse, fine});

    for (const auto& a : dilated) {
        for (const auto& b : dilated) {
            EXPECT_FALSE(a != b && (a.isChildOf(b) || b.isChildOf(a)))
                << "z" << int(a.canonical.z) << "/" << a.canonical.x << "/" << a.canonical.y << " and z"
                << int(b.canonical.z) << "/" << b.canonical.x << "/" << b.canonical.y << " overlap";
        }
    }
    // The ground the cover leaves out is still taken: the z2 tile to the north of the coarse one.
    EXPECT_TRUE(dilated.contains(UnwrappedTileID(0, CanonicalTileID(2, 1, 0))));
    EXPECT_TRUE(dilated.contains(coarse));
    EXPECT_TRUE(dilated.contains(fine));
}

namespace {
// 85: the dilation as first written, a set and a walk to the root per tile, to hold the fast one to.
std::set<UnwrappedTileID> plainDilation(const std::set<UnwrappedTileID>& cover) {
    std::set<UnwrappedTileID> dilated = cover;
    std::set<UnwrappedTileID> overlapped;
    const auto keep = [&](const UnwrappedTileID& id) {
        for (int z = id.canonical.z; z >= 0; --z) {
            overlapped.emplace(id.wrap, id.canonical.scaledTo(static_cast<uint8_t>(z)));
        }
    };
    for (const auto& id : cover) keep(id);
    for (const auto& id : cover) {
        const int n = 1 << id.canonical.z;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int y = static_cast<int>(id.canonical.y) + dy;
                if ((dx == 0 && dy == 0) || y < 0 || y >= n) continue;
                int x = static_cast<int>(id.canonical.x) + dx;
                int wrap = id.wrap;
                if (x < 0) {
                    x += n;
                    --wrap;
                } else if (x >= n) {
                    x -= n;
                    ++wrap;
                }
                const UnwrappedTileID neighbour(static_cast<int16_t>(wrap),
                                                CanonicalTileID(id.canonical.z, uint32_t(x), uint32_t(y)));
                bool covered = overlapped.contains(neighbour);
                for (int z = neighbour.canonical.z - 1; z >= 0 && !covered; --z) {
                    covered = dilated.contains(
                        UnwrappedTileID(neighbour.wrap, neighbour.canonical.scaledTo(static_cast<uint8_t>(z))));
                }
                if (covered) continue;
                dilated.insert(neighbour);
                keep(neighbour);
            }
        }
    }
    return dilated;
}

// Finer the nearer `focus`, with a tile left out here and there: a cover of mixed zooms with holes.
void mixedCover(const CanonicalTileID& tile,
                const std::array<double, 2>& focus,
                int deepest,
                std::mt19937& random,
                std::set<UnwrappedTileID>& out) {
    const double side = 1.0 / (1 << tile.z);
    const double gap = std::max(0.0,
                                std::hypot((tile.x + 0.5) * side - focus[0], (tile.y + 0.5) * side - focus[1]) - side);
    const int wanted = std::max(2, static_cast<int>(deepest - std::log2(1 + gap * 64)));
    if (tile.z >= wanted) {
        if (random() % 7 != 0) out.emplace(0, tile);
        return;
    }
    for (uint32_t i = 0; i < 4; ++i) {
        mixedCover(CanonicalTileID(tile.z + 1, tile.x * 2 + i % 2, tile.y * 2 + i / 2), focus, deepest, random, out);
    }
}
} // namespace

TEST(TerrainMeshCover, DilationAddsWhatThePlainDilationAdds) {
    // 85: the hashed dilation must keep the ground the plain one kept, on covers of every shape.
    std::mt19937 random(85);
    std::uniform_real_distribution<double> anywhere(0, 1);
    for (int round = 0; round < 60; ++round) {
        std::set<UnwrappedTileID> cover;
        mixedCover(CanonicalTileID(0, 0, 0), {{anywhere(random), anywhere(random)}}, 6 + round % 6, random, cover);
        ASSERT_EQ(plainDilation(cover), RenderTerrain::dilateCover(cover)) << "round " << round;
    }
}

TEST(TerrainMeshCover, DilatingAWideCoverIsFast) {
    // 85, 124: an app spent 0.4 s of one frame on the main thread dilating a wide cover.
    std::mt19937 random(85);
    std::set<UnwrappedTileID> cover;
    mixedCover(CanonicalTileID(0, 0, 0), {{0.53, 0.35}}, 13, random, cover);
    ASSERT_GT(cover.size(), 100000u);
    const auto start = std::chrono::steady_clock::now();
    const auto dilated = RenderTerrain::dilateCover(cover);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_GT(dilated.size(), cover.size());
    EXPECT_LT(elapsed, std::chrono::seconds(2)) << "dilating the cover took too long";
}

TEST(TerrainMeshCover, AStillViewOverSettledDEMKeepsItsCover) {
    // 116, 124: an app hung 7 s on the main thread redoing the same cover each frame.
    Transform transform;
    transform.resize({402, 874});
    transform.setMaxPitch(85.0);
    transform.jumpTo(CameraOptions().withCenter(LatLng{46.5, 7.9}).withZoom(14.0).withPitch(75.0));
    const auto keyOf = [&](uint64_t generation) {
        const util::TileCoverParameters view{.transformState = transform.getState()};
        return RenderTerrain::MeshCoverKey::of(view, 0.0, nullptr, generation, 1.5, std::nullopt, 512, {0, 15});
    };
    const auto still = keyOf(7);
    EXPECT_EQ(still, keyOf(7));
    EXPECT_NE(still, keyOf(8)) << "DEM that arrives changes the cover";
    transform.jumpTo(CameraOptions().withBearing(10.0));
    EXPECT_NE(still, keyOf(7)) << "a turned camera sees other ground";
    transform.jumpTo(CameraOptions().withBearing(0.0).withZoom(14.5));
    EXPECT_NE(still, keyOf(7));
}

namespace {
// 116: every tile as tall as the mountains around it, as the DEM's fallback range reports it.
struct Mountains final : util::TileElevationProvider {
    std::optional<Range<double>> getTileElevationRange(const CanonicalTileID&) const override {
        return Range<double>{600.0, 4000.0};
    }
};

std::vector<OverscaledTileID> tippedCover(double pitch, double zoom, size_t limit) {
    Transform transform;
    transform.resize({402, 874});
    transform.setMaxPitch(85.0);
    transform.jumpTo(
        CameraOptions().withCenter(LatLng{46.5, 7.9}).withZoom(zoom).withPitch(pitch).withCenterAltitude(3500.0));
    static const Mountains mountains;
    util::TileCoverParameters view{.transformState = transform.getState(), .elevationProvider = &mountains};
    view.tileLodMode = TileLodMode::Adaptive;
    view.tileLodOrigin = RenderTerrain::meshTileCapOrigin(transform.getState());
    view.tileLimit = limit;
    view.tileLimitOrigin = *view.tileLodOrigin;
    view.coarserPastTheLimit = true;
    const auto z = static_cast<uint8_t>(util::coveringZoomLevel(zoom, style::SourceType::RasterDEM, 512));
    return util::tileCover(view, z, Range<uint8_t>{0, 22}, z);
}

bool within(const OverscaledTileID& tile, const OverscaledTileID& outer) {
    return tile.wrap == outer.wrap && tile.canonical.z >= outer.canonical.z &&
           tile.canonical.scaledTo(outer.canonical.z) == outer.canonical;
}
} // namespace

TEST(TerrainMeshCover, ATippedViewOverMountainsWalksNoFurtherThanItsLimit) {
    // 116, 124: an app hung 7 s on the main thread walking tens of thousands of tiles to
    // the horizon that the mesh-tile cap then merged back into a few dozen.
    const auto whole = tippedCover(85.0, 17.0, 0);
    ASSERT_GT(whole.size(), 10000u);
    const auto start = std::chrono::steady_clock::now();
    const auto limited = tippedCover(85.0, 17.0, 1024);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LT(limited.size(), 2048u);
    EXPECT_LT(elapsed, std::chrono::milliseconds(50));
    for (const auto& a : limited) {
        for (const auto& b : limited) {
            ASSERT_FALSE(a != b && within(a, b)) << "the coarser ground overlaps a tile already taken";
        }
    }
    for (const auto& tile : whole) {
        ASSERT_TRUE(std::any_of(limited.begin(), limited.end(), [&](const auto& outer) { return within(tile, outer); }))
            << "the limit left out ground the whole cover has";
    }
}

TEST(TerrainMeshCover, AViewWithinTheWalksLimitKeepsItsWholeCover) {
    // 116: a cover under the limit is the cover it always was.
    auto whole = tippedCover(60.0, 15.0, 0);
    auto limited = tippedCover(60.0, 15.0, 1024);
    std::sort(whole.begin(), whole.end());
    std::sort(limited.begin(), limited.end());
    EXPECT_EQ(whole, limited);
}

namespace {
// Look Around's view: the eye 1.7 m over the ground, the centre it turns round 200 m ahead.
util::TileCoverParameters lookingAround(Transform& transform, size_t limit) {
    transform.resize({402, 874});
    transform.setMaxPitch(135.0);
    const double pitch = 85.0;
    transform.jumpTo(CameraOptions()
                         .withCenter(LatLng{46.5, 7.9})
                         .withZoom(19.6)
                         .withPitch(pitch)
                         .withCenterAltitude(1500.0 + 1.7 - 200.0 * std::cos(util::deg2rad(pitch))));
    static const Mountains mountains;
    util::TileCoverParameters view{.transformState = transform.getState(), .elevationProvider = &mountains};
    view.tileLodMode = TileLodMode::Adaptive;
    view.tileLodOrigin = RenderTerrain::meshTileCapOrigin(transform.getState());
    view.tileLimit = limit;
    view.tileLimitOrigin = *view.tileLodOrigin;
    view.coarserPastTheLimit = true;
    return view;
}
} // namespace

TEST(TerrainMeshCover, LookingAroundWalksNoFurtherThanItsLimit) {
    // 116: Look Around in build 1123 hung on every frame; its mesh cover walked 900 000 tiles.
    Transform transform;
    const auto view = lookingAround(transform, 1024);
    const auto start = std::chrono::steady_clock::now();
    const auto cover = util::tileCover(view, 20, Range<uint8_t>{0, 22}, uint8_t(20));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(50));
    EXPECT_GT(cover.size(), 1024u);
    EXPECT_LT(cover.size(), 2048u);
}

TEST(TerrainMeshCover, ASourcePastItsLimitGetsNothingShallowerThanItsMinzoom) {
    // 116: a source walks to its limit too, and cannot load a tile above its minzoom.
    Transform transform;
    auto view = lookingAround(transform, 4096);
    view.nearDetail = util::nearDetailLevels();
    const auto cover = util::tileCover(view, 14, Range<uint8_t>{13, 14}, uint8_t(19));
    EXPECT_GT(cover.size(), 4096u);
    EXPECT_LT(cover.size(), 8192u);
    for (const auto& id : cover) ASSERT_GE(id.canonical.z, 13);
}

namespace {
// z14 tiles around the one the eye stands in, on the equator: a tile is 2446 m across.
UnwrappedTileID z14(int32_t dx, int32_t dy) {
    return UnwrappedTileID(0, CanonicalTileID(14, static_cast<uint32_t>(8192 + dx), static_cast<uint32_t>(8192 + dy)));
}

constexpr std::array<double, 2> standingAt{{(8192.5) / 16384.0, (8192.5) / 16384.0}};
const double metresPerUnit = util::M2PI * util::EARTH_RADIUS_M;

std::set<UnwrappedTileID> hidden(const std::set<UnwrappedTileID>& cover,
                                 double eyeAltitude,
                                 const std::map<UnwrappedTileID, Range<double>>& heights) {
    return RenderTerrain::hiddenBehindNearer(
        cover, standingAt, eyeAltitude, metresPerUnit, [&](const CanonicalTileID& id) -> std::optional<Range<double>> {
            const auto found = heights.find(UnwrappedTileID(0, id));
            return found == heights.end() ? std::nullopt : std::optional<Range<double>>(found->second);
        });
}
} // namespace

namespace {
// The z16 quarters of a z14 tile: its north row at `ridge`, the rest at `valley`.
std::map<UnwrappedTileID, Range<double>> ridgeAlongTheNorth(const UnwrappedTileID& tile,
                                                            Range<double> ridge,
                                                            Range<double> valley) {
    std::map<UnwrappedTileID, Range<double>> cells;
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const CanonicalTileID cell(16, (tile.canonical.x << 2) + x, (tile.canonical.y << 2) + y);
            cells.emplace(UnwrappedTileID(0, cell), y == 0 ? ridge : valley);
        }
    }
    return cells;
}
} // namespace

// 136 standing in a valley, the ground behind the ridge in front needs no mesh or drape
TEST(TerrainMeshCover, ARidgeHidesTheLowerGroundBehindIt) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -3)};
    const auto out = hidden(cover, 1600, {{z14(0, -1), {2000, 2200}}, {z14(0, -3), {1000, 1500}}});
    EXPECT_EQ(out, std::set<UnwrappedTileID>{z14(0, -3)});
}

// 267 due south a tile's corners straddle the compass's +-180 degrees, where its arc wraps
TEST(TerrainMeshCover, ARidgeDueSouthHidesTheLowerGroundBehindIt) {
    const std::set<UnwrappedTileID> cover{z14(0, 1), z14(0, 3)};
    const auto out = hidden(cover, 1600, {{z14(0, 1), {2000, 2200}}, {z14(0, 3), {1000, 1500}}});
    EXPECT_EQ(out, std::set<UnwrappedTileID>{z14(0, 3)});
    EXPECT_TRUE(hidden(cover, 1600, {{z14(0, 1), {2000, 2200}}, {z14(0, 3), {1000, 3200}}}).empty());
}

// 267 the quarters around the eye's own quarter, sharing corners, hide the ground on every side
TEST(TerrainMeshCover, HighGroundAroundTheEyeHidesTheLowerGroundOnEverySide) {
    const std::set<UnwrappedTileID> cover{z14(0, 0), z14(0, -2), z14(0, 2), z14(2, 0), z14(-2, 0)};
    std::map<UnwrappedTileID, Range<double>> heights{{z14(0, 0), {2000, 2200}}};
    for (const auto& id : cover) heights.emplace(id, Range<double>{1000, 1500});
    EXPECT_EQ(hidden(cover, 1600, heights), (std::set<UnwrappedTileID>{z14(0, -2), z14(0, 2), z14(2, 0), z14(-2, 0)}));
}

// 136 the ridge's nearest quarters, 1.2 km off, stand over a 2600 m peak 6 km beyond
TEST(TerrainMeshCover, APeakTallerThanTheRidgeShowsOverIt) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -3)};
    EXPECT_TRUE(hidden(cover, 1600, {{z14(0, -1), {2000, 2200}}, {z14(0, -3), {1000, 3200}}}).empty());
}

// 136 a ridge hides only what lies wholly beyond its farthest point
TEST(TerrainMeshCover, GroundNoFartherThanTheRidgeShows) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -2)};
    auto heights = ridgeAlongTheNorth(z14(0, -1), {2000, 2200}, {1000, 1100});
    heights.emplace(z14(0, -1), Range<double>{1000, 2200});
    heights.emplace(z14(0, -2), Range<double>{1000, 1100});
    EXPECT_TRUE(hidden(cover, 1600, heights).empty());
}

// 136 the nearby guess for ground not loaded may stand higher than it does
TEST(TerrainMeshCover, GroundWithoutHeightsIsNeverHiddenAndHidesNothing) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -3), z14(0, -5)};
    const auto out = hidden(cover, 1600, {{z14(0, -1), {2000, 2200}}, {z14(0, -5), {1000, 1500}}});
    EXPECT_EQ(out, std::set<UnwrappedTileID>{z14(0, -5)});
    EXPECT_TRUE(hidden(cover, 1600, {{z14(0, -3), {1000, 1500}}}).empty());
}

// 136
TEST(TerrainMeshCover, SeenFromAboveNothingIsHidden) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -3)};
    EXPECT_TRUE(hidden(cover, 12000, {{z14(0, -1), {2000, 2200}}, {z14(0, -3), {1000, 1500}}}).empty());
}

// 136 a ridge to the east hides nothing to the north
TEST(TerrainMeshCover, ARidgeHidesOnlyTheWayItLies) {
    const std::set<UnwrappedTileID> cover{z14(1, 0), z14(0, -3)};
    EXPECT_TRUE(hidden(cover, 1600, {{z14(1, 0), {2000, 2200}}, {z14(0, -3), {1000, 1500}}}).empty());
}

// 136 a tile spanning a valley and a ridge hides by its ridge, not by its valley floor
TEST(TerrainMeshCover, ARidgeAcrossATilesFarSideHidesTheGroundBehindIt) {
    const std::set<UnwrappedTileID> cover{z14(0, -1), z14(0, -3)};
    auto heights = ridgeAlongTheNorth(z14(0, -1), {2000, 2200}, {1000, 1100});
    heights.emplace(z14(0, -1), Range<double>{1000, 2200});
    heights.emplace(z14(0, -3), Range<double>{1000, 1500});
    EXPECT_EQ(hidden(cover, 1600, heights), std::set<UnwrappedTileID>{z14(0, -3)});

    heights = ridgeAlongTheNorth(z14(0, -1), {1000, 1100}, {1000, 1100});
    heights.emplace(z14(0, -1), Range<double>{1000, 2200});
    heights.emplace(z14(0, -3), Range<double>{1000, 1500});
    EXPECT_TRUE(hidden(cover, 1600, heights).empty());
}

// 136 the ridge just past the camera, in the tile it stands in, hides the ground behind it
TEST(TerrainMeshCover, TheGroundTheEyeStandsOnHidesToo) {
    const std::set<UnwrappedTileID> cover{z14(0, 0), z14(0, -2)};
    auto heights = ridgeAlongTheNorth(z14(0, 0), {2000, 2200}, {1500, 1550});
    heights.emplace(z14(0, 0), Range<double>{1500, 2200});
    heights.emplace(z14(0, -2), Range<double>{1000, 1500});
    EXPECT_EQ(hidden(cover, 1600, heights), std::set<UnwrappedTileID>{z14(0, -2)});
}

// 144 bug: zoomed in close, the walk's hundreds of fine tiles round the camera filled the
// merge's first cut, so the coarse tiles of the far slopes were dropped before they could
// merge: behind the ridge the map stayed paper.
TEST(TerrainMeshCover, FineGroundNearbyLeavesRoomForTheFarSlopes) {
    std::vector<OverscaledTileID> tiles;
    // 360 fine tiles round the camera, within the close-up walk's 384...
    for (uint32_t x = 0; x < 24; x++) {
        for (uint32_t y = 0; y < 15; y++) {
            tiles.emplace_back(12, 0, CanonicalTileID(12, x, y));
        }
    }
    // ...and the far slopes it went coarser for, past the walk's limit.
    const OverscaledTileID far{8, 0, CanonicalTileID(8, 4, 0)};
    tiles.push_back(far);
    const std::array<double, 2> origin{{0.5 / 4096, 0.5 / 4096}};
    util::mergeFarthestTiles(tiles, 24, origin, 0);
    EXPECT_LE(tiles.size(), 24u);
    const bool farCovered = std::any_of(
        tiles.begin(), tiles.end(), [&](const OverscaledTileID& id) { return id == far || far.isChildOf(id); });
    EXPECT_TRUE(farCovered) << "the far slopes were dropped";
    const OverscaledTileID atOrigin{12, 0, CanonicalTileID(12, 0, 0)};
    EXPECT_NE(std::find(tiles.begin(), tiles.end(), atOrigin), tiles.end()) << "the ground underfoot coarsened";
}

namespace {
class TerrainMeshBuffers : public ::testing::Test {
protected:
    std::unique_ptr<gfx::HeadlessBackend> backend = gfx::HeadlessBackend::Create({64, 64});
    gfx::BackendScope scope{*backend->getRendererBackend()};
    gfx::Context& context = backend->getRendererBackend()->getContext();
    RenderTerrain terrain{makeMutable<style::Terrain::Impl>("dem", 1.0f)};
};

struct TestTerrainIndexBuffer : gfx::IndexBufferBase {};
} // namespace

// 199 3CA1 each pass's tiles share one topology; the depth pass's is the coarser grid
TEST_F(TerrainMeshBuffers, EachPassesTilesShareOneTopology) {
    const auto& mesh = terrain.getMesh(context);
    ASSERT_TRUE(mesh.indices);
    EXPECT_TRUE(mesh.indices->isReleased());
    EXPECT_EQ(mesh.indices->elements(), mesh.indexCount);
    EXPECT_EQ(mesh.indices->bytes(), mesh.indexCount * sizeof(uint16_t));
    EXPECT_EQ(mesh.indexCount, 6u * (128u * 128u + 4u * 128u));
    for (const auto index : mesh.indices->vector()) {
        EXPECT_LT(index, mesh.vertexCount);
    }
    const auto& depth = terrain.getDepthMesh(context);
    EXPECT_EQ(depth.indexCount, 6u * (32u * 32u + 4u * 32u));
    EXPECT_NE(depth.indices, mesh.indices);
    for (int tile = 0; tile < 64; ++tile) {
        EXPECT_EQ(mesh.indices, terrain.getMesh(context).indices);
        EXPECT_EQ(depth.indices, terrain.getDepthMesh(context).indices);
    }
}

// 199 3CA1 later depth tiles reuse the depth mesh's one upload once its CPU copy is freed
TEST_F(TerrainMeshBuffers, LaterTilesReuseTheUploadAfterTheCpuCopyIsFreed) {
    const auto indexes = terrain.getDepthMesh(context).indices;
    const auto count = indexes->elements();
    // Simulate the backend's first upload, which stores the GPU resource on the vector.
    auto buffer = std::make_unique<TestTerrainIndexBuffer>();
    const auto* uploaded = buffer.get();
    indexes->setBuffer(std::move(buffer));
    indexes->setDirty(false);
    EXPECT_TRUE(indexes->vector().empty());
    EXPECT_EQ(indexes->elements(), count);
    EXPECT_FALSE(indexes->empty());
    const auto& depth = terrain.getDepthMesh(context);
    EXPECT_EQ(depth.indices->getBuffer(), uploaded);
    EXPECT_FALSE(depth.indices->getDirty());
    EXPECT_EQ(depth.indexCount, count);
}

// 199 3CA1 the depth pass's tile is a sixteenth of the surface's grid, skirts included
TEST(TerrainMeshBuild, TheDepthGridIsASixteenthOfTheSurface) {
    const auto surface = RenderTerrain::buildMesh(128, TerrainSkirtLength::Auto);
    const auto depth = RenderTerrain::buildMesh(RenderTerrain::DEPTH_MESH_SIZE, TerrainSkirtLength::Auto);
    EXPECT_EQ(surface.vertexCount, 129u * 129u + 6u * 129u);
    EXPECT_EQ(depth.vertexCount, 33u * 33u + 6u * 33u);
    EXPECT_LT(depth.vertexCount * 13, surface.vertexCount);
    EXPECT_EQ(depth.indexCount, 6u * (32u * 32u + 4u * 32u));
}

// 199 3CA1 without skirts both grids are bare, and every corner of a tile is still on the grid
TEST(TerrainMeshBuild, WithoutSkirtsTheGridIsBareAndReachesTheTileEdges) {
    const auto bare = RenderTerrain::buildMesh(32, TerrainSkirtLength::None);
    EXPECT_EQ(bare.vertexCount, 33u * 33u);
    EXPECT_EQ(bare.indexCount, 6u * 32u * 32u);
    const auto& v = bare.vertices;
    EXPECT_EQ(v[0], 0);
    EXPECT_EQ(v[1], 0);
    const size_t last = (bare.vertexCount - 1) * 4;
    EXPECT_EQ(v[last], util::EXTENT);
    EXPECT_EQ(v[last + 1], util::EXTENT);
}

// The cap is for the far tiles a steep pitch or a wide field of view pulls in. A view with one
// zoom whose top edge is on the ground has none, and may hold twice the cap.
TEST(TerrainMeshCover, AViewOfOneZoomThatEndsOnTheGroundMayHoldTwiceTheCap) {
    const double fov = util::deg2rad(36.87);
    EXPECT_EQ(96u, RenderTerrain::meshTileCap(48, util::deg2rad(60.0), fov, true));
    EXPECT_EQ(96u, RenderTerrain::meshTileCap(48, 0.0, fov, true));
    // Past the pitch threshold the cover varies its zoom
    EXPECT_EQ(48u, RenderTerrain::meshTileCap(48, util::deg2rad(61.0), fov, false));
    // A field of view that reaches the horizon, at or under the pitch threshold
    EXPECT_EQ(48u, RenderTerrain::meshTileCap(48, util::deg2rad(40.0), util::deg2rad(120.0), true));
    EXPECT_EQ(48u, RenderTerrain::meshTileCap(48, util::deg2rad(60.0), util::deg2rad(65.0), true));
    // No cap stays no cap
    EXPECT_EQ(0u, RenderTerrain::meshTileCap(0, util::deg2rad(60.0), fov, true));
}

// 181 Riki Maps TestFlight 1150: merging the farthest tile made a parent that took the fine
// ground nearest the camera with it, nine tiles under the cap, and a pan flipped it each frame
TEST(TerrainMeshCover, AMergeNeverTakesGroundFinerThanItsChildren) {
    const auto at = [](uint8_t z, uint32_t x, uint32_t y) {
        return OverscaledTileID{z, 0, CanonicalTileID(z, x, y)};
    };
    std::vector<OverscaledTileID> tiles{at(2, 1, 0),
                                        at(2, 0, 1),
                                        at(2, 1, 1),
                                        at(3, 1, 0),
                                        at(3, 0, 1),
                                        at(3, 1, 1),
                                        at(4, 0, 0),
                                        at(4, 1, 0),
                                        at(4, 0, 1),
                                        at(4, 1, 1)};
    util::mergeFarthestTiles(tiles, 9, {{-1.0, -1.0}}, 0);
    const std::set<OverscaledTileID> merged(tiles.begin(), tiles.end());
    const std::set<OverscaledTileID> expected{
        at(2, 1, 0), at(2, 0, 1), at(2, 1, 1), at(3, 0, 0), at(3, 1, 0), at(3, 0, 1), at(3, 1, 1)};
    EXPECT_EQ(expected, merged);
}

// 201 3CB1 a tile's grid follows its edge on screen: 128 cells from 128 points, 64 from 64, else 32
TEST(TerrainMeshBuild, AGridFollowsTheTilesSizeOnScreen) {
    EXPECT_EQ(RenderTerrain::meshGridFor(300.0, 0), 128u);
    EXPECT_EQ(RenderTerrain::meshGridFor(100.0, 0), 64u);
    EXPECT_EQ(RenderTerrain::meshGridFor(40.0, 0), 32u);
    EXPECT_EQ(RenderTerrain::meshGridFor(300.0, 32), 128u) << "a tile that grew a lot goes straight to 128";
    EXPECT_EQ(RenderTerrain::meshGridFor(40.0, 128), 32u) << "and one that shrank a lot to 32";
}

// 201 3CB1 a tile moves to another grid only a fifth past the step, so a pan does not flip it
TEST(TerrainMeshBuild, AGridMovesOnlyAFifthPastTheStep) {
    EXPECT_EQ(RenderTerrain::meshGridFor(140.0, 64), 64u);
    EXPECT_EQ(RenderTerrain::meshGridFor(155.0, 64), 128u);
    EXPECT_EQ(RenderTerrain::meshGridFor(120.0, 128), 128u);
    EXPECT_EQ(RenderTerrain::meshGridFor(105.0, 128), 64u);
    EXPECT_EQ(RenderTerrain::meshGridFor(60.0, 64), 64u);
    EXPECT_EQ(RenderTerrain::meshGridFor(52.0, 64), 32u);
    EXPECT_EQ(RenderTerrain::meshGridFor(70.0, 32), 32u);
    EXPECT_EQ(RenderTerrain::meshGridFor(78.0, 32), 64u);
}

// 201 3CB1 each grid is built once and shared by every tile drawing it; 128 is the surface's own
TEST_F(TerrainMeshBuffers, EachGridIsBuiltOnceAndShared) {
    const auto& coarse = terrain.getMesh(context, 64);
    EXPECT_EQ(coarse.vertexCount, 65u * 65u + 6u * 65u);
    EXPECT_EQ(coarse.indices, terrain.getMesh(context, 64).indices);
    EXPECT_NE(coarse.indices, terrain.getMesh(context, 32).indices);
    EXPECT_EQ(terrain.getMesh(context, 128).indices, terrain.getMesh(context).indices);
}

namespace {
// Tiles of each grid in the cover a `pitch`-tipped iPad-sized view at z14 meshes, as the terrain walks it.
std::map<size_t, int> gridsOfATippedView(double pitch, TileLodMode lod) {
    Transform transform;
    transform.resize({1024, 768});
    transform.jumpTo(CameraOptions().withCenter(LatLng{49.17, 20.11}).withZoom(14.0).withPitch(pitch));
    util::TileCoverParameters walk{.transformState = transform.getState()};
    walk.tileLodMode = lod;
    walk.tileLodOrigin = RenderTerrain::meshTileCapOrigin(transform.getState());
    const RenderTerrain terrain{makeMutable<style::Terrain::Impl>("dem", 1.0f)};
    std::map<size_t, int> grids;
    for (const auto& id : util::tileCover(walk, 14, {0, 16}, 14)) {
        ++grids[RenderTerrain::meshGridFor(terrain.screenEdge(id.toUnwrapped(), transform.getState()), 0)];
    }
    return grids;
}
} // namespace

// 201 3CB1 the cover's level of detail keeps every tile of a tipped iPad view over 128 points,
// so at about two points a cell each keeps the full grid and draws as before
TEST(TerrainMeshBuild, ATippedViewsTilesAllKeepTheFullGrid) {
    for (const auto lod : {TileLodMode::Default, TileLodMode::Distance, TileLodMode::Adaptive}) {
        const auto grids = gridsOfATippedView(60.0, lod);
        EXPECT_EQ(grids.size(), 1u) << "lod " << static_cast<int>(lod);
        EXPECT_TRUE(grids.contains(RenderTerrain::meshGridFor(1000.0, 0)));
    }
}

namespace {
// Flatness of the z14 tile holding `at`, an iPad-sized view centred on 49.17, 20.11 looking north.
double flatnessAt(LatLng at, double pitch, double zoom = 14.0) {
    Transform transform;
    transform.resize({1024, 768});
    // the look past level is the app's own setting
    transform.setMaxPitch(120.0);
    transform.jumpTo(CameraOptions().withCenter(LatLng{49.17, 20.11}).withZoom(zoom).withPitch(pitch));
    const auto place = Projection::project(at, 14);
    const UnwrappedTileID id{14, static_cast<int64_t>(place.x), static_cast<int64_t>(place.y)};
    const RenderTerrain terrain{makeMutable<style::Terrain::Impl>("dem", 1.0f)};
    return terrain.screenFlatness(id, transform.getState());
}
const LatLng underCentre{49.17, 20.11};
const LatLng ahead{49.23, 20.11};
const LatLng farBehind{48.60, 20.11};
} // namespace

// 306 FTR-013C a map seen from above is as flat as it was, at the screen's edge too
TEST(TerrainMeshBuild, SeenFromAboveEveryTileKeepsItsShape) {
    EXPECT_NEAR(flatnessAt(underCentre, 0.0), 1.0, 0.01);
    EXPECT_NEAR(flatnessAt({49.17, 20.145}, 0.0), 1.0, 0.01) << "cut by the screen's edge";
    EXPECT_GE(drapeEdgeShare(flatnessAt(underCentre, 60.0)), 1.0) << "60 degrees keeps its sharpness";
}

// 306 FTR-013C the lower the look, the flatter the ground; at the horizon it is all but a line
TEST(TerrainMeshBuild, TheHorizonShowsTheGroundEdgeOn) {
    EXPECT_LT(flatnessAt(ahead, 75.0), flatnessAt(ahead, 60.0));
    EXPECT_LT(flatnessAt(ahead, 90.0), flatnessAt(ahead, 75.0));
    EXPECT_DOUBLE_EQ(drapeEdgeShare(flatnessAt(ahead, 90.0)), 0.5);
}

// 306 FTR-013C a tile under the camera reaches behind it, and one wholly behind says nothing
TEST(TerrainMeshBuild, ATileBehindTheCameraHasAFlatness) {
    for (const double pitch : {75.0, 90.0, 120.0}) {
        for (const auto& at : {underCentre, LatLng{49.15, 20.11}, farBehind}) {
            const double flatness = flatnessAt(at, pitch, 15.5);
            EXPECT_TRUE(std::isfinite(flatness)) << pitch;
            EXPECT_GE(flatness, 0.0) << pitch;
            EXPECT_LE(flatness, 1.0) << pitch;
        }
    }
    EXPECT_DOUBLE_EQ(flatnessAt(farBehind, 90.0), 1.0);
}

// 201 3CB1 tiles on different grids count their own grid's vertices, not the full grid's
TEST_F(TerrainMeshBuffers, TilesCountTheirOwnGridsVertices) {
    const auto full = static_cast<int64_t>(terrain.getMesh(context).vertexCount);
    const auto coarse = static_cast<int64_t>(terrain.getMesh(context, 64).vertexCount);
    EXPECT_EQ(terrain.verticesOfGrids({128, 64, 64}), full + 2 * coarse);
    EXPECT_LT(terrain.verticesOfGrids({64}), full) << "a coarser tile counted as a full one";
}
