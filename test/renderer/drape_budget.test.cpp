#include <mln/renderer/drape_budget.hpp>

#include <gtest/gtest.h>

#include <limits>

using namespace mln;

// 158 with nothing set, every mode keeps the budget it had
TEST(DrapeBudget, UnsetKeepsTheModesOwn) {
    for (const auto mode : {TerrainLoadMode::Quality,
                            TerrainLoadMode::Balanced,
                            TerrainLoadMode::Performance,
                            TerrainLoadMode::CloseUp}) {
        EXPECT_EQ(drapeTexelBudget(mode, nullptr), terrainLoadBudget(mode).drapeTexels);
    }
}

// 158 a run can ask for a smaller budget, in millions of texels
TEST(DrapeBudget, MillionsStandInForTheMode) {
    EXPECT_EQ(drapeTexelBudget(TerrainLoadMode::Balanced, "32"), std::size_t{32} << 20);
    EXPECT_EQ(drapeTexelBudget(TerrainLoadMode::Quality, "24"), std::size_t{24} << 20);
}

// 158 a value that is no whole number above zero changes nothing
TEST(DrapeBudget, NonsenseIsIgnored) {
    const auto own = terrainLoadBudget(TerrainLoadMode::Balanced).drapeTexels;
    for (const char* value : {"", "0", "abc", "32MB", "-8"}) {
        EXPECT_EQ(drapeTexelBudget(TerrainLoadMode::Balanced, value), own) << value;
    }
}

// 203 4CA1 a drape is far when its tile is the given levels or more below the nearest; 0 is never
TEST(DrapeBudget, FarDrapesAreLevelsBelowTheNearest) {
    EXPECT_TRUE(isFarDrape(12, 14, 2));
    EXPECT_FALSE(isFarDrape(13, 14, 2));
    EXPECT_FALSE(isFarDrape(14, 14, 2));
    EXPECT_FALSE(isFarDrape(0, 22, 0)) << "0 levels made a drape far";
}

// 203 4CA1 a run can ask for far drapes the map leaves off; a level the map sets wins
TEST(DrapeBudget, ARunCanAskForFarDrapes) {
    EXPECT_EQ(farDrapeLevels(0, "2"), 2);
    EXPECT_EQ(farDrapeLevels(3, "2"), 3);
    for (const char* value : {"", "abc", "2x", "-1", "99"}) {
        EXPECT_EQ(farDrapeLevels(0, value), 0) << value;
    }
    EXPECT_EQ(farDrapeLevels(0, nullptr), 0);
}

// 204 2CB1 kept drapes take what the cover leaves, and an eighth of the budget when it leaves less
TEST(DrapeBudget, KeptDrapesHaveAReserve) {
    EXPECT_EQ(keptDrapeTexels(800, 200), 600u);
    EXPECT_EQ(keptDrapeTexels(800, 750), 100u);
    EXPECT_EQ(keptDrapeTexels(800, 900), 100u) << "a cover over the budget left nothing to keep";
}

// 262 a share keeps that part of the budget; one outside (0, 1) keeps all of it
TEST(DrapeBudget, AShareKeepsThatPart) {
    const std::size_t budget = std::size_t{64} << 20;
    EXPECT_EQ(sharedDrapeTexels(budget, 0.5), std::size_t{32} << 20);
    EXPECT_EQ(sharedDrapeTexels(budget, 0.25), std::size_t{16} << 20);
    for (const double whole :
         {1.0, 0.0, -0.5, 1.5, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        EXPECT_EQ(sharedDrapeTexels(budget, whole), budget) << whole;
    }
}

// 262 the smallest share still leaves one target at the pool's tile size, and never more than all
TEST(DrapeBudget, AShareLeavesOneTarget) {
    EXPECT_EQ(sharedDrapeTexels(std::size_t{64} << 20, 1e-9), leastDrapeTexels);
    EXPECT_EQ(sharedDrapeTexels(std::size_t{512} * 512, 0.5), std::size_t{512} * 512)
        << "a budget under one target was cut further";
    EXPECT_EQ(sharedDrapeTexels(0, 0.5), 0u);
}

// 262 the share cuts the mode's own budget, and a run's forced one
TEST(DrapeBudget, AShareCutsTheModesBudget) {
    for (const auto mode : {TerrainLoadMode::Quality, TerrainLoadMode::Balanced}) {
        EXPECT_EQ(drapeTexelBudget(mode, 0.5), drapeTexelBudget(mode) / 2);
        EXPECT_EQ(drapeTexelBudget(mode, 1.0), drapeTexelBudget(mode));
    }
}

// 306 FTR-013C seen from above, or tipped to where a tile is a quarter as tall as wide, a drape keeps its side
TEST(DrapeBudget, ADrapeSeenFromAboveKeepsItsSide) {
    EXPECT_DOUBLE_EQ(drapeEdgeShare(1.0), 1.0);
    EXPECT_DOUBLE_EQ(drapeEdgeShare(0.5), 1.0) << "60 degrees";
    EXPECT_DOUBLE_EQ(drapeEdgeShare(0.25), 1.0);
    EXPECT_NEAR(drapeEdgeShare(0.1), 0.632, 0.001);
}

// 306 FTR-013C edge-on it is halved and no more, whatever the numbers
TEST(DrapeBudget, ADrapeSeenEdgeOnIsHalved) {
    EXPECT_DOUBLE_EQ(drapeEdgeShare(0.0625), 0.5);
    EXPECT_DOUBLE_EQ(drapeEdgeShare(0.0), 0.5);
    EXPECT_DOUBLE_EQ(drapeEdgeShare(-1.0), 0.5);
}

// 351 the Android emulator builds every tile anew each frame, so a budget lost all past the eighth
TEST(DrapeBudget, NoTileWaitsWhereEveryFrameBuildsThemAnew) {
    EXPECT_EQ(newTileBuildBudget(TerrainLoadMode::Balanced, false), 32);
    EXPECT_EQ(newTileBuildBudget(TerrainLoadMode::Performance, false), 8);
    EXPECT_EQ(newTileBuildBudget(TerrainLoadMode::CloseUp, false), 8);
    const int all = newTileBuildBudget(TerrainLoadMode::Quality, false);
    EXPECT_GT(all, 1 << 20) << "no budget let few tiles through";
    for (const auto mode : {TerrainLoadMode::Quality,
                            TerrainLoadMode::Balanced,
                            TerrainLoadMode::Performance,
                            TerrainLoadMode::CloseUp}) {
        EXPECT_EQ(newTileBuildBudget(mode, true), all);
    }
}
