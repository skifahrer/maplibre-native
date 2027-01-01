#include <mln/test/util.hpp>

#include <mln/renderer/terrain_cache_policy.hpp>

using namespace mln::terrain;

TEST(TerrainCachePolicy, RebindsToABetterTier) {
    EXPECT_TRUE(shouldRebind({0, -1}, {1, 6}));  // placeholder -> ancestor
    EXPECT_TRUE(shouldRebind({1, 12}, {2, 13})); // ancestor -> own DEM
    EXPECT_TRUE(shouldRebind({0, -1}, {2, 12})); // placeholder -> own DEM
}

TEST(TerrainCachePolicy, NeverRebindsToAWorseTier) {
    EXPECT_FALSE(shouldRebind({2, 12}, {1, 11}));
    EXPECT_FALSE(shouldRebind({1, 6}, {0, -1}));
}

TEST(TerrainCachePolicy, RebindsToADeeperAncestor) {
    // The regression: a z13 tile first built on the z6 ancestor stayed flat after z12 loaded.
    EXPECT_TRUE(shouldRebind({1, 6}, {1, 12}));
    EXPECT_TRUE(shouldRebind({1, 11}, {1, 12}));
}

TEST(TerrainCachePolicy, KeepsTheSameOrADeeperAncestor) {
    EXPECT_FALSE(shouldRebind({1, 12}, {1, 12}));
    EXPECT_FALSE(shouldRebind({1, 12}, {1, 6})); // a deeper ancestor was evicted: keep what is bound
    EXPECT_FALSE(shouldRebind({2, 12}, {2, 12}));
    EXPECT_FALSE(shouldRebind({0, -1}, {0, -1}));
}

namespace {
std::vector<DrapeGroupFallback> groups(std::initializer_list<int16_t> deficits) {
    std::vector<DrapeGroupFallback> out;
    int32_t layerIndex = 0;
    for (const auto deficit : deficits) {
        out.push_back({layerIndex++, deficit});
    }
    return out;
}
} // namespace

TEST(TerrainCachePolicy, SameDrapeContentIsNotWorse) {
    EXPECT_FALSE(drapeFallbackStrictlyWorse(groups({0, 1, -1}), groups({0, 1, -1})));
}

TEST(TerrainCachePolicy, LosingContentIsWorse) {
    // A tile briefly dropped out of the render set: keep the bake instead of flashing it empty.
    EXPECT_TRUE(drapeFallbackStrictlyWorse(groups({0, -1, 0}), groups({0, 1, 0})));
}

TEST(TerrainCachePolicy, CoarserFallbackIsWorse) {
    EXPECT_TRUE(drapeFallbackStrictlyWorse(groups({0, 3, 0}), groups({0, 1, 0})));
}

TEST(TerrainCachePolicy, AnyGroupImprovingIsNotWorse) {
    // The regression: hillshade moves from a z6 to its z12 DEM (deficit 7 -> 1) while vector groups
    // fall back a level. Summed over groups the new content scored worse (10 -> 16 in the field
    // log) and the hillshade-less bake was kept for the life of the target.
    EXPECT_FALSE(drapeFallbackStrictlyWorse(groups({1, 3, 3, 3}), groups({7, 0, 0, 0})));
    // A group gaining content at all is an improvement too.
    EXPECT_FALSE(drapeFallbackStrictlyWorse(groups({1, 4}), groups({-1, 0})));
}

TEST(TerrainCachePolicy, DifferentGroupSetsAreNotComparable) {
    EXPECT_FALSE(drapeFallbackStrictlyWorse(groups({-1, -1}), groups({0, 0, 0})));
    auto renumbered = groups({-1, -1});
    renumbered[1].layerIndex = 7;
    EXPECT_FALSE(drapeFallbackStrictlyWorse(renumbered, groups({0, 0})));
}

TEST(TerrainCachePolicy, PlaceholderTexelIsSeaLevel) {
    // An all-zero texel decoded to -10000 m and sank the ground of a tile with no DEM out of view.
    const std::array<float, 4> mapbox{{6553.6f, 25.6f, 0.1f, 10000.0f}};
    const std::array<float, 4> terrarium{{256.0f, 1.0f, 1.0f / 256.0f, 32768.0f}};
    EXPECT_EQ(seaLevelTexel(mapbox), (std::array<uint8_t, 3>{{1, 134, 160}}));
    EXPECT_EQ(seaLevelTexel(terrarium), (std::array<uint8_t, 3>{{128, 0, 0}}));
}

