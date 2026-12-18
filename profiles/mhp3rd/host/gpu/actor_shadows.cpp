#include "gpu/actor_shadows.hpp"
#include "settings/settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace mhp3rd::gpu {
namespace {
using Point = std::array<float, 2>;
using Position = std::array<float, 3>;
constexpr std::size_t kActorTriangles = 16384, kFrameTriangles = 65536;
constexpr float kPatchRadius = 160.0f;
constexpr unsigned kFloorRefresh = 90;
constexpr unsigned kWaterFade = 6, kRippleHold = 24;

// The two display buffers share a depth surface. Terrain is in world space,
// so switching the color buffer should not change the sampled ground.
std::uint32_t floor_target(const RenderTarget &target) {
    return target.depth_address ? target.depth_address : target.color_address;
}

Position relative_position(const DrawCall &call, const Vertex &v) {
    Position p{};
    for (unsigned i = 0; i < 3; ++i)
        p[i] = call.world[i] * v.position[0] + call.world[4 + i] * v.position[1] + call.world[8 + i] * v.position[2];
    return p;
}

Point light_slope(const LightingState &lighting) {
    Point result{0.55f, 0.30f};
    unsigned brightest = 0;
    for (const auto &light : lighting.lights) {
        const auto &p = light.position;
        const auto rgb = light.diffuse;
        const unsigned power = (rgb & 255u) + ((rgb >> 8u) & 255u) + ((rgb >> 16u) & 255u);
        if (!light.enabled || light.type != 0 || !(p[1] > 0.001f) || power <= brightest) continue;
        const float dx = -p[0] / p[1], dz = -p[2] / p[1];
        if (!std::isfinite(dx) || !std::isfinite(dz)) continue;
        const float limit = std::max({1.0f, std::abs(dx), std::abs(dz)});
        result = {dx / limit, dz / limit};
        brightest = power;
    }
    return result;
}

// The original actor decals in village and quest captures are black, alpha-blended
// 64x64 strips. Validate their geometry as well: other particles share the atlas.
// Return a plane relative to the decal origin, y = intercept + sx*x + sz*z.
bool ground_plane(const DrawCall &c, Position &plane) {
    if (c.vertex_type != 0x122u || c.primitive != PrimitiveType::TriangleStrip || !c.blend.enabled ||
        c.blend.equation != 0 || c.blend.source_factor != 2 || c.blend.destination_factor != 3 ||
        !c.depth.test_enabled || c.depth.write_enabled || c.lighting_enabled || !c.texture.enabled ||
        c.texture.width != 64 || c.texture.height != 64 || (c.material_color & 0xFFFFFFu) ||
        !(c.material_color >> 24u) || c.vertices.size() < 3 || c.vertices.size() > 128)
        return false;
    const auto a = relative_position(c, c.vertices.front());
    bool found = false;
    for (std::size_t i = 2; i < c.vertices.size(); ++i) {
        const auto b = relative_position(c, c.vertices[i - 1]), d = relative_position(c, c.vertices[i]);
        const float dx = b[0] - a[0], dz = b[2] - a[2], ex = d[0] - a[0], ez = d[2] - a[2];
        const float area = dx * ez - dz * ex;
        if (std::abs(area) < 1.0f) continue;
        const float sx = ((b[1] - a[1]) * ez - (d[1] - a[1]) * dz) / area;
        const float sz = (dx * (d[1] - a[1]) - ex * (b[1] - a[1])) / area;
        plane = {a[1] - sx * a[0] - sz * a[2], sx, sz};
        found = std::abs(sx) + std::abs(sz) < 1.4f;
        break;
    }
    if (!found) return false;
    return std::all_of(c.vertices.begin(), c.vertices.end(), [&](const Vertex &v) {
        const auto p = relative_position(c, v);
        return std::abs(p[1] - plane[0] - plane[1] * p[0] - plane[2] * p[2]) < 2.0f;
    });
}

using Row = std::array<std::uint64_t, 2>;
void fill_span(Row &row, unsigned first, unsigned end) {
    for (unsigned i = first / 64; i <= (end - 1) / 64; ++i) {
        const unsigned lo = std::max(first, 64 * i) - 64 * i, hi = std::min(end, 64 * i + 64) - 64 * i;
        row[i] |= (~std::uint64_t{} << lo) & (~std::uint64_t{} >> (64 - hi));
    }
}
} // namespace

