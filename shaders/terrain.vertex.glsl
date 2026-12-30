out vec2 v_uv;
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
    bool edge_tile = skirt && u_no_ground > -1.0e8 && !ground_throughout(u_dem, u_dem_tile_coords, dem_size, u_unpack, u_no_ground);
    // 326: in an edge tile, ground keeps a short lip over the cracks: a deep one is the wall
    bool to_table = skirt && (faces_no_ground(pos, u_dem_tile_coords.w) || (edge_tile && ground < 0.001));
    float ele_delta = skirt ? curtain_depth(v_elevation, to_table, lip_or(u_elevation_offset, edge_tile)) : 0.0;
    v_none = to_table || ground < 0.001 ? 1.0 : 0.0;
    v_wall = u_wall_color;
    gl_Position = u_matrix * vec4(pos.x, pos.y, v_elevation - ele_delta, 1.0);
    v_depth = gl_Position.w;
    v_fog_range = u_fog_range.xy;
    v_fog_color = u_fog_color;
    v_past_model_color = u_past_model_color;
}
