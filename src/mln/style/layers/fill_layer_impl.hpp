#pragma once

#include <mln/style/layer_impl.hpp>
#include <mln/style/layers/fill_layer.hpp>
#include <mln/style/layers/fill_layer_properties.hpp>

namespace mln {
namespace style {

class FillLayer::Impl : public Layer::Impl {
public:
    using Layer::Impl::Impl;

    bool hasLayoutDifference(const Layer::Impl&) const override;
    void stringifyLayout(rapidjson::Writer<rapidjson::StringBuffer>&) const override;

    expression::Dependency getLayoutDependencies() const noexcept override {
        return layout.getDependencies() | Layer::Impl::getLayoutDependencies();
    }

    void collectLayoutGlobalStateRefs(std::set<std::string>& refs) const override {
        layout.collectGlobalStateRefs(refs);
        Layer::Impl::collectLayoutGlobalStateRefs(refs);
    }

    FillLayoutProperties::Unevaluated layout;
    FillPaintProperties::Transitionable paint;

    /// 334: shows the map's own background, and only where the terrain has no height.
    /// Its color is never drawn, so a style writes a clear one for engines without this.
    bool coversMissingGround = false;

    DECLARE_LAYER_TYPE_INFO;
};

} // namespace style
} // namespace mln
