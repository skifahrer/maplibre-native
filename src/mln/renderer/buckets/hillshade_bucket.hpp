#pragma once

#include <mln/geometry/dem_data.hpp>
#include <mln/geometry/hillshade_slopes.hpp>
#include <mln/gfx/index_buffer.hpp>
#include <mln/gfx/vertex_buffer.hpp>
#include <mln/renderer/bucket.hpp>
#include <mln/renderer/paint_property_binder.hpp>
#include <mln/renderer/tile_mask.hpp>
#include <mln/shaders/segment.hpp>
#include <mln/style/layers/hillshade_layer_properties.hpp>
#include <mln/util/image.hpp>
#include <mln/util/mat4.hpp>
#include <mln/util/tileset.hpp>

namespace mln {

namespace gfx {
class Texture2D;
} // namespace gfx

using HillshadeBinders = PaintPropertyBinders<style::HillshadePaintProperties::DataDrivenProperties>;
using HillshadeLayoutVertex = gfx::Vertex<TypeList<attributes::pos, attributes::texture_pos>>;

class HillshadeBucket final : public Bucket {
public:
    HillshadeBucket(PremultipliedImage&&, Tileset::RasterEncoding encoding);
    HillshadeBucket(std::shared_ptr<PremultipliedImage>, Tileset::RasterEncoding encoding);
    HillshadeBucket(DEMData&&);
    ~HillshadeBucket() override;

    void upload(gfx::UploadPass&) override;
    bool hasData() const override;

    void clear();
    void setMask(TileMask&&);

    RenderTargetPtr renderTarget;
    bool renderTargetPrepared = false;
    /// The prepare target's DEM input, refilled in place when a neighbour backfills the border.
    std::shared_ptr<gfx::Texture2D> prepareDEMTexture;
    /// A backfill changed the DEM since the prepare target last drew it.
    bool borderChanged = false;

    /// The DEM image uploaded for the color-relief layer, which samples it directly rather
    /// than through a prepare pass. Held here because the pixels only change when the tile
    /// (re)loads or a neighbour backfills the border, not per frame. Kept separate from the
    /// hillshade prepare texture, which needs NEAREST filtering where this needs Linear.
    std::shared_ptr<gfx::Texture2D> colorReliefDEMTexture;

    /// 224: Metal's and Vulkan's hillshade draws flip Y for the prepare pass's target, stored
    /// south first; the slopes are stored the same way, so the flip holds for both.
#if MLN_RENDER_BACKEND_METAL || MLN_RENDER_BACKEND_VULKAN
    static constexpr auto slopeRows = HillshadeSlopes::Rows::SouthFirst;
#else
    static constexpr auto slopeRows = HillshadeSlopes::Rows::NorthFirst;
#endif

    /// The slopes the hillshade draws from, made on the tile worker; null where they were not.
    std::shared_ptr<PremultipliedImage> slopes;
    std::shared_ptr<gfx::Texture2D> slopesTexture;
    /// A backfill remade the slopes' edges since `slopesTexture` was filled.
    bool slopesChanged = false;

    void makeSlopes(uint8_t zoom);
    void remakeSlopeEdges();

    TileMask mask{{0, 0, 0}};

    const DEMData& getDEMData() const;
    DEMData& getDEMData();

    bool isPrepared() const { return prepared; }

    void setPrepared(bool preparedState) { prepared = preparedState; }

    static HillshadeLayoutVertex layoutVertex(Point<int16_t> p, Point<uint16_t> t) {
        return HillshadeLayoutVertex{.a1 = {{p.x, p.y}}, .a2 = {{t.x, t.y}}};
    }

    // Raster-DEM Tile Sources use the default buffers from Painter
    using VertexVector = gfx::VertexVector<HillshadeLayoutVertex>;
    std::shared_ptr<VertexVector> sharedVertices = std::make_shared<VertexVector>();
    VertexVector& vertices = *sharedVertices;

    using IndexVector = gfx::IndexVector<gfx::Triangles>;
    std::shared_ptr<IndexVector> sharedIndices = std::make_shared<IndexVector>();
    IndexVector& indices = *sharedIndices;

    SegmentVector segments;

private:
    DEMData demdata;
    bool prepared = false;
    uint8_t slopesZoom = 0;
};

} // namespace mln
