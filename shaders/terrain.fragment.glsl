in vec2 v_uv;
in float v_elevation;
in float v_none;

uniform sampler2D u_map;

void main() {
    // 326: no triangle reaches from ground to none, so a range ends without a wall
    if (v_none > 0.001 && v_none < 0.999) {
        discard;
    }
    // Sample the map texture (render-to-texture output) for the surface color
    // Note: Y-coordinate is flipped (1.0 - y) to match OpenGL convention
    fragColor = texture(u_map, vec2(v_uv.x, 1.0 - v_uv.y));

#if defined(OVERDRAW_INSPECTOR)
    fragColor = vec4(1.0);
#endif
}