void ActorShadows::begin_frame(
    settings::ShadowQuality quality, unsigned soft_edges, unsigned opacity, bool contact, bool use_mask) {
    use_mask_ = use_mask;
    contact_enabled_ = contact;
    has_contact_ = false;
    opacity_ = std::min(opacity, 100u);
    soft_edges_ = std::min(soft_edges, 3u);
    water_pending_ = had_water_ = false;
    grids_ = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto &a = actors_[i];
        if (!a.drawn) continue;
        previous_[grids_++] = {a.origin, a.minimum, a.grid_size, a.surface, a.water};
        had_water_ |= a.water.remaining > 1;
    }
    count_ = total_ = 0;
    switch (quality) {
    case settings::ShadowQuality::Low:
        resolution_ = 32;
        break;
    case settings::ShadowQuality::Medium:
        resolution_ = 64;
        break;
    case settings::ShadowQuality::High:
        resolution_ = 96;
        break;
    case settings::ShadowQuality::Ultra:
        resolution_ = kMaxResolution;
        break;
    default:
        resolution_ = 0;
        break;
    }
    ++frame_;
    std::erase_if(floor_, [&](const FloorPatch &patch) { return !resolution_ || frame_ - patch.last_used > 4; });
    scan_floor_ = std::any_of(floor_.begin(), floor_.end(),
        [&](const FloorPatch &patch) { return !patch.last_scan || frame_ - patch.last_scan >= kFloorRefresh; });
}

bool ActorShadows::FloorFace::height_at(float x, float z, float &height) const {
    const float dx = x - a[0], dz = z - a[2];
    const float u = (dx * ac[1] - dz * ac[0]) * inverse_area;
    const float v = (ab[0] * dz - ab[1] * dx) * inverse_area;
    if (u < -0.001f || v < -0.001f || u + v > 1.001f) return false;
    height = a[1] + dx * slope[0] + dz * slope[1];
    return true;
}

void ActorShadows::collect_floor(const DrawCall &c) {
    if (!c.texture.enabled || !c.depth.test_enabled || !c.depth.write_enabled || c.vertices.size() < 3 ||
        (c.primitive != PrimitiveType::Triangles && c.primitive != PrimitiveType::TriangleStrip &&
            c.primitive != PrimitiveType::TriangleFan))
        return;
    std::array<FloorPatch *, 32> pending;
    unsigned count = 0;
    for (auto &patch : floor_) {
        if (patch.target != floor_target(c.target) || (!patch.last_scan && patch.last_used == frame_) ||
            (patch.last_scan && patch.last_scan != frame_ && frame_ - patch.last_scan < kFloorRefresh))
            continue;
        if (patch.last_scan != frame_) {
            patch.faces.clear();
            patch.last_scan = frame_;
        }
        if (patch.faces.size() < 256) pending[count++] = &patch;
    }
    if (!count) return;
    const auto n = c.indices.empty() ? c.vertices.size() : c.indices.size();
    Position first{}, before{}, previous{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto index = c.indices.empty() ? i : c.indices[i];
        if (index >= c.vertices.size()) return;
        auto point = relative_position(c, c.vertices[index]);
        for (unsigned j = 0; j < 3; ++j) point[j] += c.world[12 + j];
        if (!i) first = point;
        if (i >= 2 && (c.primitive != PrimitiveType::Triangles || i % 3 == 2)) {
            const auto &a = c.primitive == PrimitiveType::TriangleFan ? first : before;
            const auto &b = previous;
            const float min_x = std::min({a[0], b[0], point[0]}) - kPatchRadius,
                        max_x = std::max({a[0], b[0], point[0]}) + kPatchRadius;
            const float min_z = std::min({a[2], b[2], point[2]}) - kPatchRadius,
                        max_z = std::max({a[2], b[2], point[2]}) + kPatchRadius;
            const Point ab{b[0] - a[0], b[2] - a[2]}, ac{point[0] - a[0], point[2] - a[2]};
            const float area = ab[0] * ac[1] - ab[1] * ac[0];
            for (unsigned j = 0; j < count; ++j) {
                auto &patch = *pending[j];
                const auto &[x, y, z] = patch.center;
                if (x < min_x || x > max_x || z < min_z || z > max_z || patch.faces.size() >= 256 || std::abs(area) < 1)
                    continue;
                const Point slope{((b[1] - a[1]) * ac[1] - (point[1] - a[1]) * ab[1]) / area,
                    (ab[0] * (point[1] - a[1]) - ac[0] * (b[1] - a[1])) / area};
                const float distance = std::abs(a[1] + (x - a[0]) * slope[0] + (z - a[2]) * slope[1] - y);
                if (std::abs(slope[0]) + std::abs(slope[1]) < 1.4f && distance < 96)
                    patch.faces.push_back({a, ab, ac, slope, 1.0f / area});
            }
        }
        before = previous;
        previous = point;
    }
}

