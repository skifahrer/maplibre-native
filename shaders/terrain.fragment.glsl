in vec2 v_uv;
in float v_elevation;
in float v_none;
in vec4 v_wall;

uniform sampler2D u_map;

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
    }

#if defined(OVERDRAW_INSPECTOR)
    fragColor = vec4(1.0);
#endif
}
