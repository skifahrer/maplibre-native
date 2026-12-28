#include <mln/layermanager/fill_layer_factory.hpp>

#include <mln/renderer/buckets/fill_bucket.hpp>
#include <mln/renderer/layers/render_fill_layer.hpp>
#include <mln/style/conversion_impl.hpp>
#include <mln/style/layers/fill_layer.hpp>
#include <mln/style/layers/fill_layer_impl.hpp>

namespace mln {

namespace {

// 334: "metadata": {"covers-missing-ground": true}, which other renderers pass over
bool coversMissingGround(const style::conversion::Convertible& value) {
    using namespace style::conversion;
    const auto metadata = objectMember(value, "metadata");
    if (!metadata || !isObject(*metadata)) {
        return false;
    }
    const auto mark = objectMember(*metadata, "covers-missing-ground");
    return mark && toBool(*mark).value_or(false);
}

} // namespace

const style::LayerTypeInfo* FillLayerFactory::getTypeInfo() const noexcept {
    return style::FillLayer::Impl::staticTypeInfo();
}

std::unique_ptr<style::Layer> FillLayerFactory::createLayer(const std::string& id,
                                                            const style::conversion::Convertible& value) noexcept {
    const auto source = getSource(value);
    auto layer = std::unique_ptr<style::Layer>(source ? new (std::nothrow) style::FillLayer(id, *source) : nullptr);
    if (layer && coversMissingGround(value)) {
        auto impl = makeMutable<style::FillLayer::Impl>(
            static_cast<const style::FillLayer::Impl&>(*layer->baseImpl));
        impl->coversMissingGround = true;
        layer->baseImpl = std::move(impl);
    }
    return layer;
}

std::unique_ptr<Layout> FillLayerFactory::createLayout(const LayoutParameters& parameters,
                                                       std::unique_ptr<GeometryTileLayer> layer,
                                                       const std::vector<Immutable<style::LayerProperties>>& group) {
    using namespace style;
    using LayoutTypeUnsorted = PatternLayout<FillBucket, FillLayerProperties, FillPattern, FillLayoutProperties>;
    using LayoutTypeSorted =
        PatternLayout<FillBucket, FillLayerProperties, FillPattern, FillLayoutProperties, FillSortKey>;
    auto layerProperties = staticImmutableCast<FillLayerProperties>(group.front());
    if (layerProperties->layerImpl().layout.get<FillSortKey>().isUndefined()) {
        return std::unique_ptr<Layout>(
            new (std::nothrow) LayoutTypeUnsorted(parameters.bucketParameters, group, std::move(layer), parameters));
    }
    return std::unique_ptr<Layout>(
        new (std::nothrow) LayoutTypeSorted(parameters.bucketParameters, group, std::move(layer), parameters));
}

std::unique_ptr<RenderLayer> FillLayerFactory::createRenderLayer(Immutable<style::Layer::Impl> impl) noexcept {
    assert(impl->getTypeInfo() == getTypeInfo());
    auto fillImpl = staticImmutableCast<style::FillLayer::Impl>(impl);
    return std::unique_ptr<RenderLayer>(new (std::nothrow) RenderFillLayer(std::move(fillImpl)));
}

} // namespace mln
