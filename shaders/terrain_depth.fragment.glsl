in highp float v_distance;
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
