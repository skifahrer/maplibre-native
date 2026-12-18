#include <mln/test/util.hpp>

#include <mln/gfx/symbol_drawable_data.hpp>
#include <mln/gfx/vertex_vector.hpp>
#include <mln/style/types.hpp>
#include <mln/util/monotonic_timer.hpp>

#include <cstdint>

using namespace mln;

namespace {
struct Vertex {
    int16_t x, y;
};

gfx::SymbolDrawableData textData() {
    return {false,
            false,
            style::SymbolType::Text,
            style::AlignmentType::Map,
            style::AlignmentType::Map,
            style::SymbolPlacementType::Point,
            style::IconTextFitType::None,
            false};
}

const int bucketA = 1;
const int bucketB = 2;
} // namespace

// 299 FTR-010C Every frame of a turn rewrote each label's attributes though nothing had changed.
TEST(SymbolDrawableCurrent, AnUnchangedLabelKeepsItsAttributes) {
    gfx::VertexVector<Vertex> dynamic;
    dynamic.emplace_back(Vertex{0, 0});
    dynamic.updateModified();
    auto data = textData();
    data.attributesWritten(&bucketA, 3, dynamic.getLastModified());

    EXPECT_TRUE(data.attributesCurrent(&bucketA, 3, dynamic.getLastModified()));
}

// 299 FTR-010C A drawable never written has no attributes to keep.
TEST(SymbolDrawableCurrent, ANewDrawableIsWritten) {
    const auto data = textData();

    EXPECT_FALSE(data.attributesCurrent(&bucketA, 0, std::chrono::duration<double>{0}));
}

// 299 FTR-010C Placement moving a label or fading it rewrites its attributes.
TEST(SymbolDrawableCurrent, ChangedDataIsWrittenAgain) {
    gfx::VertexVector<Vertex> dynamic;
    dynamic.emplace_back(Vertex{0, 0});
    dynamic.updateModified();
    auto data = textData();
    data.attributesWritten(&bucketA, 3, dynamic.getLastModified());

    dynamic.emplace_back(Vertex{1, 1});
    dynamic.updateModified();

    EXPECT_FALSE(data.attributesCurrent(&bucketA, 3, dynamic.getLastModified()));
}

// 299 FTR-010C A style or zoom evaluation can change data-driven paint, so it is written again.
TEST(SymbolDrawableCurrent, ANewPaintIsWrittenAgain) {
    auto data = textData();
    const auto at = util::MonotonicTimer::now();
    data.attributesWritten(&bucketA, 3, at);

    EXPECT_FALSE(data.attributesCurrent(&bucketA, 4, at));
}

// 299 FTR-010C A tile's new bucket brings new data, whatever its stamps say.
TEST(SymbolDrawableCurrent, ANewBucketIsWrittenAgain) {
    auto data = textData();
    const auto at = util::MonotonicTimer::now();
    data.attributesWritten(&bucketA, 3, at);

    EXPECT_FALSE(data.attributesCurrent(&bucketB, 3, at));
}