namespace {

std::vector<mln::terrain::DrapeGrowth> drapes(std::initializer_list<std::array<uint32_t, 2>> wantedAndCurrent) {
    std::vector<mln::terrain::DrapeGrowth> list;
    double edge = 1000.0;
    for (const auto& [wanted, current] : wantedAndCurrent) {
        list.push_back({.wanted = wanted, .current = current, .edge = edge});
        edge -= 100.0;
    }
    return list;
}

constexpr std::size_t twoLarge = 2u * 1024 * 1024;

} // namespace

// 84 six new drapes at once stalled a frame for 159 ms; the nearest are drawn, the rest wait small
TEST(TerrainDrapeGrowth, ABurstOfNewDrapesDrawsTheNearestFirst) {
    auto list = drapes({{1024, 0}, {1024, 0}, {1024, 0}, {1024, 0}});
    EXPECT_TRUE(mln::terrain::rationDrapeGrowth(list, twoLarge, 512));
    EXPECT_EQ(1024u, list[0].side);
    EXPECT_FALSE(list[0].heldBack);
    EXPECT_EQ(512u, list[2].side);
    EXPECT_TRUE(list[2].heldBack);
    EXPECT_EQ(512u, list[3].side);
}

// 84 a drape changing size keeps its texture until there is room, never going blank
TEST(TerrainDrapeGrowth, AResizeOverTheBudgetKeepsItsTexture) {
    auto list = drapes({{2048, 1024}, {2048, 1024}});
    EXPECT_TRUE(mln::terrain::rationDrapeGrowth(list, twoLarge, 512));
    EXPECT_EQ(2048u, list[0].side);
    EXPECT_EQ(1024u, list[1].side);
    EXPECT_TRUE(list[1].heldBack);
}

// 84 the nearest always grows, so a budget smaller than one drape still makes progress
TEST(TerrainDrapeGrowth, TheNearestGrowsEvenOverTheBudget) {
    auto list = drapes({{4096, 0}, {1024, 0}});
    mln::terrain::rationDrapeGrowth(list, twoLarge, 512);
    EXPECT_EQ(4096u, list[0].side);
    EXPECT_EQ(512u, list[1].side);
}

// 84 frame after frame the held-back drapes reach the size they want
TEST(TerrainDrapeGrowth, HeldBackDrapesGrowOverTheNextFrames) {
    auto list = drapes({{1024, 0}, {1024, 0}, {1024, 0}, {1024, 0}});
    for (int frame = 0; frame < 4; ++frame) {
        mln::terrain::rationDrapeGrowth(list, twoLarge, 512);
        for (auto& drape : list) {
            drape.current = drape.side;
        }
    }
    for (const auto& drape : list) {
        EXPECT_EQ(1024u, drape.side);
        EXPECT_FALSE(drape.heldBack);
    }
}

// 84 nothing new to draw holds nothing back; Quality's 0 draws everything at once
TEST(TerrainDrapeGrowth, NoBudgetOrNothingNewHoldsNothingBack) {
    auto settled = drapes({{1024, 1024}, {2048, 2048}});
    EXPECT_FALSE(mln::terrain::rationDrapeGrowth(settled, twoLarge, 512));
    auto burst = drapes({{1024, 0}, {1024, 0}, {1024, 0}, {1024, 0}});
    EXPECT_FALSE(mln::terrain::rationDrapeGrowth(burst, 0, 512));
    for (const auto& drape : burst) {
        EXPECT_EQ(1024u, drape.side);
    }
}

namespace {
// A z13 drape target over the Alps, its parent and one of its children
const mln::UnwrappedTileID target{13, 4355, 2896};
const mln::UnwrappedTileID parent{12, 2177, 1448};
const mln::UnwrappedTileID child{14, 8710, 5792};

std::vector<DrapeGroupFallback> fallbackOf(const DrapeGroupCoverage& group) {
    return {group.fallback()};
}
} // namespace

TEST(TerrainCachePolicy, DrapeGroupIgnoresTilesOutsideTheTarget) {
    DrapeGroupCoverage group(target, 0);
    group.addDrawn({13, 4356, 2896}, 1); // a neighbour
    group.addDrawn({14, 8712, 5792}, 1); // a neighbour's child
    group.addEmpty({12, 2178, 1448});    // a neighbour's parent
    EXPECT_EQ(group.contentHash(), 0u);
    EXPECT_EQ(group.fallback().deficit, -1);
}

