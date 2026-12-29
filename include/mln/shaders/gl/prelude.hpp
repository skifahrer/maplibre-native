// Generated code, do not modify this file!
#pragma once
#include <mln/shaders/shader_source.hpp>

namespace mln {
namespace shaders {

template <>
struct ShaderSource<BuiltIn::Prelude, gfx::Backend::Type::OpenGL> {
    static constexpr const char* name = "Prelude";
    static constexpr const char* vertex = R"(#ifdef GL_ES
precision highp float;
#else

#if !defined(lowp)
#define lowp
#endif

#if !defined(mediump)
#define mediump
#endif

#if !defined(highp)
#define highp
#endif

#endif

const float PI = 3.141592653589793;

// Unpack a pair of values that have been packed into a single float.
// The packed values are assumed to be 8-bit unsigned integers, and are
// packed like so:
// packedValue = floor(input[0]) * 256 + input[1],
vec2 unpack_float(const float packedValue) {
    int packedIntValue = int(packedValue);
    int v0 = packedIntValue / 256;
    return vec2(v0, packedIntValue - v0 * 256);
}

vec2 unpack_opacity(const float packedOpacity) {
    int intOpacity = int(packedOpacity) / 2;
    return vec2(float(intOpacity) / 127.0, mod(packedOpacity, 2.0));
}

// To minimize the number of attributes needed, we encode a 4-component
// color into a pair of floats (i.e. a vec2) as follows:
// [ floor(color.r * 255) * 256 + color.g * 255,
//   floor(color.b * 255) * 256 + color.a * 255 ]
vec4 decode_color(const vec2 encodedColor) {
    return vec4(
        unpack_float(encodedColor[0]) / 255.0,
        unpack_float(encodedColor[1]) / 255.0
    );
}

// Unpack a pair of paint values and interpolate between them.
float unpack_mix_vec2(const vec2 packedValue, const float t) {
    return mix(packedValue[0], packedValue[1], t);
}

// Unpack a pair of paint values and interpolate between them.
vec4 unpack_mix_color(const vec4 packedColors, const float t) {
    vec4 minColor = decode_color(vec2(packedColors[0], packedColors[1]));
    vec4 maxColor = decode_color(vec2(packedColors[2], packedColors[3]));
    return mix(minColor, maxColor, t);
}

// The offset depends on how many pixels are between the world origin and the edge of the tile:
// vec2 offset = mod(pixel_coord, size)
//
// At high zoom levels there are a ton of pixels between the world origin and the edge of the tile.
// The glsl spec only guarantees 16 bits of precision for highp floats. We need more than that.
//
// The pixel_coord is passed in as two 16 bit values:
// pixel_coord_upper = floor(pixel_coord / 2^16)
// pixel_coord_lower = mod(pixel_coord, 2^16)
//
// The offset is calculated in a series of steps that should preserve this precision:
vec2 get_pattern_pos(const vec2 pixel_coord_upper, const vec2 pixel_coord_lower,
    const vec2 pattern_size, const float tile_units_to_pixels, const vec2 pos) {

    vec2 offset = mod(mod(mod(pixel_coord_upper, pattern_size) * 256.0, pattern_size) * 256.0 + pixel_coord_lower, pattern_size);
    return (tile_units_to_pixels * pos + offset) / pattern_size;
}

// Decode one DEM texel to meters. The clamp at the call sites matters: texelFetch out of
// range is undefined where the sampler's clamp-to-edge used to cover it, and a tile with
// no DEM of its own is bound the 1x1 placeholder, whose only valid texel is (0, 0).
// The bytes are whole numbers, but a driver can return them times 255.0 a hair off one (Mesa
// does), and Mapbox's 6553.6 m per unit of red turns that into a height about a millimetre off,
// where a Terrarium tile of the same heights is exact. Rounded, as unpack_distance does.
float dem_texel(sampler2D dem, ivec2 texel, vec4 dem_unpack) {
    vec4 data = floor(texelFetch(dem, texel, 0) * 255.0 + 0.5);
    data.a = -1.0;
    return dot(data, dem_unpack);
}

// Ground, unless the DEM's height there is the plane it writes where it has none: exact in
// Terrarium's 1/256 m steps, and no real surface holds one height over the whole area.
bool dem_has_ground(float height, float no_ground) {
    return abs(height - no_ground) > 0.002;
}

// The height from the taps that stand on ground; where none does, sea level.
float get_ground_elevation(vec2 pos, sampler2D dem, vec4 dem_coords, vec4 dem_unpack,
                           float dem_dim, float dem_exaggeration, float no_ground, out float ground) {
    vec2 coord = (pos * dem_coords.x + dem_coords.yz) * dem_dim + 1.5;
    vec2 f = fract(coord);
    ivec2 c = ivec2(floor(coord));
    ivec2 hi = textureSize(dem, 0) - 1;
    ivec2 taps[4] = ivec2[4](c, c + ivec2(1, 0), c + ivec2(0, 1), c + ivec2(1, 1));
    float weights[4] = float[4]((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    float on = 0.0;
    float on_weight = 0.0;
    for (int i = 0; i < 4; i++) {
        float height = dem_texel(dem, clamp(taps[i], ivec2(0), hi), dem_unpack);
        if (dem_has_ground(height, no_ground)) {
            on += weights[i] * height;
            on_weight += weights[i];
        }
    }
    ground = on_weight;
    float elevation = on_weight > 0.0 ? on / on_weight : 0.0;
    return elevation * dem_exaggeration;
}

float get_ground_elevation(vec2 pos, sampler2D dem, vec4 dem_coords, vec4 dem_unpack,
                           float dem_dim, float dem_exaggeration, float no_ground) {
    float ground;
    return get_ground_elevation(pos, dem, dem_coords, dem_unpack, dem_dim, dem_exaggeration, no_ground, ground);
}

// The curtain's depth, or in an edge tile a sixteenth of it
float lip_or(float offset, bool edge_tile) {
    return edge_tile ? offset / 16.0 : offset;
}

// Whether `pos` lies on an edge the DEM size's fraction flags as having no ground past it
// (terrain::withCurtainlessEdges)
bool faces_no_ground(vec2 pos, float dem_size_and_edges) {
    int bare = int(floor(fract(dem_size_and_edges) * 16.0 + 0.5));
    return (pos.x <= 0.0 && (bare & 1) != 0) || (pos.x >= 8192.0 && (bare & 2) != 0) ||
           (pos.y <= 0.0 && (bare & 4) != 0) || (pos.y >= 8192.0 && (bare & 8) != 0);
}

// A curtain where the model ends reaches the table: a fixed one hung in mid-air.
float curtain_depth(float elevation, bool to_table, float offset) {
    return to_table ? max(elevation, offset) : offset;
}

// Whether the tile has ground throughout, on a 9 by 9 grid. A tile edge's curtain hangs only
// in such a tile: one reaching the model's edge has a neighbour without ground.
bool ground_throughout(sampler2D dem, vec4 dem_coords, float dem_dim, vec4 dem_unpack, float no_ground) {
    // The 1x1 placeholder: no DEM here, so nothing for a curtain to join
    if (textureSize(dem, 0).x < 2) {
        return false;
    }
    ivec2 hi = textureSize(dem, 0) - 1;
    for (int y = 0; y <= 8; y++) {
        for (int x = 0; x <= 8; x++) {
            vec2 pos = vec2(x, y) * 1024.0;
            ivec2 c = ivec2(floor((pos * dem_coords.x + dem_coords.yz) * dem_dim + 2.0));
            if (!dem_has_ground(dem_texel(dem, clamp(c, ivec2(0), hi), dem_unpack), no_ground)) {
                return false;
            }
        }
    }
    return true;
}

// Sample the terrain elevation in meters at a tile-local coordinate, with manual
// bilinear interpolation on DEM pixel centers (the DEM has a 2px backfilled border),
// as in the maplibre-gl-js get_elevation() prelude function. DEM pixel i holds the
// height of its cell, centred at tile coordinate (i + 0.5) / dim where hillshade and
// color-relief draw it, and sits at texel i + 2 behind the border, so the texel
// coordinate is uv * dim + 1.5 (gl-js #8420). Unlike gl-js (global terrain uniforms),
// MapLibre Native carries the DEM data per-drawable, so the DEM sampler and dem_*
// values are passed in as arguments rather than read from globals.
float get_elevation(vec2 pos, sampler2D dem, vec4 dem_coords, vec4 dem_unpack,
                    float dem_dim, float dem_exaggeration, float dem_enabled) {
    if (dem_enabled == 0.0) {
        return 0.0;
    }
    // dem_coords.w: the model's no-ground height
    return get_ground_elevation(pos, dem, dem_coords, dem_unpack, dem_dim, dem_exaggeration, dem_coords.w);
}

// One DEM texel of a layer of the depth pass's array, decoded as dem_texel does.
float dem_texel_array(highp sampler2DArray dem, ivec2 texel, int layer, vec4 dem_unpack) {
    vec4 data = floor(texelFetch(dem, ivec3(texel, layer), 0) * 255.0 + 0.5);
    data.a = -1.0;
    return dot(data, dem_unpack);
}

// Like get_elevation, but samples the DEM from one layer of a sampler2DArray, for the
// instanced terrain depth pass (one draw covers many tiles, each with its own DEM layer).
float get_elevation_array(vec2 pos, highp sampler2DArray dem, float layer, vec4 dem_coords,
                          vec4 dem_unpack, float dem_dim, float dem_exaggeration, float no_ground,
                          out float ground) {
    vec2 coord = (pos * dem_coords.x + dem_coords.yz) * dem_dim + 1.5;
    vec2 f = fract(coord);
    ivec2 c = ivec2(floor(coord));
    ivec2 hi = textureSize(dem, 0).xy - 1;
    ivec2 taps[4] = ivec2[4](c, c + ivec2(1, 0), c + ivec2(0, 1), c + ivec2(1, 1));
    float weights[4] = float[4]((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    float on = 0.0;
    float on_weight = 0.0;
    for (int i = 0; i < 4; i++) {
        float height = dem_texel_array(dem, clamp(taps[i], ivec2(0), hi), int(layer), dem_unpack);
        if (dem_has_ground(height, no_ground)) {
            on += weights[i] * height;
            on_weight += weights[i];
        }
    }
    ground = on_weight;
    float elevation = on_weight > 0.0 ? on / on_weight : 0.0;
    return elevation * dem_exaggeration;
}

// ground_throughout for one layer of the array
bool ground_throughout_array(highp sampler2DArray dem, float layer, vec4 dem_coords, float dem_dim,
                             vec4 dem_unpack, float no_ground) {
    ivec2 hi = textureSize(dem, 0).xy - 1;
    for (int y = 0; y <= 8; y++) {
        for (int x = 0; x <= 8; x++) {
            vec2 pos = vec2(x, y) * 1024.0;
            ivec2 c = ivec2(floor((pos * dem_coords.x + dem_coords.yz) * dem_dim + 2.0));
            float height = dem_texel_array(dem, clamp(c, ivec2(0), hi), int(layer), dem_unpack);
            if (!dem_has_ground(height, no_ground)) {
                return false;
            }
        }
    }
    return true;
}

// Place a clip-space position computed with a tile-local drape matrix into the
// current terrain drape render target. `matrix` is the drawable's tile-local
// orthographic matrix with the drawable's tile (z, x, y) stored in its unused
// third column, and `target_tile` is GlobalPaintParamsUBO's drape_tile (the
// render target's tile, w != 0 while drawing into a drape target). The drape
// projection is orthographic, so placing a tile that overlaps the target at a
// different zoom is an affine transform in NDC. Factored so the offsets stay
// exact in single precision for tile coordinates up to zoom ~22.
vec4 apply_drape_transform(vec4 clip, mat4 matrix, vec4 target_tile) {
    if (target_tile.w == 0.0) {
        return clip;
    }
    vec3 tile = vec3(matrix[2][0], matrix[2][1], matrix[2][2]);
    float k = target_tile.x - tile.x; // target zoom - drawable zoom
    float scale = exp2(k);
    vec2 offset;
    if (k >= 0.0) {
        offset = tile.yz * scale - target_tile.yz;
    } else {
        offset = (tile.yz - target_tile.yz * exp2(-k)) * scale;
    }
    clip.x = clip.x * scale + (scale - 1.0 + 2.0 * offset.x);
    clip.y = clip.y * scale + (1.0 - scale - 2.0 * offset.y);
    return clip;
}

// The camera distance (clip w) the terrain depth pass packed (terrain_depth.fragment.glsl), exactly:
// four base-256 digits stored as k / 255. The sky's white clear colour reads past SKY_DISTANCE.
#define SKY_DISTANCE 16776960.0
highp float unpack_distance(highp vec4 rgba_depth) {
    highp vec4 digits = floor(rgba_depth * 255.0 + 0.5);
    return dot(digits, vec4(65536.0, 256.0, 1.0, 1.0 / 256.0));
}

// Opacity of a clip-space position behind the terrain, in [0, 1]: 1 fully visible, 0 fully
// hidden, by Metal's rule (mtl/common.hpp): hidden from 3% farther than the terrain, fully at
// 10%. `sky` is the opacity where no terrain is drawn.
highp float depth_opacity(highp vec4 pos, highp sampler2D depth_texture, highp float sky) {
    highp float terrain = unpack_distance(texture(depth_texture, pos.xy / pos.w * 0.5 + 0.5));
    if (terrain > SKY_DISTANCE) {
        return sky;
    }
    highp float behind = pos.w / terrain - 1.0;
    return 1.0 - clamp((behind - 0.03) / 0.07, 0.0, 1.0);
}

// Whether a clip-space position is visible in front of the terrain, from the packed
// terrain depth texture. The depth sampler and enable flag are passed as arguments.
highp float calculate_visibility(highp vec4 pos, highp sampler2D depth_texture, float depth_enabled) {
    if (depth_enabled == 0.0) {
        return 1.0;
    }
    // Behind nearer ground it is hidden: a name hangs below its anchor, nothing pokes up.
    highp float d = depth_opacity(pos, depth_texture, -1.0);
    if (d >= 0.0) {
        return d;
    }
    // Over the sky: a summit above the coarser mesh shows, ground not drawn does not.
    // A pointed one rises far above it, so the first ground found below decides:
    // all or nothing, as a half-faded name shows its letters' halos where they overlap.
    for (highp float below = 0.01; below < 0.1; below *= 2.0) {
        highp float there = depth_opacity(pos - vec4(0.0, below * pos.w, 0.0, 0.0), depth_texture, -1.0);
        if (there >= 0.0) {
            return there < 0.5 ? 0.0 : 1.0;
        }
    }
    return 0.0;
}
)";
    static constexpr const char* fragment = R"(#ifdef GL_ES
precision mediump float;
#else

#if !defined(lowp)
#define lowp
#endif

#if !defined(mediump)
#define mediump
#endif

#if !defined(highp)
#define highp
#endif

#endif

out highp vec4 fragColor;
)";
};

} // namespace shaders
} // namespace mln
