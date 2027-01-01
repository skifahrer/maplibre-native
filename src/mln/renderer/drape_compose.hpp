#pragma once

#include <mln/gfx/texture2d.hpp>
#include <mln/renderer/layer_group.hpp>
#include <mln/tile/tile_id.hpp>

#include <array>
#include <memory>

namespace mln {

class PaintParameters;
class RenderOrchestrator;

namespace gfx {
class Context;
class ShaderProgramBase;
class UploadPass;
class UniformBuffer;
} // namespace gfx

/// 289 FTR-004C Draws a tile's four children's drapes, scaled down, into its own drape target.
class DrapeCompose {
public:
    using Children = std::array<UnwrappedTileID, 4>;
    using Textures = std::array<gfx::Texture2DPtr, 4>;

    /// Builds the drawables for these children; false when it could not.
    bool prepare(PaintParameters&, const Children&, const Textures&);
    /// Uploads what `prepare` built, before the parent's render pass opens.
    void upload(gfx::UploadPass&);
    /// Draws into the render pass open on the parent's drape target.
    void render(RenderOrchestrator&, PaintParameters&);

private:
    TileLayerGroupPtr group;
    std::shared_ptr<gfx::ShaderProgramBase> shader;
    std::shared_ptr<gfx::UniformBuffer> propsBuffer;
    std::shared_ptr<gfx::UniformBuffer> drawablesBuffer;
};

} // namespace mln