TEST(TerrainCachePolicy, DrapeGroupFallsBackToItsDeepestAncestor) {
    DrapeGroupCoverage group(target, 3);
    group.addDrawn({11, 1088, 724}, 1);
    group.addDrawn(parent, 1);
    EXPECT_EQ(group.fallback().layerIndex, 3);
    EXPECT_EQ(group.fallback().deficit, 1);
    group.addDrawn(child, 1);
    EXPECT_EQ(group.fallback().deficit, 0);
}

TEST(TerrainCachePolicy, DrapeContentDoesNotDependOnOrder) {
    DrapeGroupCoverage forward(target, 0);
    DrapeGroupCoverage backward(target, 0);
    const auto children = target.children();
    for (std::size_t i = 0; i < children.size(); ++i) {
        forward.addDrawn(children[i], i + 1);
        backward.addDrawn(children[children.size() - 1 - i], children.size() - i);
    }
    EXPECT_EQ(forward.contentHash(), backward.contentHash());
}

TEST(TerrainCachePolicy, NewDataUnderTheSameTilesIsNewContent) {
    // The regression: a GeoJSON source updated with setGeoJson rebuilt its tiles from new buckets
    // under the same tile ids, and the drape kept the old route until the next zoom level.
    DrapeGroupCoverage before(target, 0);
    DrapeGroupCoverage after(target, 0);
    before.addDrawn(target, 1);
    after.addDrawn(target, 2);
    EXPECT_NE(after.contentHash(), before.contentHash());
    EXPECT_FALSE(drapeFallbackStrictlyWorse(fallbackOf(after), fallbackOf(before)));
}

TEST(TerrainCachePolicy, AnEmptiedTileIsNewContentNotLostContent) {
    // The regression: a route cleared from the map stayed drawn on the terrain. The layer has
    // no data on the tile any more, which the drape must show.
    DrapeGroupCoverage drawn(target, 0);
    DrapeGroupCoverage emptied(target, 0);
    drawn.addDrawn(target, 1);
    emptied.addEmpty(target);
    EXPECT_NE(emptied.contentHash(), drawn.contentHash());
    EXPECT_FALSE(drapeFallbackStrictlyWorse(fallbackOf(emptied), fallbackOf(drawn)));

    // And the same as long as it stays empty.
    DrapeGroupCoverage stillEmpty(target, 0);
    stillEmpty.addEmpty(target);
    EXPECT_EQ(stillEmpty.contentHash(), emptied.contentHash());
}

TEST(TerrainCachePolicy, ATileWithoutDrawablesYetKeepsTheBake) {
    // A tile still loading, or with its drawables deferred by the tile build budget, is neither
    // drawn nor empty: the group lost its content, and the drape keeps what it baked.
    DrapeGroupCoverage drawn(target, 0);
    DrapeGroupCoverage pending(target, 0);
    drawn.addDrawn(target, 1);
    EXPECT_TRUE(drapeFallbackStrictlyWorse(fallbackOf(pending), fallbackOf(drawn)));
}

TEST(TerrainCachePolicy, ALayerThatDropsOutOfTheCoverHasNotChangedItsRevision) {
    // A layer's tiles leaving the cover take its revision with them (0): the drape keeps its bake
    // then, instead of re-baking without the layer. Only a layer that covers the target both times
    // with another revision is a new look.
    EXPECT_FALSE(drapeRevisionChanged({0}, {7}));
    EXPECT_FALSE(drapeRevisionChanged({7}, {0}));
    EXPECT_FALSE(drapeRevisionChanged({7, 0, 9}, {7, 0, 9}));
    EXPECT_TRUE(drapeRevisionChanged({8}, {7}));
    EXPECT_TRUE(drapeRevisionChanged({7, 0, 10}, {7, 4, 9}));
}

TEST(TerrainCachePolicy, DifferentGroupSetsHaveChangedTheirRevisions) {
    EXPECT_TRUE(drapeRevisionChanged({7}, {7, 3}));
}

