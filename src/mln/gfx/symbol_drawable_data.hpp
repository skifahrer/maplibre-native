#pragma once

#include <mln/gfx/drawable_data.hpp>
#include <mln/style/types.hpp>
#include <mln/util/tiny_unordered_map.hpp>

#include <cstdint>
#include <memory>

namespace mln {
namespace style {
enum class SymbolType : uint8_t;
} // namespace style
namespace gfx {

struct SymbolDrawableData : public DrawableData {
    SymbolDrawableData(const bool isHalo_,
                       const bool bucketVariablePlacement_,
                       const style::SymbolType symbolType_,
                       const style::AlignmentType pitchAlignment_,
                       const style::AlignmentType rotationAlignment_,
                       const style::SymbolPlacementType placement_,
                       const style::IconTextFitType textFit_,
                       const bool isOffset_,
                       const std::size_t opacityVertexOffset_,
                       const std::size_t opacityVertexCount_)
        : isHalo(isHalo_),
          bucketVariablePlacement(bucketVariablePlacement_),
          symbolType(symbolType_),
          pitchAlignment(pitchAlignment_),
          rotationAlignment(rotationAlignment_),
          placement(placement_),
          textFit(textFit_),
          isOffset(isOffset_),
          opacityVertexOffset(opacityVertexOffset_),
          opacityVertexCount(opacityVertexCount_) {}
    ~SymbolDrawableData() override = default;

    const bool isHalo;
    bool bucketVariablePlacement;
    const style::SymbolType symbolType;
    const style::AlignmentType pitchAlignment;
    const style::AlignmentType rotationAlignment;
    const style::SymbolPlacementType placement;
    const style::IconTextFitType textFit;
    const bool isOffset;
    const std::size_t opacityVertexOffset;
    const std::size_t opacityVertexCount;

    /// 299 FTR-010C Whether the attributes set last still hold: the same bucket and paint.
    bool attributesCurrent(const void* bucket, uint64_t paintGeneration) const {
        return written && bucket == writtenBucket && paintGeneration == writtenPaint;
    }

    /// 299 FTR-010C Notes the attributes as set from this bucket and paint.
    void attributesWritten(const void* bucket, uint64_t paintGeneration) {
        written = true;
        writtenBucket = bucket;
        writtenPaint = paintGeneration;
    }

private:
    bool written = false;
    const void* writtenBucket = nullptr;
    uint64_t writtenPaint = 0;
};

using UniqueSymbolDrawableData = std::unique_ptr<SymbolDrawableData>;

} // namespace gfx
} // namespace mln
