#pragma once

#include <mln/shaders/shader_source.hpp>
#include <mln/shaders/vulkan/shader_program.hpp>
#include <mln/shaders/vulkan/terrain.hpp>

namespace mln {
namespace shaders {

template <>
struct ShaderSource<BuiltIn::TerrainDepthShader, gfx::Backend::Type::Vulkan> {
    static constexpr const char* name = "TerrainDepthShader";

    static const std::array<AttributeInfo, 1> attributes;
    static constexpr std::array<AttributeInfo, 0> instanceAttributes{};
    static const std::array<TextureInfo, 1> textures;

    // Shares the terrain shader's UBO binding layout
    static constexpr auto prelude = terrainShaderPrelude;
    static constexpr auto vertex = R"(

layout(location = 0) in ivec4 in_position; // xy = tile position, z = skirt flag (1 = skirt)

layout(push_constant) uniform Constants {
    int ubo_index;
    layout(offset = 16) vec4 drape_tile;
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
} props;

layout(set = DRAWABLE_IMAGE_SET_INDEX, binding = 0) uniform sampler2D dem_sampler;

layout(location = 0) out float frag_distance;
layout(location = 1) out float frag_none;

void main() {
    const TerrainDrawableUBO drawable = drawableVector.drawable_ubo[constant.ubo_index];

    // Same elevation displacement as the terrain shader (vulkan/terrain.hpp),
    // rendering only depth for the symbol occlusion pass
    const vec2 pos = vec2(in_position.xy);

    const float dem_size = floor(drawable.dem_coords.w);
    float ground;
    const float elevation = get_ground_elevation(pos, dem_sampler, drawable.dem_coords, props.unpack,
                                                 dem_size, props.exaggeration, props.no_ground, ground);

    // Skirt vertices drop below the surface by elevation_offset (gl-js u_ele_delta)
    const bool skirt = in_position.z == 1;
    // 326: a model with no plane has no edge, and its deep curtain covers a tile still loading
    const bool edge_tile = skirt && props.no_ground > -1.0e8 && !ground_throughout(dem_sampler, drawable.dem_coords, dem_size,
                                                       props.unpack, props.no_ground);
    const bool to_table = skirt && (faces_no_ground(pos, drawable.dem_coords.w) || (edge_tile && ground < 0.001));
    const float ele_delta = skirt ? curtain_depth(elevation, to_table, lip_or(props.elevation_offset, edge_tile)) : 0.0;
    // 330: a wall the terrain shader draws hides the labels behind it
    frag_none = props.wall_color.a <= 0.0 && (to_table || ground < 0.001) ? 1.0 : 0.0;
    gl_Position = drawable.matrix * vec4(pos.x, pos.y, elevation - ele_delta, 1.0);
    // Must match the transform the symbol pass applies, so the depth texture
    // and the symbols it occludes share one clip space
    applySurfaceTransform();
    frag_distance = gl_Position.w;
}
)";

    static constexpr auto fragment = R"(

layout(location = 0) in float frag_distance;
layout(location = 1) in float frag_none;
layout(location = 0) out vec4 out_color;

void main() {
    // 326: no triangle reaches from ground to none, so a range ends without a wall
    if (frag_none > 0.001 && frag_none < 0.999) {
        discard;
    }
    // The camera distance / 2^24 as four base-256 digits, each k / 255 so the unorm8 target
    // keeps it exactly; unpack_distance() reads it back. The white clear colour is the sky.
    float r = min(frag_distance / 16777216.0, 1.0 - 1.0 / 65536.0) * 256.0;
    const float d0 = floor(r);
    r = (r - d0) * 256.0;
    const float d1 = floor(r);
    r = (r - d1) * 256.0;
    const float d2 = floor(r);
    r = (r - d2) * 256.0;
    const float d3 = floor(r);
    out_color = vec4(d0, d1, d2, d3) / 255.0;
}
)";
};

} // namespace shaders
} // namespace mln
