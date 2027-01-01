#pragma once

#include <mln/gfx/texture2d.hpp>
#include <mln/renderer/layer_group.hpp>
#include <mln/tile/tile_id.hpp>

#include <memory>
#include <utility>
#include <vector>

namespace mln {

class PaintParameters;
class RenderOrchestrator;

namespace gfx {
class Context;
class ShaderProgramBase;
class UploadPass;
class UniformBuffer;
} // namespace gfx

/// 289 FTR-004C Draws other drapes of a tile's ground, its children's or an ancestor's, into its own.
class DrapeCompose {
public:
    using Drapes = std::vector<std::pair<UnwrappedTileID, gfx::Texture2DPtr>>;

    /// Builds the drawables for these drapes, the later ones over the earlier; false when it could not.
    bool prepare(PaintParameters&, const Drapes&);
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