// 212 6CA3 an ancestor coming and going over a drape whose own tile is drawn is no new content:
// the tile masks clip it away, and turning the camera re-painted every drape under it
TEST(TerrainCachePolicy, AnAncestorUnderTheDrapesOwnTileIsNoContent) {
    DrapeGroupCoverage alone(target, 0);
    DrapeGroupCoverage withParent(target, 0);
    alone.addDrawn(target, 1);
    withParent.addDrawn(target, 1);
    withParent.addDrawn(parent, 2);
    EXPECT_EQ(withParent.contentHash(), alone.contentHash());
}

// 212 6CA3 without its own tile the ancestor is what the drape shows, so it still counts
TEST(TerrainCachePolicy, AnAncestorStillCountsWhereItFillsTheDrape) {
    DrapeGroupCoverage parentOnly(target, 0);
    DrapeGroupCoverage otherParent(target, 0);
    parentOnly.addDrawn(parent, 1);
    otherParent.addDrawn(parent, 2);
    EXPECT_NE(parentOnly.contentHash(), otherParent.contentHash());

    // a child covers a quarter, the parent the rest: the parent coming and going is content
    DrapeGroupCoverage childOnly(target, 0);
    DrapeGroupCoverage childAndParent(target, 0);
    childOnly.addDrawn(child, 1);
    childAndParent.addDrawn(child, 1);
    childAndParent.addDrawn(parent, 2);
    EXPECT_NE(childAndParent.contentHash(), childOnly.contentHash());

    // and an empty own tile clips nothing
    DrapeGroupCoverage emptyOwn(target, 0);
    DrapeGroupCoverage emptyOwnAndParent(target, 0);
    emptyOwn.addEmpty(target);
    emptyOwnAndParent.addEmpty(target);
    emptyOwnAndParent.addDrawn(parent, 2);
    EXPECT_NE(emptyOwnAndParent.contentHash(), emptyOwn.contentHash());
}

// 230 6CA3 a re-paint is put down to the first change: new, then zoom, far, revision, tiles
TEST(TerrainCachePolicy, ARepaintNamesItsFirstCause) {
    EXPECT_EQ(drapeRepaintCause(false, 14, 13, true, false, true), DrapeRepaint::New);
    EXPECT_EQ(drapeRepaintCause(true, 14, 13, true, false, true), DrapeRepaint::Zoom);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, true, false, true), DrapeRepaint::Far);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, true), DrapeRepaint::Revision);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, false), DrapeRepaint::Tiles);
    // 236
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, false, true), DrapeRepaint::Data);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, true, true), DrapeRepaint::Revision);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, false, false, true), DrapeRepaint::Upgrade);
    EXPECT_EQ(drapeRepaintCause(true, 14, 14, false, false, false, true, true), DrapeRepaint::Data);
}

// 236 a layer gaining content or finer tiles is an upgrade; losing them, or the same, is not
TEST(TerrainCachePolicy, AnUpgradeIsALayerCoveredBetter) {
    const std::vector<DrapeGroupFallback> before = {{0, -1}, {1, 2}};
    EXPECT_TRUE(drapeFallbackImproved({{0, 0}, {1, 2}}, before)) << "content arrived";
    EXPECT_TRUE(drapeFallbackImproved({{0, -1}, {1, 1}}, before)) << "a finer stand-in";
    EXPECT_FALSE(drapeFallbackImproved(before, before));
    EXPECT_FALSE(drapeFallbackImproved({{0, -1}, {1, 3}}, before)) << "a coarser stand-in";
    EXPECT_FALSE(drapeFallbackImproved({{0, 0}}, before)) << "a group came or went";
}

// 236 6CA3 new data on the same tiles changes the content but not the tiles; a new tile changes both
TEST(TerrainCachePolicy, TheTilesHashLeavesTheDataOut) {
    const mln::UnwrappedTileID drape{14, 9100, 5600};
    DrapeGroupCoverage before(drape, 0);
    before.addDrawn(drape, 1);
    DrapeGroupCoverage newData(drape, 0);
    newData.addDrawn(drape, 2);
    EXPECT_NE(newData.contentHash(), before.contentHash());
    EXPECT_EQ(newData.tilesHash(), before.tilesHash());

    DrapeGroupCoverage newTiles(drape, 0);
    newTiles.addDrawn({15, 18200, 11200}, 1);
    EXPECT_NE(newTiles.contentHash(), before.contentHash());
    EXPECT_NE(newTiles.tilesHash(), before.tilesHash());

    DrapeGroupCoverage emptied(drape, 0);
    emptied.addEmpty(drape);
    EXPECT_NE(emptied.tilesHash(), before.tilesHash()) << "a tile emptied is a change of tiles";
}

