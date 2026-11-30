#include <mln/test/util.hpp>
#include <mln/test/stub_geometry_tile_feature.hpp>

#include <mln/renderer/buckets/line_bucket.hpp>
#include <mln/style/layers/line_layer.hpp>
#include <mln/style/layers/line_layer_impl.hpp>
#include <mln/style/layers/line_layer_properties.hpp>
#include <mln/util/math.hpp>

#include <map>
#include <memory>
#include <string>

using namespace mln;
using namespace mln::style;

namespace {

// Vertices a bucket lays out for one straight line across most of its tile
std::size_t verticesOfALongLine(bool drawnOver) {
    auto layer = std::make_unique<LineLayer>("line", "source");
    layer->setDrawnOverTerrain(drawnOver);
    std::map<std::string, Immutable<LayerProperties>> layers;
    layers.emplace("line", makeMutable<LineLayerProperties>(staticImmutableCast<LineLayer::Impl>(layer->baseImpl)));
    LineBucket bucket{LineBucket::PossiblyEvaluatedLayoutProperties{}, layers, 14.0f, 1};
    GeometryCollection line{{{100, 4000}, {8000, 4100}}};
    bucket.addFeature(StubGeometryTileFeature{{}, FeatureType::LineString, line, PropertyMap{}},
                      line,
                      {},
                      PatternLayerMap(),
                      0,
                      CanonicalTileID(14, 0, 0));
    return bucket.vertices.elements();
}

} // namespace

// 218 ABkW a long road drawn over terrain stood on the ground at its two ends only
TEST(LineFollowsGround, ALongSegmentIsCutIntoMeshCells) {
    const GeometryCoordinates line{{0, 0}, {1000, 0}, {1000, 30}};
    const auto cut = LineBucket::followingTheGround(line, 64.0);
    ASSERT_GE(cut.size(), 17u);
    EXPECT_EQ(cut.front(), line.front());
    EXPECT_EQ(cut.back(), line.back());
    for (std::size_t i = 1; i < cut.size(); ++i) {
        EXPECT_LE(util::dist<double>(cut[i - 1], cut[i]), 64.0 + 1.0);
        EXPECT_NE(cut[i - 1], cut[i]);
    }
    for (const auto& point : cut) {
        if (point.x < 1000) {
            EXPECT_EQ(point.y, 0) << "a cut stays on its segment";
        }
    }
}

// 218 ABkW a segment shorter than a cell is left alone
TEST(LineFollowsGround, AShortLineStaysAsItIs) {
    const GeometryCoordinates line{{0, 0}, {40, 10}, {60, 50}};
    EXPECT_EQ(LineBucket::followingTheGround(line, 64.0), line);
    EXPECT_EQ(LineBucket::followingTheGround({{5, 5}}, 64.0).size(), 1u);
}

// 218 ABkW a cell is a 128th of a tile, finer in an overscaled one
TEST(LineFollowsGround, TheStepIsAMeshCell) {
    EXPECT_DOUBLE_EQ(LineBucket::groundStep(1), 64.0);
    EXPECT_DOUBLE_EQ(LineBucket::groundStep(4), 16.0);
    EXPECT_DOUBLE_EQ(LineBucket::groundStep(0), 64.0);
}

// 218 ABkW only a layer drawn over terrain pays for the extra vertices
TEST(LineFollowsGround, OnlyALineOverTerrainIsCut) {
    const auto draped = verticesOfALongLine(false);
    const auto over = verticesOfALongLine(true);
    EXPECT_LE(draped, 8u);
    EXPECT_GT(over, draped * 20);
}

// 218 ABkW the switch lays its tiles out again, so their segments are cut or joined
TEST(LineFollowsGround, TheSwitchIsALayoutDifference) {
    LineLayer layer("line", "source");
    const auto before = layer.baseImpl;
    layer.setDrawnOverTerrain(true);
    EXPECT_TRUE(layer.baseImpl->hasLayoutDifference(*before));
    EXPECT_FALSE(layer.baseImpl->hasLayoutDifference(*layer.baseImpl));
}
