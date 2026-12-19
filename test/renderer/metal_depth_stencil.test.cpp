#if MLN_RENDER_BACKEND_METAL
#include <mln/test/util.hpp>

#include <mln/gfx/backend_scope.hpp>
#include <mln/gfx/headless_backend.hpp>
#include <mln/mtl/context.hpp>
#include <mln/mtl/renderable_resource.hpp>
#include <mln/mtl/renderer_backend.hpp>

#include <Metal/Metal.hpp>

using namespace mln;

namespace {

gfx::StencilMode clipping(int32_t ref) {
    return gfx::StencilMode{.test = gfx::StencilMode::Equal{0xFF},
                            .ref = ref,
                            .mask = 0,
                            .fail = gfx::StencilOpType::Keep,
                            .depthFail = gfx::StencilOpType::Keep,
                            .pass = gfx::StencilOpType::Replace};
}

const gfx::DepthMode readWrite{
    .func = gfx::DepthFunctionType::LessEqual, .mask = gfx::DepthMaskType::ReadWrite, .range = {0.0, 1.0}};

} // namespace

// 298 a tile's clip mask changes its stencil reference every frame of a turn; the state is the same
TEST(MetalDepthStencil, TheReferenceIsNotPartOfTheKey) {
    EXPECT_EQ(mtl::depthStencilKey(readWrite, clipping(1), true, true),
              mtl::depthStencilKey(readWrite, clipping(7), true, true));
}

// 298 the modes a state is made from each tell two keys apart
TEST(MetalDepthStencil, EachModeChangesTheKey) {
    const auto base = mtl::depthStencilKey(readWrite, clipping(1), true, true);
    auto readOnly = readWrite;
    readOnly.mask = gfx::DepthMaskType::ReadOnly;
    EXPECT_NE(mtl::depthStencilKey(readOnly, clipping(1), true, true), base);
    auto less = readWrite;
    less.func = gfx::DepthFunctionType::Less;
    EXPECT_NE(mtl::depthStencilKey(less, clipping(1), true, true), base);
    auto masked = clipping(1);
    masked.test = gfx::StencilMode::Equal{0x0F};
    EXPECT_NE(mtl::depthStencilKey(readWrite, masked, true, true), base);
    auto keep = clipping(1);
    keep.pass = gfx::StencilOpType::Keep;
    EXPECT_NE(mtl::depthStencilKey(readWrite, keep, true, true), base);
    EXPECT_NE(mtl::depthStencilKey(readWrite, gfx::StencilMode::disabled(), true, true), base);
}

// 298 a target without a depth or stencil texture leaves that part out, whatever the mode asks
TEST(MetalDepthStencil, AMissingTargetLeavesItsPartOut) {
    EXPECT_EQ(mtl::depthStencilKey(readWrite, clipping(1), false, false), 0u);
    EXPECT_EQ(mtl::depthStencilKey(readWrite, clipping(1), true, false),
              mtl::depthStencilKey(readWrite, gfx::StencilMode::disabled(), true, false));
    EXPECT_EQ(mtl::depthStencilKey(readWrite, clipping(1), false, true),
              mtl::depthStencilKey(gfx::DepthMode::disabled(), clipping(1), false, true));
}

// 298 asked again with another reference, the context hands back the state it already made
TEST(MetalDepthStencil, TheSameStateIsHandedBack) {
    auto backend = gfx::HeadlessBackend::Create({256, 256});
    gfx::BackendScope scope{*backend->getRendererBackend()};
    auto& context = static_cast<mtl::Context&>(backend->getRendererBackend()->getContext());
    auto& renderable = backend->getRendererBackend()->getDefaultRenderable();
    auto& resource = renderable.getResource<mtl::RenderableResource>();
    // a renderable has its pass descriptor once it is bound
    resource.bind();
    const auto first = context.makeDepthStencilState(readWrite, clipping(1), renderable);
    ASSERT_NE(first.get(), nullptr);
    EXPECT_EQ(context.makeDepthStencilState(readWrite, clipping(9), renderable).get(), first.get());
    resource.swap();
}
#endif
