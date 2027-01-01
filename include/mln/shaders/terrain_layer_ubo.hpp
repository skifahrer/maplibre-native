#pragma once

#include <mln/shaders/layer_ubo.hpp>

namespace mln {
namespace shaders {

struct alignas(16) TerrainDrawableUBO {
    /*  0 */ std::array<float, 4 * 4> matrix;
    /* 64 */ std::array<float, 4> dem_coords; // scale, x offset, y offset into the bound DEM
                                              // tile ({1,0,0,0} unless an ancestor is bound)
    /* 80 */
};
static_assert(sizeof(TerrainDrawableUBO) == 5 * 16);

// One entry per instance of the instanced GL terrain depth pass. The whole array is bound as
// the TerrainDrawableUBO block and indexed by gl_InstanceID in terrain_depth.vertex. Kept
// separate from TerrainDrawableUBO so the shared struct (and the mtl/vulkan/webgpu layouts
// mirroring it) stay untouched. std140: mat4 then two vec4s -> 6*16 bytes.
struct alignas(16) TerrainDepthInstanceUBO {
    /*  0 */ std::array<float, 4 * 4> matrix;
    /* 64 */ std::array<float, 4> dem_coords; // scale, x offset, y offset, dem_dim (in .w)
    /* 80 */ float dem_layer;                 // sampler2DArray layer of this tile's DEM
    /* 84 */ float pad1;
    /* 88 */ float pad2;
    /* 92 */ float pad3;
    /* 96 */
};
static_assert(sizeof(TerrainDepthInstanceUBO) == 6 * 16);

struct alignas(16) TerrainTilePropsUBO {
    /*  0 */ std::array<float, 2> dem_tl;
    /*  8 */ float dem_scale;
    /* 12 */ float pad1;
    /* 16 */
};
static_assert(sizeof(TerrainTilePropsUBO) == 16);

/// Evaluated properties that do not depend on the tile
struct alignas(16) TerrainEvaluatedPropsUBO {
    /*  0 */ std::array<float, 4> unpack; // DEM unpack vector for the source's encoding
    /* 16 */ float exaggeration;
    /* 20 */ float elevation_offset;
    /* 24 */ float no_ground;                       // the DEM's height where it has no ground; -1e9 for none
    /* 28 */ float cut_ndc_x;                       // the centre's NDC x, the middle of the cut window
    /* 32 */ std::array<float, 4> fog_color;        // premultiplied; alpha 0 = no fog
    /* 48 */ float fog_start;                       // view depth (world pixels) where the fog starts
    /* 52 */ float fog_end;                         // and where it is full
    /* 56 */ float cut_depth;                       // view depth of the map centre; 0 = no cutaway
    /* 60 */ float cut_ndc_y;                       // the centre's NDC y: the window opens above it
    /* 64 */ std::array<float, 4> wall_color;       // where ground ends; alpha 0 = left undrawn
    /* 80 */ std::array<float, 4> past_model_color; // premultiplied; 0 = clay, table; under 1 over the background alone
    /* 96 */
};
static_assert(sizeof(TerrainEvaluatedPropsUBO) == 96);

} // namespace shaders
} // namespace mln