// 284 FTR-003C a moving camera's drape is half its side, in whole steps, never under one
TEST(TerrainCachePolicy, AMovingDrapeIsHalfItsSide) {
    EXPECT_EQ(movingDrapeSide(4096, 512), 2048u);
    EXPECT_EQ(movingDrapeSide(2048, 512), 1024u);
    EXPECT_EQ(movingDrapeSide(1536, 512), 1024u); // 768 rounds up to a whole step
    EXPECT_EQ(movingDrapeSide(1024, 512), 512u);
    EXPECT_EQ(movingDrapeSide(512, 512), 512u);
    EXPECT_EQ(movingDrapeSide(256, 512), 256u); // never past what it wants
    EXPECT_EQ(movingDrapeSide(0, 512), 0u);
    EXPECT_EQ(movingDrapeSide(2048, 0), 2048u);
}

// 284 FTR-003C the camera moves while it changes and until it has held still for the rest
TEST(TerrainCachePolicy, TheCameraRestsOnceItHoldsStill) {
    using namespace std::chrono_literals;
    CameraMotion motion;
    const mln::TimePoint start{};
    const CameraMotion::Camera here{49.16, 20.13, 13, 75, 0};
    EXPECT_FALSE(motion.moving(here, start, 300ms)) << "the first frame is where the map opened";
    EXPECT_FALSE(motion.moving(here, start + 16ms, 300ms));
    for (const auto field : {0, 1, 2, 3, 4}) {
        auto turned = here;
        turned[field] += 0.5;
        CameraMotion each;
        each.moving(here, start, 300ms);
        EXPECT_TRUE(each.moving(turned, start + 16ms, 300ms)) << field;
    }
    auto turned = here;
    turned[4] = 120;
    EXPECT_TRUE(motion.moving(turned, start + 100ms, 300ms));
    EXPECT_TRUE(motion.moving(turned, start + 399ms, 300ms)) << "still within the rest";
    EXPECT_FALSE(motion.moving(turned, start + 400ms, 300ms));
    EXPECT_FALSE(motion.moving(turned, start + 10s, 300ms));
    EXPECT_TRUE(motion.moving(here, start + 10s + 16ms, 300ms)) << "turning back moves it";
    EXPECT_FALSE(motion.moving(here, start + 10s + 16ms, 0ms)) << "no rest asked";
}

// 367 rocks (2) gone from under a finer photo (1): the picture with both stays
TEST(TerrainCachePolicy, ADrapeKeepsALayerThatOnlyWaits) {
    const std::vector<DrapeLayer> shown{{1, 10, true}, {2, 20, true}};
    EXPECT_TRUE(drapeLosesALayer({{1, 10, true}, {2, 20, false}}, shown));
    EXPECT_FALSE(drapeLosesALayer({{1, 10, true}, {2, 20, true}}, shown)) << "nothing is lost";
    EXPECT_FALSE(drapeLosesALayer({{2, 20, true}, {1, 10, true}, {3, 30, false}}, shown)) << "nor by a new layer";
    EXPECT_FALSE(drapeLosesALayer({{1, 10, false}, {2, 20, true}}, {{1, 10, false}, {2, 20, true}}))
        << "one that was not there either is not lost";
    EXPECT_FALSE(drapeLosesALayer({{1, 10, false}}, {}));
}

// 367 a layer switched off, out of its zooms or of another style must not hold the old picture
TEST(TerrainCachePolicy, ADrapeKeepsNothingTheStyleNoLongerWants) {
    const std::vector<DrapeLayer> shown{{1, 10, true}, {2, 20, true}};
    EXPECT_FALSE(drapeLosesALayer({{1, 10, true}}, shown)) << "switched off";
    EXPECT_FALSE(drapeLosesALayer({{1, 10, true}, {2, 0, false}}, shown)) << "not drawn at this zoom";
    EXPECT_FALSE(drapeLosesALayer({{1, 11, true}, {2, 21, false}}, shown)) << "day to night";
    EXPECT_FALSE(drapeLosesALayer({{1, 11, true}, {2, 20, false}}, shown)) << "one layer repainted";
}
