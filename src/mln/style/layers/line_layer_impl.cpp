#include <mln/style/layers/line_layer_impl.hpp>

namespace mln {
namespace style {

bool LineLayer::Impl::hasLayoutDifference(const Layer::Impl& other) const {
    assert(other.getTypeInfo() == getTypeInfo());
    const auto& impl = static_cast<const style::LineLayer::Impl&>(other);
    // Drawn over terrain, its segments are cut to follow the ground, so the tile is laid out again
    return filter != impl.filter || visibility != impl.visibility || layout != impl.layout ||
           drawnOverTerrain != impl.drawnOverTerrain || paint.hasDataDrivenPropertyDifference(impl.paint);
}

} // namespace style
} // namespace mln