// Sample the surface under the actor. A hunter's leading foot can be more
// than 60 units away and already on the next incline while the body is not.
const ActorShadows::FloorPatch *ActorShadows::fit_floor(
    const DrawCall &decal, const Position &origin, Position &plane) {
    const float foot_y = decal.world[13] + plane[0];
    const float dx = decal.world[12] - origin[0], dz = decal.world[14] - origin[2];
    const bool foot_sprite = decal.primitive_count == 4 && plane[1] == 0 && plane[2] == 0;
    const bool grounded = foot_sprite && std::abs(foot_y - origin[1]) <= 8.f + std::hypot(dx, dz);
    const Position center{origin[0], grounded ? origin[1] : foot_y, origin[2]};
    const auto target = floor_target(decal.target);
    auto closest = floor_.size();
    float distance = kPatchRadius;
    for (std::size_t i = 0; i < floor_.size(); ++i) {
        const auto &patch = floor_[i];
        if (patch.target != target || std::abs(center[1] - patch.center[1]) > 80) continue;
        const float reach = std::max(std::abs(center[0] - patch.center[0]), std::abs(center[2] - patch.center[2]));
        if (reach >= distance || !patch.last_scan) continue;
        distance = reach;
        closest = i;
    }
    // Start the next scan before leaving this patch. New patches must see
    // the whole next frame, including the terrain submitted before the actor.
    const bool found = closest < floor_.size();
    if ((!found || distance > kPatchRadius * .65f || std::abs(center[1] - floor_[closest].center[1]) > 48) &&
        floor_.size() < actors_.size())
        floor_.push_back({center, target, frame_, 0, {}});

    const FloorPatch *receiver = nullptr;
    if (found) {
        auto &patch = floor_[closest];
        patch.last_used = frame_;
        if (patch.fit_slope(center, plane)) receiver = &patch;
    }
    // The game's grounded foot sprites sit four units above the collision
    // surface. Keep their clearance at the root across the entire stride.
    if (grounded && (dx != 0 || dz != 0)) plane[0] = origin[1] - decal.world[13] + 4.f + plane[1] * dx + plane[2] * dz;
    return receiver;
}

bool ActorShadows::FloorPatch::fit_slope(const Position &point, Position &plane) const {
    // Treads have gaps, and can lie well below the collision ramp. Sample a
    // world-aligned grid so an entire row cannot cross a step at once as the
    // actor moves. Fade the samples out at the edge of the footprint.
    constexpr float spacing = 42.f, radius = 3 * spacing;
    const float x0 = std::floor(point[0] / spacing) * spacing;
    const float z0 = std::floor(point[2] / spacing) * spacing;
    float weight = 0, x = 0, y = 0, z = 0, xx = 0, xz = 0, zz = 0, xy = 0, zy = 0;
    for (int j = -2; j <= 3; ++j) {
        for (int i = -2; i <= 3; ++i) {
            const float px = x0 + i * spacing, pz = z0 + j * spacing;
            const float dx = px - point[0], dz = pz - point[2];
            const float falloff = 1.f - (dx * dx + dz * dz) / (radius * radius);
            if (falloff <= 0) continue;
            constexpr float max_height = 120.f;
            float dy = max_height;
            for (const auto &face : faces) {
                float height;
                if (face.height_at(px, pz, height) && std::abs(height - point[1]) < std::abs(dy))
                    dy = height - point[1];
            }
            if (dy == max_height) continue;
            const float w = falloff * falloff;
            weight += w;
            x += w * dx;
            y += w * dy;
            z += w * dz;
            xx += w * dx * dx;
            xz += w * dx * dz;
            zz += w * dz * dz;
            xy += w * dx * dy;
            zy += w * dz * dy;
        }
    }
    // Fit the slopes by weighted least squares. Leave the game's plane intact
    // when the samples are sparse, collinear or on a different level.
    if (weight < 1.f) return false;
    xx -= x * x / weight;
    xz -= x * z / weight;
    zz -= z * z / weight;
    xy -= x * y / weight;
    zy -= z * y / weight;
    const float det = xx * zz - xz * xz;
    if (det < 1.f) return false;
    const float sx = (xy * zz - zy * xz) / det, sz = (zy * xx - xy * xz) / det;
    if (std::abs(sx) + std::abs(sz) >= 1.4f || std::abs(y - sx * x - sz * z) > 60.f * weight) return false;
    plane[1] = sx;
    plane[2] = sz;
    return true;
}

