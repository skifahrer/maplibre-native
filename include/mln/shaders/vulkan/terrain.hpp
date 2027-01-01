#pragma once

#include <mln/shaders/shader_source.hpp>
#include <mln/shaders/vulkan/shader_program.hpp>

namespace mln {
namespace shaders {

constexpr auto terrainShaderPrelude = R"(

#define idTerrainDrawableUBO        idDrawableReservedVertexOnlyUBO
#define idTerrainTilePropsUBO       idDrawableReservedFragmentOnlyUBO
#define idTerrainEvaluatedPropsUBO  layerUBOStartId

)";

template <>
struct ShaderSource<BuiltIn::TerrainShader, gfx::Backend::Type::Vulkan> {
    static constexpr const char* name = "TerrainShader";

    static const std::array<AttributeInfo, 1> attributes;
    static constexpr std::array<AttributeInfo, 0> instanceAttributes{};
    static const std::array<TextureInfo, 2> textures;

    static constexpr auto prelude = terrainShaderPrelude;
    static constexpr auto vertex = R"(

layout(location = 0) in ivec4 in_position; // xy = tile position, z = skirt flag (1 = skirt)

layout(push_constant) uniform Constants {
    int ubo_index;
} constant;

struct TerrainDrawableUBO {
    mat4 matrix;
    vec4 dem_coords;
};

layout(std140, set = LAYER_SET_INDEX, binding = idTerrainDrawableUBO) readonly buffer TerrainDrawableUBOVector {
    TerrainDrawableUBO drawable_ubo[];
} drawableVector;

layout(set = LAYER_SET_INDEX, binding = idTerrainEvaluatedPropsUBO) uniform TerrainEvaluatedPropsUBO {
    vec4 unpack;
    float exaggeration;
    float elevation_offset;
    float no_ground;
    float cut_ndc_x;
    vec4 fog_color;
    vec4 fog_range;
    vec4 wall_color; // where ground ends; alpha 0 = left undrawn
    vec4 past_model_color; // alpha 0 = clay and table
} props;

layout(set = DRAWABLE_IMAGE_SET_INDEX, binding = 0) uniform sampler2D dem_sampler;

layout(location = 0) out vec2 frag_uv;
layout(location = 1) out float frag_elevation;
layout(location = 2) out float frag_none;
layout(location = 3) out vec4 frag_wall;
layout(location = 4) out vec3 frag_depth_and_fog; // view depth, where the fog starts and is full
layout(location = 5) out vec4 frag_fog_color;
layout(location = 6) out vec4 frag_past_model;

void main() {
    const TerrainDrawableUBO drawable = drawableVector.drawable_ubo[constant.ubo_index];

    // The mesh was generated with coordinates from 0 to EXTENT (8192)
    const vec2 pos = vec2(in_position.xy);
    frag_uv = pos / 8192.0;

    // Decode the DEM and interpolate in meters via the shared helper (the packed
    // Terrain-RGB/Terrarium DEM cannot be hardware-filtered, so it is sampled
    // NEAREST and interpolated after decoding, matching maplibre-gl-js and the
    // elevated layers). Map into the bound DEM tile; an ancestor tile is bound as
    // a fallback while this tile's own DEM loads. dem_coords.w = DEM dimension.
    const float dem_size = floor(drawable.dem_coords.w);
    float ground;
    frag_elevation = get_ground_elevation(pos, dem_sampler, drawable.dem_coords, props.unpack,
                                          dem_size, props.exaggeration, props.no_ground, ground);

    // Skirt vertices hang below the surface by elevation_offset, forming a curtain
    // that hides the cracks between neighbouring tiles at different zoom levels
    // (maplibre-gl-js u_ele_delta). in_position.z carries the skirt flag.
    const bool skirt = in_position.z == 1;
    // 326: a model with no plane has no edge, and its deep curtain covers a tile still loading
    const bool edge_tile = skirt && props.no_ground > -1.0e8 && lacks_ground(drawable.dem_coords.w);
    const bool to_table = skirt && (faces_no_ground(pos, drawable.dem_coords.w) || (edge_tile && ground < 0.001));
    const float ele_delta = skirt ? curtain_depth(frag_elevation, to_table, lip_or(props.elevation_offset, edge_tile && props.wall_color.a <= 0.0)) : 0.0;
    frag_none = to_table || ground < 0.001 ? 1.0 : 0.0;
    frag_wall = props.wall_color;
    gl_Position = drawable.matrix * vec4(pos.x, pos.y, frag_elevation - ele_delta, 1.0);
    frag_depth_and_fog = vec3(gl_Position.w, props.fog_range.xy);
    frag_fog_color = props.fog_color;
    frag_past_model = props.past_model_color;
    applySurfaceTransform();
}
)";

    static constexpr auto fragment = R"(

layout(location = 0) in vec2 frag_uv;
layout(location = 1) in float frag_elevation;
layout(location = 2) in float frag_none;
layout(location = 3) in vec4 frag_wall;
layout(location = 4) in vec3 frag_depth_and_fog;
layout(location = 5) in vec4 frag_fog_color;
layout(location = 6) in vec4 frag_past_model;
layout(location = 0) out vec4 out_color;

layout(set = DRAWABLE_IMAGE_SET_INDEX, binding = 1) uniform sampler2D map_sampler;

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
    const bool wall = frag_none > 0.001 && frag_none < 0.999;
    if (wall && frag_wall.a <= 0.0) {
        discard;
    }
    // Sample the map texture (render-to-texture output) for the surface color
    // Note: Y-coordinate is flipped (1.0 - y) to match OpenGL convention
    out_color = texture(map_sampler, vec2(frag_uv.x, 1.0 - frag_uv.y));
    if (wall) {
        out_color = vec4(frag_wall.rgb / max(frag_wall.a, 0.001), 1.0);
    } else if (frag_wall.a >= 0.999) { // blended between corners, 1.0 may come out a little less
        // 334: over an opaque background the map's alpha only marks what to cover without height
        out_color = vec4(frag_none >= 0.999 ? mix(frag_wall.rgb, out_color.rgb, out_color.a) : out_color.rgb, 1.0);
    }
    out_color.rgb = over_empty(out_color.rgb, frag_none, frag_wall, frag_past_model);
    if (frag_past_model.a >= 0.999 && frag_none > 0.001) {
        out_color = vec4(frag_past_model.rgb / frag_past_model.a, 1.0);
    } else if (frag_fog_color.a > 0.0) {
        const vec3 at = frag_depth_and_fog;
        const float haze = smoothstep(at.y, max(at.z, at.y + 1.0), at.x);
        out_color = mix(out_color, vec4(frag_fog_color.rgb / frag_fog_color.a, 1.0), haze * frag_fog_color.a);
    }

#if defined(OVERDRAW_INSPECTOR)
    out_color = vec4(1.0);
#endif
}
)";
};

} // namespace shaders
} // namespace mln
