#version 450

layout(location = 0) in vec2 frag_texcoord;
layout(location = 1) in vec4 frag_color;
layout(location = 2) in vec3 frag_specular;
layout(location = 3) in float frag_fog;
layout(location = 4) flat in vec4 frag_uv_rect;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D guest_texture;

// False for pipelines of draws without an alpha test (texture_params.w 0):
// the discard below is then compiled out, so tiled GPUs keep their early
// depth test and hidden surface removal for them.
#ifndef GE_NO_ALPHA_TEST
#ifdef GE_NO_SPECIALIZATION
// kGeFragmentShaderPlain, for GPU compatibility mode: the same shader with no
// specialization constant at all, for drivers that fail to build one. Every
// draw keeps the test, which passes where nothing is tested.
const bool kAlphaTest = true;
#else
layout(constant_id = 0) const bool kAlphaTest = true;
#endif
#endif

layout(push_constant) uniform Push {
    mat4 transform;
    vec4 viewport;
    vec4 texture_params; // Negative x: shadow mask. Otherwise mode, function, alpha reference and test.
    vec4 uv_transform;
    vec4 view_z;
} push;

// Only the fog colour is read here; the block is described in ge.vert.
layout(set = 1, binding = 0) uniform Environment {
    vec4 ambient;
    vec4 fog;
    vec4 fog_color;
} lighting;

// Sharp bilinear, for the 2D interface (texture_params.x 2, issue #164): a
// texel magnified to several pixels keeps its colour across them and blends
// with its neighbour only over the last pixel at its edge, so pixel art stays
// crisp at any scale, whole or not, without the blur of plain bilinear. The
// coordinate is moved towards the nearest texel centre, and the bilinear
// sampler does the one pixel of blending that is left.
vec2 sharp_bilinear(vec2 uv) {
    vec2 size = vec2(textureSize(guest_texture, 0));
    vec2 texel = uv * size - 0.5;
    vec2 base = floor(texel);
    vec2 pixels_per_texel = max(1.0 / max(fwidth(texel), vec2(1e-6)), vec2(1.0));
    vec2 f = clamp((texel - base - 0.5) * pixels_per_texel + 0.5, 0.0, 1.0);
    return (base + f + 0.5) / size;
}

// Single-level GE textures have no mip chain. Use bounded samples along
// the long axis of a minified footprint, only on opted-in perspective draws.
vec4 sample_oblique(vec2 uv, int limit) {
    vec2 size = vec2(textureSize(guest_texture, 0));
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    vec2 sx = dx * size, sy = dy * size;
    float x = dot(sx, sx), y = dot(sy, sy);
    float major = max(x, y), minor = max(1.0, min(x, y));
    // The footprint rounds to one tap for magnified or nearly isotropic
    // surfaces. Avoid the sampling loop and its texture-coordinate math.
    if (major < 2.25 * minor) return textureLod(guest_texture, uv, 0.0);
    float ratio = sqrt(major / minor);
    int count = int(clamp(floor(ratio + 0.5), 1.0, float(limit)));
    vec2 step_uv = (x > y ? dx : dy) / float(count);
    vec2 start = uv - 0.5 * float(count - 1) * step_uv;
    vec4 sum = vec4(0.0);
    for (int i = 0; i < count; ++i) {
        // This path is exclusive to perspective draws. Only through-mode UI
        // sprites have a UV subrectangle to clamp to.
        sum += textureLod(guest_texture, start + float(i) * step_uv, 0.0);
    }
    return sum / float(count);
}

// A shadow grid shares the frame's mapped vertex buffer. Recreate the two
// triangles of each old mesh cell, including the diagonal, without emitting
// vertices for every edge texel. Negative texture mode encodes the blend time.
layout(std430, set = 1, binding = 3) readonly buffer ShadowData {
    uint words[];
} shadow_data;

float opacity_at(uint base, uint offset) {
    uint word = shadow_data.words[base + (offset >> 2u)];
    return float((word >> ((offset & 3u) * 8u)) & 255u);
}