// Keep the fitted ramp at steps and gaps. Only bend parts of the mask
// that would sink into nearby terrain. Sample the already cached faces,
// never the depth buffer. Ignore unrelated floors above the receiver.
void ActorShadows::FloorPatch::conform(const Position &origin, Silhouette &shape) const {
    constexpr unsigned n = Silhouette::divisions;
    const float step = shape.extent() / n;
    const auto correction = [&](float u, float v) {
        Position p;
        for (unsigned i = 0; i < 3; ++i) p[i] = origin[i] + shape.corner[i] + shape.step_x[i] * u + shape.step_z[i] * v;
        float nearest = 48.f;
        for (const auto &face : faces) {
            float y;
            if (face.height_at(p[0], p[2], y) && std::abs(y - p[1]) < std::abs(nearest)) nearest = y - p[1];
        }
        return nearest == 48.f ? 0.f : std::max(0.f, nearest + 1.5f);
    };
    auto &lift = shape.lift;
    for (unsigned z = 0; z <= n; ++z) {
        for (unsigned x = 0; x <= n; ++x) {
            lift[z][x] = correction(shape.border() + x * step, shape.border() + z * step);
            shape.curved |= lift[z][x] > 0;
        }
    }
    // A ridge can cross the shared diagonal between two lower corners.
    for (unsigned z = 0; z < n; ++z) {
        for (unsigned x = 0; x < n; ++x) {
            const float middle = correction(shape.border() + (x + .5f) * step, shape.border() + (z + .5f) * step);
            const float missing = middle - .5f * (lift[z][x + 1] + lift[z + 1][x]);
            if (missing <= 0) continue;
            lift[z][x + 1] += missing;
            lift[z + 1][x] += missing;
            shape.curved = true;
        }
    }
}

// Use the same triangle diagonal for compatibility meshes and mask draws.
float ActorShadows::Silhouette::lift_at(float x, float z) const {
    if (!curved) return 0;
    const float scale = divisions / extent();
    const float u = std::clamp((x - border()) * scale, 0.f, float(divisions));
    const float v = std::clamp((z - border()) * scale, 0.f, float(divisions));
    const unsigned i = std::min(unsigned(u), divisions - 1), j = std::min(unsigned(v), divisions - 1);
    const float fx = u - i, fz = v - j;
    const float tr = lift[j][i + 1], bl = lift[j + 1][i];
    if (fx + fz <= 1.f) return lift[j][i] * (1.f - fx - fz) + tr * fx + bl * fz;
    return lift[j + 1][i + 1] * (fx + fz - 1.f) + tr * (1.f - fz) + bl * (1.f - fx);
}

void ActorShadows::collect(const DrawCall &c) {
    if (c.vertices.empty() || !c.depth.test_enabled || !c.depth.write_enabled ||
        (c.primitive != PrimitiveType::TriangleStrip && c.primitive != PrimitiveType::Triangles &&
            c.primitive != PrimitiveType::TriangleFan))
        return;
    const Position origin{c.world[12], c.world[13], c.world[14]};
    const auto matches = [&](const Actor &a) {
        return a.origin == origin && a.target.color_address == c.target.color_address && a.view == c.view;
    };
    auto end = actors_.begin() + count_;
    auto it = (count_ && matches(*(end - 1))) ? end - 1 : std::find_if(actors_.begin(), end, matches);
    if (it == end) {
        if (count_ == actors_.size()) return;
        ++count_;
        it->origin = origin;
        it->view = c.view;
        it->target = c.target;
        it->surface = floor_target(c.target);
        it->projection = c.projection;
        it->viewport = c.viewport;
        it->fog = c.fog;
        it->water = {};
        water_pending_ |= had_water_;
        it->direction = light_slope(c.lighting);
        it->minimum = {1e20f, 1e20f};
        it->maximum = {-1e20f, -1e20f};
        it->triangles.clear();
        it->drawn = it->incomplete = false;
    }
    Actor &a = *it;
    const auto n = c.indices.empty() ? c.vertices.size() : c.indices.size();
    if (a.incomplete || a.drawn || n < 3) return;
    const bool list = c.primitive == PrimitiveType::Triangles;
    const auto needed = list ? n / 3 : n - 2;
    if (needed > kActorTriangles - a.triangles.size() || needed > kFrameTriangles - total_) {
        a.incomplete = true;
        return;
    }
    Point first{}, previous{}, before{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto j = c.indices.empty() ? i : c.indices[i];
        if (j >= c.vertices.size()) {
            a.incomplete = true;
            return;
        }
        const auto v = relative_position(c, c.vertices[j]);
        const Point p{v[0] + a.direction[0] * v[1], v[2] + a.direction[1] * v[1]};
        if (!(std::abs(p[0]) < 8192 && std::abs(p[1]) < 8192)) {
            a.incomplete = true;
            return;
        }
        for (unsigned k = 0; k < 2; ++k) {
            a.minimum[k] = std::min(a.minimum[k], p[k]);
            a.maximum[k] = std::max(a.maximum[k], p[k]);
        }
        if (i == 0) first = p;
        if (i >= 2 && (!list || i % 3 == 2)) {
            a.triangles.push_back({c.primitive == PrimitiveType::TriangleFan ? first : before, previous, p});
            ++total_;
        }
        before = previous;
        previous = p;
    }
}

