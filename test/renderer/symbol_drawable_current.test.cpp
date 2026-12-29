#include <mln/test/util.hpp>

#include <mln/gfx/symbol_drawable_data.hpp>
#include <mln/renderer/layers/render_symbol_layer.hpp>
#include <mln/style/types.hpp>

using namespace mln;

namespace {
gfx::SymbolDrawableData textData() {
    return {false,
            false,
            style::SymbolType::Text,
            style::AlignmentType::Map,
            style::AlignmentType::Map,
            style::SymbolPlacementType::Point,
            style::IconTextFitType::None,
            false,
            0,
            0};
}

const int bucketA = 1;
const int bucketB = 2;
} // namespace

// 299 FTR-010C Every frame of a turn set each label's attributes again though they still held.
TEST(SymbolDrawableCurrent, AnUnchangedLabelKeepsItsAttributes) {
    auto data = textData();
    data.attributesWritten(&bucketA, 3);

    EXPECT_TRUE(data.attributesCurrent(&bucketA, 3));
}

// 299 FTR-010C A drawable never set has no attributes to keep.
TEST(SymbolDrawableCurrent, ANewDrawableIsWritten) {
    const auto data = textData();

    EXPECT_FALSE(data.attributesCurrent(&bucketA, 0));
}

// 299 FTR-010C A style or zoom evaluation can change data-driven paint, so it is set again.
TEST(SymbolDrawableCurrent, ANewPaintIsWrittenAgain) {
    auto data = textData();
    data.attributesWritten(&bucketA, 3);

    EXPECT_FALSE(data.attributesCurrent(&bucketA, 4));
}

// 299 FTR-010C A tile's new bucket brings new vectors to point the attributes at.
TEST(SymbolDrawableCurrent, ANewBucketIsWrittenAgain) {
    auto data = textData();
    data.attributesWritten(&bucketA, 3);

    EXPECT_FALSE(data.attributesCurrent(&bucketB, 3));
}
