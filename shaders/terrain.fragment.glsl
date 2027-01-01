in vec2 v_uv;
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