ActorShadows::Grid *ActorShadows::previous_grid(const Actor &actor) {
    Grid *match = nullptr;
    float best = 80.f * 80.f;
    for (std::size_t i = 0; i < grids_; ++i) {
        auto &g = previous_[i];
        if (g.surface != actor.surface || g.size <= 0) continue;
        float distance = 0;
        for (unsigned j = 0; j < 3; ++j) {
            const float d = actor.origin[j] - g.origin[j];
            distance += d * d;
        }
        if (distance < best) {
            best = distance;
            match = &g;
        }
    }
    return match;
}

// Blending two masks assumes that a texel covers the same part of the actor
// in both poses. Keep the previous grid while the silhouette fits.
void ActorShadows::stabilize(Actor &actor, bool water) {
    auto *match = previous_grid(actor);
    if (!match) {
        actor.water.fade = water ? kWaterFade : 0;
        return;
    }
    const unsigned fade = match->water.fade;
    actor.water.fade = water ? std::min(kWaterFade, fade + 1) : (fade ? fade - 1 : 0);
    const float prior = match->size;
    match->size = 0;
    static const bool enabled = [] {
        const char *value = std::getenv("MHP3RD_STABLE_SHADOWS");
        return !value || value[0] != '0';
    }();
    if (!enabled) return;
    if (prior > 2.f * actor.grid_size || actor.grid_size > 2.f * prior) return;
    if (actor.grid_size > prior)
        actor.grid_size *= 1.05f;
    else
        actor.grid_size = std::max(prior * .97f, std::min(prior, actor.grid_size * 1.15f));
    for (unsigned i = 0; i < 2; ++i) {
        const float lo = std::min(actor.minimum[i], actor.maximum[i] - actor.grid_size);
        actor.minimum[i] = std::clamp(match->minimum[i], lo, actor.minimum[i]);
    }
}

// Fill a small binary mask with the union of the posed triangles. Emit one
// quad per occupied run so overlapping pieces darken the ground only once.
// No scene replay, texture upload, attachment switch or GPU readback.
bool ActorShadows::project(
    Actor &a, const DrawCall &decal, const Position &ground, const FloorPatch *patch, bool water) {
    a.grid_size = std::max(a.maximum[0] - a.minimum[0], a.maximum[1] - a.minimum[1]);
    if (!(a.grid_size > 0.1f)) return false;
    stabilize(a, water);
    const float side = a.grid_size;
    const float cell = side / static_cast<float>(resolution_);
    const float denominator = 1.0f + ground[1] * a.direction[0] + ground[2] * a.direction[1];
    if (denominator < 0.35f) return false;
    auto &mask = silhouette_.mask;
    mask.fill({});
    for (const auto &tri : a.triangles) {
        Point v[3];
        for (unsigned k = 0; k < 3; ++k) v[k] = {(tri[k][0] - a.minimum[0]) / cell, (tri[k][1] - a.minimum[1]) / cell};
        const auto edge = [&](float x) {
            return std::clamp(static_cast<int>(std::ceil(x - 0.5f)), 0, static_cast<int>(resolution_));
        };
        const int top = edge(std::min({v[0][1], v[1][1], v[2][1]})),
                  bottom = edge(std::max({v[0][1], v[1][1], v[2][1]}));
        for (int y = top; y < bottom; ++y) {
            const float scan = y + 0.5f;
            float left = static_cast<float>(resolution_), right = 0;
            for (unsigned k = 0; k < 3; ++k) {
                const Point &p = v[k], &q = v[(k + 1) % 3];
                if ((p[1] > scan) == (q[1] > scan)) continue;
                const float x = p[0] + (scan - p[1]) / (q[1] - p[1]) * (q[0] - p[0]);
                left = std::min(left, x);
                right = std::max(right, x);
            }
            const int start = edge(left), end = edge(right);
            if (start < end) fill_span(mask[y], start, end);
        }
    }

    if (std::none_of(mask.begin(), mask.begin() + resolution_, [](const Row &row) { return row[0] || row[1]; }))
        return false;

    // Keep storage across actors/frames. Retain the game's target, projection,
    // viewport, depth comparison and fog; the new vertices are untextured.
    mesh_ = decal;
    mesh_.vertices.clear();
    mesh_.indices.clear();
    mesh_.raw_vertices = nullptr;
    mesh_.raw_count = 0;
    mesh_.bone_matrices = nullptr;
    mesh_.primitive = PrimitiveType::Triangles;
    const unsigned soft = water ? std::min(soft_edges_ + 1, 3u) : soft_edges_;
    mesh_.has_vertex_color = soft || use_mask_;
    mesh_.vertex_type = (3u << 7u) | (mesh_.has_vertex_color ? 7u << 2u : 0u);
    mesh_.texture.enabled = mesh_.alpha_test.enabled = mesh_.culling_enabled = false;
    const unsigned strength = std::min(104u, (decal.material_color >> 24u) / 2u);
    // Ease to 30% of the user's normal shadow strength over six game frames.
    const unsigned scale = 100 * kWaterFade - 70 * a.water.fade;
    mesh_.material_color = ((strength * opacity_ * scale + 5000 * kWaterFade) / (10000 * kWaterFade)) << 24u;
    mesh_.world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, a.origin[0], a.origin[1], a.origin[2], 1};
    const float offset = decal.world[13] - a.origin[1] + ground[0] + ground[1] * (a.origin[0] - decal.world[12]) +
        ground[2] * (a.origin[2] - decal.world[14]);
    const auto ground_position = [&](float px, float pz) -> Position {
        const float h = (offset + ground[1] * px + ground[2] * pz) / denominator;
        return {px - a.direction[0] * h, h, pz - a.direction[1] * h};
    };
    silhouette_.corner = ground_position(a.minimum[0], a.minimum[1]);
    // Use derivatives directly to preserve precision at sub-pixel grid spacings.
    const auto step = [&](float dx, float dz) -> Position {
        const float dh = (ground[1] * dx + ground[2] * dz) / denominator;
        return {dx - a.direction[0] * dh, dh, dz - a.direction[1] * dh};
    };
    silhouette_.step_x = step(cell, 0);
    silhouette_.step_z = step(0, cell);
    silhouette_.size = resolution_;
    silhouette_.soft = soft;
    silhouette_.opacity = mesh_.material_color >> 24u;
    silhouette_.curved = false;
    silhouette_.lift = {};
    if (patch) patch->conform(a.origin, silhouette_);
    blend(silhouette_, silhouette_, 0, mesh_.vertices, use_mask_ ? &coverage_ : nullptr);
    mesh_.primitive_count = static_cast<std::uint32_t>(mesh_.vertices.size());
    return !mesh_.vertices.empty();
}

