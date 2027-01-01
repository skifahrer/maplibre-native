// Generated code, do not modify this file!
#pragma once
#include <mln/shaders/shader_source.hpp>

namespace mln {
namespace shaders {

template <>
struct ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::OpenGL> {
    static constexpr const char* name = "TerrainShader";
    static constexpr const char* vertex = R"(out vec2 v_uv;
out float v_elevation;
out float v_none; // 1 at a vertex with no ground under it at all
out vec4 v_wall;
out highp float v_depth; // view depth, for the fog
out highp vec2 v_fog_range;
out vec4 v_fog_color;
out vec4 v_past_model_color;

layout (std140) uniform TerrainDrawableUBO {
    highp mat4 u_matrix;
    highp vec4 u_dem_tile_coords;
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
    highp vec4 u_past_model_color; // alpha 0 = clay and table
};

layout (location = 0) in vec4 a_pos; // xy = tile position, z = skirt flag (1 = skirt vertex)

uniform sampler2D u_dem;

void main() {
    // The mesh was generated with coordinates from 0 to EXTENT (8192)
    vec2 pos = a_pos.xy;
    v_uv = pos / 8192.0;

    // Decode the DEM and interpolate in meters via the shared prelude helper
    // (the packed Terrain-RGB/Terrarium DEM cannot be hardware-filtered, so it is
    // sampled NEAREST and interpolated after decoding, matching maplibre-gl-js and
    // the elevated layers). Map into the bound DEM tile; an ancestor tile is bound
    // as a fallback while this tile's own DEM loads. dem_coords.w = DEM dimension.
    float dem_size = floor(u_dem_tile_coords.w);
    float ground;
    v_elevation = get_ground_elevation(pos, u_dem, u_dem_tile_coords, u_unpack,
                                       dem_size, u_exaggeration, u_no_ground, ground);

    // Skirt vertices hang below the surface by u_elevation_offset, forming a
    // curtain that hides the cracks between neighbouring tiles at different zoom
    // levels (maplibre-gl-js u_ele_delta).
    bool skirt = a_pos.z == 1.0;
    // 326: a model with no plane has no edge, and its deep curtain covers a tile still loading
    bool edge_tile = skirt && u_no_ground > -1.0e8 && lacks_ground(u_dem_tile_coords.w);
    // 326: an edge tile's ground keeps a short lip: deep, it stands out where no wall is drawn
    bool to_table = skirt && (faces_no_ground(pos, u_dem_tile_coords.w) || (edge_tile && ground < 0.001));
    float ele_delta = skirt ? curtain_depth(v_elevation, to_table, lip_or(u_elevation_offset, edge_tile && u_wall_color.a <= 0.0)) : 0.0;
    v_none = to_table || ground < 0.001 ? 1.0 : 0.0;
    v_wall = u_wall_color;
    gl_Position = u_matrix * vec4(pos.x, pos.y, v_elevation - ele_delta, 1.0);
    v_depth = gl_Position.w;
    v_fog_range = u_fog_range.xy;
    v_fog_color = u_fog_color;
    v_past_model_color = u_past_model_color;
}
)";
    static constexpr const char* fragment = R"(in vec2 v_uv;
in float v_elevation;
in float v_none;
in vec4 v_wall;
in highp float v_depth;
in highp vec2 v_fog_range;
in vec4 v_fog_color;
in vec4 v_past_model_color;

uniform sampler2D u_map;

// A colour past the model that is not opaque goes over the plain background alone, by its alpha
vec3 over_empty(vec3 color, float none, vec4 background, vec4 past_model) {
    if (past_model.a <= 0.0 || none <= 0.001 || background.a < 0.999) {
        return color;
    }
    vec3 off = abs(color - background.rgb);
    float empty = 1.0 - smoothstep(0.01, 0.05, max(max(off.r, off.g), off.b));
    return mix(color, past_model.rgb / past_model.a, empty * past_model.a);
}

void main() {
    // 330: where the ground ends its wall is the map's own background, as the plane past it
    bool wall = v_none > 0.001 && v_none < 0.999;
    if (wall && v_wall.a <= 0.0) {
        discard;
    }
    // Sample the map texture (render-to-texture output) for the surface color
    // Note: Y-coordinate is flipped (1.0 - y) to match OpenGL convention
    fragColor = texture(u_map, vec2(v_uv.x, 1.0 - v_uv.y));
    if (wall) {
        fragColor = vec4(v_wall.rgb / max(v_wall.a, 0.001), 1.0);
    } else if (v_wall.a >= 0.999) { // blended between corners, 1.0 may come out a little less
        // 334: over an opaque background the map's alpha only marks what to cover without height
        fragColor = vec4(v_none >= 0.999 ? mix(v_wall.rgb, fragColor.rgb, fragColor.a) : fragColor.rgb, 1.0);
    }
    fragColor.rgb = over_empty(fragColor.rgb, v_none, v_wall, v_past_model_color);
    if (v_past_model_color.a >= 0.999 && v_none > 0.001) {
        fragColor = vec4(v_past_model_color.rgb / v_past_model_color.a, 1.0);
    } else if (v_fog_color.a > 0.0) {
        float haze = smoothstep(v_fog_range.x, max(v_fog_range.y, v_fog_range.x + 1.0), v_depth);
        fragColor = mix(fragColor, vec4(v_fog_color.rgb / v_fog_color.a, 1.0), haze * v_fog_color.a);
    }

#if defined(OVERDRAW_INSPECTOR)
    fragColor = vec4(1.0);
#endif
}
)";
};

} // namespace shaders
} // namespace mln