float shadow_opacity(float offset, uint width) {
    uint stride = (width + 3u) & ~3u;
    uint base = uint(offset) * 4u;
    if (push.texture_params.w < 0.0) {
        uvec2 texel = uvec2(clamp(frag_texcoord, vec2(0), vec2(width - 1u)));
        return opacity_at(base, texel.y * stride + texel.x);
    }
    vec2 p = clamp(frag_texcoord, vec2(0), vec2(width - 1u));
    uvec2 cell = min(uvec2(p), uvec2(width - 2u));
    vec2 f = p - vec2(cell);
    uint i = cell.y * stride + cell.x;
    float tr = opacity_at(base, i + 1u);
    float bl = opacity_at(base, i + stride);
    float diag = 1.0 - f.x - f.y;
    if (diag >= 0.0) return opacity_at(base, i) * diag + tr * f.x + bl * f.y;
    return opacity_at(base, i + stride + 1u) * -diag + tr * (1.0 - f.y) + bl * (1.0 - f.x);
}

void main() {
    vec4 color = frag_color;
    if (push.texture_params.x < 0.0) {
        uint width = uint(abs(push.texture_params.w));
        float a = shadow_opacity(push.texture_params.y, width);
        float t = -push.texture_params.x - 1.0;
        if (t > 0.0) a = mix(a, shadow_opacity(push.texture_params.z, width), t);
#ifndef GE_NO_ALPHA_TEST
        if (kAlphaTest && a <= 0.0) discard;
#endif
        color.a = a / 255.0;
    } else if (push.texture_params.x > 0.5) {
        vec4 texel;
        if (push.texture_params.x > 2.5) {
            texel = sample_oblique(frag_texcoord, int(push.texture_params.x) - 1);
        } else {
            vec2 uv = push.texture_params.x > 1.5 ? sharp_bilinear(frag_texcoord) : frag_texcoord;
            texel = texture(guest_texture, clamp(uv, frag_uv_rect.xy, frag_uv_rect.zw));
        }
        int function = int(push.texture_params.y + 0.5);
        if (function == 0) {          // modulate
            color *= texel;
        } else if (function == 1) {   // decal
            color = vec4(mix(color.rgb, texel.rgb, texel.a), color.a);
        } else if (function == 2) {   // blend
            color = vec4(mix(color.rgb, texel.rgb, texel.rgb), color.a * texel.a);
        } else {                      // replace and everything else
            color = texel;
        }
    }

    // A separate specular term is added after texturing, then fog blends
    // towards its colour; neither touches alpha.
    color.rgb = min(color.rgb + frag_specular, vec3(1.0));
    if ((int(push.viewport.w + 0.5) & 1) != 0) color.rgb = mix(lighting.fog_color.rgb, color.rgb, clamp(frag_fog, 0.0, 1.0));

    // The alpha-free plain variant has neither specialization constants nor
    // a discard instruction. Select it only when the pipeline needs no test.
#ifndef GE_NO_ALPHA_TEST
    // PSP alpha test, evaluated per fragment.
    if (!kAlphaTest || push.texture_params.x < 0.0) {
        out_color = color;
        return;
    }
    int alpha_function = int(push.texture_params.w + 0.5);
    float reference = push.texture_params.z / 255.0;
    float alpha = color.a;
    bool passed = true;
    if (alpha_function == 1) passed = false;                     // never
    else if (alpha_function == 2) passed = abs(alpha - reference) < 0.002;
    else if (alpha_function == 3) passed = abs(alpha - reference) >= 0.002;
    else if (alpha_function == 4) passed = alpha < reference;
    else if (alpha_function == 5) passed = alpha <= reference;
    else if (alpha_function == 6) passed = alpha > reference;
    else if (alpha_function == 7) passed = alpha >= reference;
    if (!passed) discard;
#endif

    out_color = color;
}
