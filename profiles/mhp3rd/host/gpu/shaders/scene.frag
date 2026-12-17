#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(push_constant) uniform Filter {
    int quarter_turns;
    int fxaa;
    int adjust;
    float brightness;
    float contrast;
    float saturation;
    float warmth;
    float red;
    float green;
    float blue;
    float red_shift;
    float blue_shift;
} filter_settings;

float luma(vec3 c) {
    return dot(c, vec3(0.299, 0.587, 0.114));
}

vec3 at_offset(vec2 offset) {
    return textureLod(scene, uv + offset, 0.0).rgb;
}

// FXAA: estimate the tangent from the diagonal luma gradient, then sample
// along it. Reject a wider filter if it crosses the local contrast range.
vec3 smooth_edge(vec3 center) {
    vec2 pixel = 1.0 / vec2(textureSize(scene, 0));
    float nw = luma(at_offset(-pixel));
    float ne = luma(at_offset(vec2(pixel.x, -pixel.y)));
    float sw = luma(at_offset(vec2(-pixel.x, pixel.y)));
    float se = luma(at_offset(pixel));
    float low = min(luma(center), min(min(nw, ne), min(sw, se)));
    float high = max(luma(center), max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.04, high * 0.125)) return center;

    vec2 tangent = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
    float bias = max(0.008, (nw + ne + sw + se) * 0.03125);
    float scale = min(abs(tangent.x), abs(tangent.y)) + bias;
    vec2 span = pixel * clamp(tangent / scale, -6.0, 6.0);
    vec3 inner = 0.5 * (at_offset(-span / 6.0) + at_offset(span / 6.0));
    vec3 outer = 0.5 * (at_offset(-span * 0.5) + at_offset(span * 0.5));
    vec3 wide = mix(inner, outer, 0.5);
    float y = luma(wide);
    return y < low || y > high ? inner : wide;
}

void main() {
    vec4 source = texture(scene, uv);
    vec3 c = source.rgb;
    if (filter_settings.fxaa != 0) c = smooth_edge(c);
    if (filter_settings.adjust != 0) {
        c = (c - 0.5) * filter_settings.contrast + 0.5;
        c = mix(vec3(luma(c)), c, filter_settings.saturation);
        c *= filter_settings.brightness * vec3(1.0 + filter_settings.warmth, 1.0, 1.0 - filter_settings.warmth);
    }
    // Encode red/green contrast in blue or blue/green contrast in red.
    // Channel differences leave neutral grays unchanged in the assist modes.
    vec3 gain = vec3(filter_settings.red, filter_settings.green, filter_settings.blue);
    vec3 shift = vec3((c.b - c.g) * filter_settings.red_shift, 0.0, (c.r - c.g) * filter_settings.blue_shift);
    color = vec4(clamp(c * gain + shift, 0.0, 1.0), source.a);
}
