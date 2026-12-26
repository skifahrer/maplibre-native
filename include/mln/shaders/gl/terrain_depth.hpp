// Generated code, do not modify this file!
#pragma once
#include <mln/shaders/shader_source.hpp>

namespace mln {
namespace shaders {

template <>
struct ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::OpenGL> {
    static constexpr const char* name = "TerrainDepthShader";
    static constexpr const char* vertex = R"(#define TERRAIN_MAX_INSTANCES 64

// One per instance: the tile's clip matrix, its DEM sub-tile coords ({scale, xoff, yoff,
// dem_dim}) and the sampler2DArray layer holding that tile's (or an ancestor's) DEM. The
// whole array is bound as the TerrainDrawableUBO block and indexed per instance; matches
// TerrainDepthInstanceUBO on the C++ side (std140, 6*16 bytes each).
struct TerrainInstance {
    highp mat4 matrix;
    highp vec4 dem_coords;
    highp float dem_layer;
    highp float pad1;
    highp float pad2;
    highp float pad3;
};

layout (std140) uniform TerrainDrawableUBO {
    TerrainInstance u_inst[TERRAIN_MAX_INSTANCES];
};

layout (std140) uniform TerrainEvaluatedPropsUBO {
    highp vec4 u_unpack;
    highp float u_exaggeration;
    highp float u_elevation_offset;
    highp float u_no_ground; // the DEM's height where it has no ground
    highp float u_cut_ndc_x;
    highp vec4 u_fog_color;
    highp vec4 u_fog_range;
    highp vec4 u_wall_color; // where ground ends; alpha 0 = left undrawn
};

layout (location = 0) in vec4 a_pos; // xy = tile position, z = skirt flag (1 = skirt vertex)

uniform highp sampler2DArray u_dem_array;

out highp float v_distance;
out highp float v_none;

void main() {
    // Instanced depth pass: one draw covers every terrain mesh tile; gl_InstanceID selects this
    // instance's tile data. Same elevation displacement (incl. skirt drop) as terrain.vertex,
    // rendering only packed depth for symbol occlusion (calculate_visibility).
    //
    // We use the built-in gl_InstanceID rather than a per-instance vertex attribute: the GL
    // backend keeps all program attributes in vertexAttributes and always returns an empty
    // getInstanceAttributes(), so an instance attribute (divisor 1) is never actually bound -
    // it reads the default 0 for every instance. The C++ instance-attribute array is still set
    // on the drawable, but only as the instance-count source (DrawableGL::draw reads its
    // getMinCount()); the index itself comes from gl_InstanceID.
    int idx = gl_InstanceID;
    highp mat4 matrix = u_inst[idx].matrix;
    highp vec4 dem_coords = u_inst[idx].dem_coords;
    highp float dem_layer = u_inst[idx].dem_layer;

    vec2 pos = a_pos.xy;

    float dem_size = floor(dem_coords.w);
    float ground;
    float elevation = get_elevation_array(pos, u_dem_array, dem_layer, dem_coords,
                                          u_unpack, dem_size, u_exaggeration, u_no_ground, ground);

    bool skirt = a_pos.z == 1.0;
    // 326: a model with no plane has no edge, and its deep curtain covers a tile still loading
    bool edge_tile = skirt && u_no_ground > -1.0e8 && !ground_throughout_array(u_dem_array, dem_layer, dem_coords, dem_size,
                                                       u_unpack, u_no_ground);
    bool to_table = skirt && (faces_no_ground(pos, dem_coords.w) || (edge_tile && ground < 0.001));
    float ele_delta = skirt ? curtain_depth(elevation, to_table, lip_or(u_elevation_offset, edge_tile)) : 0.0;
    // 330: a wall the terrain shader draws hides the labels behind it
    v_none = u_wall_color.a <= 0.0 && (to_table || ground < 0.001) ? 1.0 : 0.0;
    gl_Position = matrix * vec4(pos.x, pos.y, elevation - ele_delta, 1.0);
    v_distance = gl_Position.w;
}
)";
    static constexpr const char* fragment = R"(in highp float v_distance;
in highp float v_none;
void main() {
    // 326: what the terrain shader leaves undrawn hides no label either
    if (v_none > 0.001 && v_none < 0.999) {
        discard;
    }
    // The camera distance / 2^24 as four base-256 digits, each k / 255 so the unorm8 target
    // keeps it exactly; unpack_distance() reads it back. The white clear colour is the sky.
    highp float r = min(v_distance / 16777216.0, 1.0 - 1.0 / 65536.0) * 256.0;
    highp float d0 = floor(r);
    r = (r - d0) * 256.0;
    highp float d1 = floor(r);
    r = (r - d1) * 256.0;
    highp float d2 = floor(r);
    r = (r - d2) * 256.0;
    highp float d3 = floor(r);
    fragColor = vec4(d0, d1, d2, d3) / 255.0;
}
)";
};

} // namespace shaders
} // namespace mln