// Hard edges cover whole cells. Soft edges run between the outermost
// transparent sample centers, just as on the CPU mesh.
void ActorShadows::quad(const Silhouette &a, const Silhouette &b, float t, std::vector<Vertex> &out) {
    out.clear();
    if (!a.size || a.size > kMaxResolution || a.soft > 3 || a.size != b.size || a.soft != b.soft) return;
    const float extent = a.extent(), origin = a.border();
    const unsigned n = a.curved || b.curved ? Silhouette::divisions : 1;
    const float step = extent / n;
    const auto vertex = [&](unsigned i, unsigned j) {
        Vertex result;
        const float u = i * step, v = j * step;
        for (unsigned k = 0; k < 3; ++k)
            result.position[k] = std::lerp(a.corner[k], b.corner[k], t) +
                std::lerp(a.step_x[k], b.step_x[k], t) * (u + origin) +
                std::lerp(a.step_z[k], b.step_z[k], t) * (v + origin);
        result.position[1] += std::lerp(a.lift[j][i], b.lift[j][i], t);
        result.texcoord = {u, v};
        // Opacity is supplied by the mask. Keep the CPU opaque-draw
        // optimization from disabling blending for the entire rectangle.
        result.color = 0;
        return result;
    };
    for (unsigned j = 0; j < n; ++j) {
        auto tl = vertex(0, j), bl = vertex(0, j + 1);
        for (unsigned i = 1; i <= n; ++i) {
            const auto tr = vertex(i, j), br = vertex(i, j + 1);
            out.insert(out.end(), {tl, bl, tr, tr, bl, br});
            tl = tr;
            bl = br;
        }
    }
}

