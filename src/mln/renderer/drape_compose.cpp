#include <mln/renderer/drape_compose.hpp>

#include <mln/gfx/color_mode.hpp>
#include <mln/gfx/context.hpp>
#include <mln/gfx/cull_face_mode.hpp>
#include <mln/gfx/drawable.hpp>
#include <mln/gfx/drawable_builder.hpp>
#include <mln/gfx/uniform_buffer.hpp>
#include <mln/gfx/upload_pass.hpp>
#include <mln/renderer/buckets/raster_bucket.hpp>
#include <mln/renderer/layer_tweaker.hpp>
#include <mln/renderer/paint_parameters.hpp>
#include <mln/renderer/render_pass.hpp>
#include <mln/renderer/render_static_data.hpp>
#include <mln/shaders/raster_layer_ubo.hpp>
#include <mln/shaders/shader_program_base.hpp>
#include <mln/util/convert.hpp>

namespace mln {

using namespace shaders;

namespace {
using RasterVertexVector = gfx::VertexVector<RasterLayoutVertex>;
using TriangleIndexVector = gfx::IndexVector<gfx::Triangles>;
} // namespace

bool DrapeCompose::prepare(PaintParameters& parameters, const Drapes& drapes) {
    auto& context = parameters.context;
    if (!shader) {
        shader = context.getGenericShader(parameters.shaders, "RasterShader");
    }
    if (!group) {
        // drawn into one target by hand, never among the groups the drapes collect
        group = context.createTileLayerGroup(0, drapes.size(), "drape-compose", /*renderToTerrain=*/false);
    }
    if (!shader || !group) {
        return false;
    }

    // a drape shown as it is: no hue turn, no fade, no brightness, saturation or contrast
    const RasterEvaluatedPropsUBO props = {.spin_weights = {{1.0f, 0.0f, 0.0f, 0.0f}},
                                           .tl_parent = {{0.0f, 0.0f}},
                                           .scale_parent = 1.0f,
                                           .buffer_scale = 1.0f,
                                           .fade_t = 0.0f,
                                           .opacity = 1.0f,
                                           .brightness_low = 0.0f,
                                           .brightness_high = 1.0f,
                                           .saturation_factor = 0.0f,
                                           .contrast_factor = 1.0f,
                                           .pad1 = 0,
                                           .pad2 = 0};
    context.emplaceOrUpdateUniformBuffer(propsBuffer, &props);

    group->clearDrawables();
    const auto vertices = std::make_shared<RasterVertexVector>(RenderStaticData::rasterVertices());
    const auto indices = std::make_shared<TriangleIndexVector>(RenderStaticData::quadTriangleIndices());
    const auto segments = RenderStaticData::rasterSegments();
    auto attributes = context.createVertexAttributeArray();
    if (auto& attr = attributes->set(idRasterPosVertexAttribute)) {
        attr->setSharedRawData(vertices,
                               offsetof(RasterLayoutVertex, a1),
                               /*vertexOffset=*/0,
                               sizeof(RasterLayoutVertex),
                               gfx::AttributeDataType::Short2);
    }
    if (auto& attr = attributes->set(idRasterTexturePosVertexAttribute)) {
        attr->setSharedRawData(vertices,
                               offsetof(RasterLayoutVertex, a2),
                               /*vertexOffset=*/0,
                               sizeof(RasterLayoutVertex),
                               gfx::AttributeDataType::Short2);
    }

    std::vector<RasterDrawableUBO> drawableUBOs(drapes.size());
    auto builder = context.createDrawableBuilder("drape-compose");
    builder->setShader(shader);
    builder->setRenderPass(RenderPass::Translucent);
    builder->setSubLayerIndex(0);
    builder->setDepthType(gfx::DepthMaskType::ReadOnly);
    // each child fills its quarter outright: what it baked is the parent's picture there
    builder->setColorMode(gfx::ColorMode::unblended());
    builder->setCullFaceMode(gfx::CullFaceMode::disabled());
    for (std::size_t i = 0; i < drapes.size(); ++i) {
        const auto& [tile, texture] = drapes[i];
        if (!texture) {
            return false;
        }
        texture->setSamplerConfiguration({.filter = gfx::TextureFilterType::Linear,
                                          .wrapU = gfx::TextureWrapType::Clamp,
                                          .wrapV = gfx::TextureWrapType::Clamp});
        builder->setVertexAttributes(attributes);
        builder->setRawVertices({}, vertices->elements(), gfx::AttributeDataType::Short2);
        builder->setSegments(gfx::Triangles(), indices, segments.data(), segments.size());
        builder->setTexture(texture, idRasterImage0Texture);
        builder->setTexture(texture, idRasterImage1Texture);
        builder->flush(context);
        drawableUBOs[i] = {.matrix = util::cast<float>(LayerTweaker::getDrapeTileMatrix(tile)),
                           .image_warp = {0.0f, 0.0f, 1.0f},
                           .pad1 = 0.0f};
        const OverscaledTileID tileID(tile.canonical.z, tile.wrap, tile.canonical);
        for (auto& drawable : builder->clearDrawables()) {
            drawable->setTileID(tileID);
#if MLN_UBO_CONSOLIDATION
            drawable->setUBOIndex(static_cast<uint32_t>(i));
#else
            drawable->mutableUniformBuffers().createOrUpdate(idRasterDrawableUBO, &drawableUBOs[i], context);
#endif
            group->addDrawable(RenderPass::Translucent, tileID, std::move(drawable));
        }
    }

    auto& groupUniforms = group->mutableUniformBuffers();
    groupUniforms.set(idRasterEvaluatedPropsUBO, propsBuffer);
#if MLN_UBO_CONSOLIDATION
    const std::size_t bytes = drawableUBOs.size() * sizeof(RasterDrawableUBO);
    if (!drawablesBuffer || drawablesBuffer->getSize() < bytes) {
        drawablesBuffer = context.createUniformBuffer(drawableUBOs.data(), bytes, false, true);
    } else {
        drawablesBuffer->update(drawableUBOs.data(), bytes);
    }
    groupUniforms.set(idRasterDrawableUBO, drawablesBuffer);
#endif
    return true;
}

void DrapeCompose::upload(gfx::UploadPass& uploadPass) {
    if (group) {
        group->upload(uploadPass);
    }
}

void DrapeCompose::render(RenderOrchestrator& orchestrator, PaintParameters& parameters) {
    if (!group) {
        return;
    }
    const auto pass = parameters.pass;
    parameters.pass = RenderPass::Translucent;
    group->render(orchestrator, parameters);
    parameters.pass = pass;
}

} // namespace mln
