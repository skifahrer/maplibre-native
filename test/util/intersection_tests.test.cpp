#include <mln/test/util.hpp>

#include <mln/tile/geometry_tile_data.hpp>
#include <mln/util/intersection_tests.hpp>

using namespace mln;

namespace {

GeometryCoordinates square(int16_t from, int16_t to) {
    return {{from, from}, {to, from}, {to, to}, {from, to}, {from, from}};
}

GeometryCoordinates hole(int16_t from, int16_t to) {
    return {{from, from}, {from, to}, {to, to}, {to, from}, {from, from}};
}

bool hit(const GeometryCoordinates& query, const GeometryCollection& rings) {
    return util::polygonIntersectsMultiPolygon(query, rings);
}

} // namespace

// 368 a tap in the hole of a range found the range round it
TEST(IntersectionTests, ATapInAHoleMissesTheAreaRoundIt) {
    const GeometryCollection ring{square(0, 100), hole(40, 60)};
    EXPECT_FALSE(hit({{50, 50}}, ring));
    EXPECT_TRUE(hit({{20, 20}}, ring));
    EXPECT_FALSE(hit({{150, 50}}, ring));
}

// 368 a finger's square wholly in the hole misses too, one over its edge hits
TEST(IntersectionTests, ASquareInAHoleMissesUntilItReachesTheEdge) {
    const GeometryCollection ring{square(0, 100), hole(40, 60)};
    EXPECT_FALSE(hit(square(45, 55), ring));
    EXPECT_TRUE(hit(square(45, 65), ring));
    EXPECT_TRUE(hit(square(30, 70), ring));
    EXPECT_TRUE(hit(square(-10, 110), ring));
}

// 368 what stands in the hole is an area of its own
TEST(IntersectionTests, AnIslandInAHoleIsHit) {
    const GeometryCollection rings{square(0, 100), hole(20, 80), square(40, 60)};
    EXPECT_TRUE(hit({{50, 50}}, rings));
    EXPECT_FALSE(hit({{30, 30}}, rings));
}

// 368 areas of one feature that lie over each other stay hit where they do
TEST(IntersectionTests, OverlappingAreasAreHit) {
    EXPECT_TRUE(hit({{50, 50}}, {square(0, 60), square(40, 100)}));
}

// 368 nothing asked, or nothing there, hits nothing
TEST(IntersectionTests, EmptyShapesHitNothing) {
    EXPECT_FALSE(hit({}, {square(0, 100)}));
    EXPECT_FALSE(hit({{50, 50}}, {}));
    EXPECT_FALSE(hit({{50, 50}}, {GeometryCoordinates{}}));
}