void ActorShadows::blend(
    const Silhouette &a, const Silhouette &b, float t, std::vector<Vertex> &out, Coverage *coverage) {
    if (coverage) coverage->width = 0;
    out.clear();
    if (!a.size || a.size > kMaxResolution || a.size != b.size || a.soft != b.soft || a.soft > 3) return;
    const bool blending = &a != &b;
    Position corner{}, dx{}, dz{};
    for (unsigned i = 0; i < 3; ++i) {
        corner[i] = std::lerp(a.corner[i], b.corner[i], t);
        dx[i] = std::lerp(a.step_x[i], b.step_x[i], t);
        dz[i] = std::lerp(a.step_z[i], b.step_z[i], t);
    }
    const auto alpha = [](float opacity) { return static_cast<unsigned>(std::lround(opacity)) << 24u; };
    const std::array colors{0u, alpha(blending ? a.opacity * (1 - t) : a.opacity), alpha(b.opacity * t),
        alpha(std::lerp(float(a.opacity), float(b.opacity), t))};
    const auto vertex = [&](float x, float z, unsigned color) {
        Vertex v;
        for (unsigned i = 0; i < 3; ++i) v.position[i] = corner[i] + dx[i] * x + dz[i] * z;
        if (a.curved || b.curved) v.position[1] += std::lerp(a.lift_at(x, z), b.lift_at(x, z), t);
        v.color = color;
        return v;
    };
    // Two scanlines suffice for a soft outline. Medium and High use rolling
    // column and row sums so a wider filter does not rescan the footprint.
    const int size = static_cast<int>(a.size);
    const int radius = a.soft > 1 ? static_cast<int>(a.soft) - 1 : 0;
    const int border = a.soft ? radius + 1 : 0;
    const int width = size + 2 * border;
    const int samples = (2 * radius + 1) * (2 * radius + 1);
    if (coverage) {
        coverage->width = static_cast<unsigned>(width);
        quad(a, b, t, out);
    }
    using Line = std::array<unsigned, kMaxResolution + 6>;
    Line columns{}, lines[2]{};
    const auto update = [&](int z, bool add) {
        if (z < 0 || z >= size) return;
        for (int x = 0; x < size; ++x) {
            const auto bit = std::uint64_t{1} << (x % 64);
            const unsigned index =
                unsigned((a.mask[z][x / 64] & bit) != 0) | (unsigned(blending && (b.mask[z][x / 64] & bit)) << 1);
            const unsigned value = colors[index] >> 24u;
            if (add)
                columns[x + border] += value;
            else
                columns[x + border] -= value;
        }
    };
    for (int row = 0; row < width; ++row) {
        const int z = row - border;
        update(z - radius - 1, false);
        update(z + radius, true);
        auto &lower = lines[row % 2];
        unsigned sum = 0;
        for (int x = 0; x < width; ++x) {
            if (x + radius < width) sum += columns[x + radius];
            if (x > radius) sum -= columns[x - radius - 1];
            lower[x] = ((sum + samples / 2) / samples) << 24u;
        }
        if (coverage) {
            auto *dst = coverage->pixels.data() + row * coverage->stride();
            for (int x = 0; x < width; ++x) dst[x] = static_cast<std::uint8_t>(lower[x] >> 24u);
            std::fill(dst + width, dst + coverage->stride(), 0);
            continue;
        }
        if (a.soft && !row) continue;
        const auto &upper = a.soft ? lines[(row - 1) % 2] : lower;
        const float top = a.soft ? z - .5f : float(z);
        const auto emit = [&](int first, int end, int right) {
            if (first >= end || !(upper[first] || lower[first] || upper[right] || lower[right])) return;
            const float left = first - border + (a.soft ? .5f : 0.f);
            const float last = left + (end - first);
            const auto tl = vertex(left, top, upper[first]), bl = vertex(left, top + 1, lower[first]);
            const auto tr = vertex(last, top, upper[right]), br = vertex(last, top + 1, lower[right]);
            out.insert(out.end(), {tl, bl, tr, tr, bl, br});
        };
        // Merge constant spans. Only the transition to the next span needs
        // a separate quad with different left and right vertex alpha.
        for (int x = 0; x < width;) {
            int end = x + 1;
            while (end < width && upper[end] == upper[x] && lower[end] == lower[x]) ++end;
            // Do not merge a constant run across a bend in the receiver.
            const int last = a.soft ? end - 1 : end;
            int first = x;
            if (a.curved || b.curved) {
                for (unsigned i = 1; i < Silhouette::divisions; ++i) {
                    const int cut = int(std::round(i * a.extent() / Silhouette::divisions));
                    if (first < cut && cut < last) {
                        emit(first, cut, x);
                        first = cut;
                    }
                }
            }
            emit(first, last, x);
            if (a.soft && end < width) emit(end - 1, end, end);
            x = end;
        }
    }
}

// In shallow water the game omits the black foot decals. Each ripple
// includes a horizontal 25-vertex strip from a white 128x64 effect atlas.
// Its alpha and size animate independently of the actor's shadow.
void ActorShadows::ripple(const DrawCall &c) {
    if (c.vertex_type != 0x122u || c.primitive != PrimitiveType::TriangleStrip || c.primitive_count != 25 ||
        c.vertices.size() != 25 || !c.texture.enabled || c.texture.width != 128 || c.texture.height != 64 ||
        !c.blend.enabled || c.blend.equation || c.blend.source_factor != 2 || c.blend.destination_factor != 3 ||
        !c.depth.test_enabled || c.depth.write_enabled || c.lighting_enabled ||
        (c.material_color & 0xFFFFFFu) != 0xFFFFFFu)
        return;
    static const bool enabled = [] {
        const char *value = std::getenv("MHP3RD_WATER_SHADOWS");
        return !value || value[0] != '0';
    }();
    if (!enabled) return;
    for (const auto &v : c.vertices)
        if (!(std::abs(relative_position(c, v)[1]) < 1.f)) return;
    Actor *owner = nullptr;
    float best = 80.f * 80.f;
    for (std::size_t i = 0; i < count_; ++i) {
        auto &a = actors_[i];
        if (a.target.color_address != c.target.color_address || a.surface != floor_target(c.target) || a.view != c.view)
            continue;
        const float dx = a.origin[0] - c.world[12], dz = a.origin[2] - c.world[14];
        const float distance = dx * dx + dz * dz;
        if (distance < best && std::abs(a.origin[1] - c.world[13]) < 36.f) {
            best = distance;
            owner = &a;
        }
    }
    if (owner && !owner->drawn) {
        // Several effects may overlap. The lower ring is closest to the water.
        if (!owner->water.remaining || c.world[13] < owner->water.ripple_y) owner->water.ripple_y = c.world[13];
        owner->water.remaining = kRippleHold;
        water_pending_ = true;
    }
}

const DrawCall *ActorShadows::next_water_shadow(const RenderTarget &target) {
    if (!water_pending_ || !opacity_) return nullptr;
    water_pending_ = false;
    for (std::size_t i = 0; i < count_; ++i) {
        auto &a = actors_[i];
        if (a.drawn || a.incomplete) continue;
        if (a.target.color_address != target.color_address || a.surface != floor_target(target)) {
            water_pending_ = true;
            continue;
        }
        // Ripples disappear for several frames even at rest. Follow only
        // a matching actor, and let a real land decal win immediately.
        if (!a.water.remaining) {
            const auto *prior = previous_grid(a);
            if (!prior || prior->water.remaining <= 1) continue;
            a.water.remaining = prior->water.remaining - 1;
            a.water.ripple_y = prior->water.ripple_y;
        }
        DrawCall decal{};
        decal.view = a.view;
        decal.projection = a.projection;
        decal.viewport = a.viewport;
        decal.target = a.target;
        decal.fog = a.fog;
        decal.world[12] = a.origin[0];
        // The stream writes depth above the riverbed. In the captured
        // crossing the rings sit 9-10 units above that surface. Leave a
        // small clearance there, retaining normal foot height at the bank.
        decal.world[13] = std::max(a.origin[1] + 4.f, a.water.ripple_y - 7.f);
        decal.world[14] = a.origin[2];
        decal.primitive_count = 4;
        decal.blend = {true, 2, 3, 0};
        decal.depth = {true, false, 5};
        decal.material_color = 0xff000000u;
        Position plane{};
        const auto *patch = fit_floor(decal, a.origin, plane);
        if (!project(a, decal, plane, patch, true)) continue;
        a.drawn = true;
        water_pending_ = true;
        return &mesh_;
    }
    return nullptr;
}

const DrawCall *ActorShadows::prepare(const DrawCall &c) {
    has_contact_ = false;
    if (!resolution_ || c.through || c.clear_mode || std::abs(c.projection[11]) < 0.001f) return &c;
    if (((c.vertex_type >> 9u) & 3u) != 0u) {
        collect(c);
        return &c;
    }
    if (scan_floor_) collect_floor(c);
    Position plane{};
    if (!count_) return &c;
    if (!ground_plane(c, plane)) {
        ripple(c);
        return &c;
    }
    Actor *nearest = nullptr;
    // Hunters have two foot sprites. The paired six-vertex Palico strips
    // drift up to 23 units from the stationary root during idle animations.
    float radius = 20.f;
    if (c.primitive_count == 4) radius = 80.f;
    if (c.primitive_count == 6) radius = 32.f;
    float best = radius * radius;
    for (std::size_t i = 0; i < count_; ++i) {
        auto &a = actors_[i];
        if (a.target.color_address != c.target.color_address || a.view != c.view) continue;
        const float dx = a.origin[0] - c.world[12], dz = a.origin[2] - c.world[14], dy = a.origin[1] - c.world[13];
        const float distance = dx * dx + dz * dz;
        if (distance < best && std::abs(dy) < 512.0f) {
            nearest = &a;
            best = distance;
        }
    }
    if (!nearest || nearest->incomplete) return &c;
    if (!opacity_) return nullptr;
    const bool first = !nearest->drawn;
    if (first) {
        nearest->water.remaining = 0;
        const auto *patch = fit_floor(c, nearest->origin, plane);
        if (!project(*nearest, c, plane, patch)) return &c;
        nearest->drawn = true;
    }
    // Preserve both foot positions. Only keep faint, grounded, black decals,
    // never a second full-strength blob under a jumping actor.
    if (contact_enabled_ && !c.has_vertex_color && std::abs(c.world[13] - nearest->origin[1]) < 48.f) {
        const unsigned alpha = ((c.material_color >> 24u) * opacity_ + 300u) / 600u;
        if (alpha) {
            footprint_ = c;
            footprint_.material_color = alpha << 24u;
            has_contact_ = true;
        }
    }
    return first ? &mesh_ : nullptr;
}
} // namespace mhp3rd::gpu
