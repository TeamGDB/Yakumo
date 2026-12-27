// Checks for frame interpolation's backend-independent part: matching draws
// between two frames, telling a cut from motion, blending transforms, when to
// present and what each present shows, and how the frame rate steps down and
// back up. Needs no game data and no GPU.
//
//   mhp3rd_interpolation_tests
#include "gpu/frame_interpolation.hpp"
#include "gpu/frame_pacing.hpp"
#include "settings/settings.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

using namespace mhp3rd::gpu;
using namespace mhp3rd::gpu::interpolation;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
    std::printf("%s %s\n", condition ? "ok  " : "FAIL", what);
    if (!condition) ++failures;
}

bool near(float a, float b, float tolerance = 1e-3f) {
    return std::fabs(a - b) <= tolerance;
}

constexpr float kPi = 3.14159265358979f;
constexpr std::uint32_t kShown = 0x04000000u;

// A rotation about y by `degrees` followed by a translation.
Matrix transform(float degrees, float x, float y, float z) {
    const float c = std::cos(degrees * kPi / 180.0f);
    const float s = std::sin(degrees * kPi / 180.0f);
    Matrix m{};
    m[0] = c;
    m[2] = -s;
    m[5] = 1.0f;
    m[8] = s;
    m[10] = c;
    m[12] = x;
    m[13] = y;
    m[14] = z;
    m[15] = 1.0f;
    return m;
}

Matrix perspective() {
    Matrix m{};
    m[0] = 1.0f;
    m[5] = 1.8f;
    m[10] = -1.0f;
    m[11] = -1.0f;
    m[14] = -60.0f;
    return m;
}

// One 3D draw of mesh `mesh` placed at `x`, seen by a camera turned by
// `camera_degrees` about the point 400 units in front of it (the way the
// game's camera orbits the hunter) and moved sideways by `camera_x`. Only
// eye space (view times world) counts, so where the game keeps the camera's
// turn makes no difference.
DrawSummary draw(std::uint32_t mesh, float x, float camera_degrees = 0.0f, float camera_x = 0.0f) {
    DrawSummary summary{};
    summary.vertex_address = 0x09000000u + mesh * 0x100u;
    summary.vertex_type = 0x11Cu;
    summary.texture_address = 0x09800000u + mesh * 0x40u;
    summary.count = 36u;
    summary.primitive = PrimitiveType::Triangles;
    summary.target = kShown;
    summary.perspective = true;
    summary.world = transform(0.0f, x, 0.0f, -500.0f);
    // Orbit: into the pivot's frame, turn, back out; then the slide.
    const Matrix to_pivot = transform(0.0f, 0.0f, 0.0f, 400.0f);
    const Matrix from_pivot = transform(0.0f, -camera_x, 0.0f, -400.0f);
    summary.view = multiply(from_pivot, multiply(transform(camera_degrees, 0.0f, 0.0f, 0.0f), to_pivot));
    summary.projection = perspective();
    return summary;
}

std::vector<DrawSummary> scene(std::uint32_t meshes, float camera_degrees = 0.0f, float camera_x = 0.0f) {
    std::vector<DrawSummary> frame;
    for (std::uint32_t i = 0; i < meshes; ++i)
        frame.push_back(draw(i, static_cast<float>(i) * 10.0f, camera_degrees, camera_x));
    mark_eligible(frame, kShown);
    return frame;
}

void blending() {
    const Matrix a = transform(10.0f, 100.0f, 20.0f, -300.0f);
    const Matrix b = transform(16.0f, 104.0f, 20.0f, -310.0f);
    const Matrix start = blend_affine(a, b, 0.0f);
    const Matrix end = blend_affine(a, b, 1.0f);
    bool same = true;
    for (std::size_t i = 0; i < 16u; ++i) same = same && near(start[i], a[i]) && near(end[i], b[i]);
    check(same, "blend_affine gives the ends at 0 and 1");
    const Matrix half = blend_affine(a, b, 0.5f);
    check(near(rotation_angle_degrees(a, half), 3.0f, 0.01f), "halfway turns half the angle");
    check(near(half[12], 102.0f) && near(half[14], -305.0f), "halfway moves half the distance");
    float length = 0.0f;
    for (std::size_t row = 0; row < 3u; ++row) length += half[row] * half[row];
    check(near(std::sqrt(length), 1.0f), "a blended rotation keeps its scale");
    check(near(rotation_angle_degrees(transform(10.0f, 0, 0, 0), transform(100.0f, 0, 0, 0)), 90.0f, 0.01f),
        "rotation_angle_degrees measures a quarter turn");
    Matrix ortho{};
    ortho[0] = ortho[5] = ortho[10] = ortho[15] = 1.0f;
    check(is_orthographic(ortho) && !is_orthographic(perspective()), "orthographic projections are told apart");
}

float determinant(const Matrix &m) {
    return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) +
        m[8] * (m[1] * m[6] - m[5] * m[2]);
}

void turning() {
    const Matrix start = transform(0.0f, 10.0f, 20.0f, -300.0f);
    for (const float angle : {-179.0f, -120.0f, -61.0f, 61.0f, 120.0f, 179.0f, 180.0f}) {
        const Matrix end = transform(angle, 30.0f, 40.0f, -320.0f);
        for (const float t : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            const Matrix between = blend_affine(start, end, t);
            check(near(determinant(between), 1.0f), "a sharp turn preserves the model's volume and winding");
            check(near(rotation_angle_degrees(start, between), std::fabs(angle) * t, 0.02f),
                "a sharp turn advances at a constant angular rate");
            check(near(between[12], 10.0f + 20.0f * t) && near(between[13], 20.0f + 20.0f * t) &&
                    near(between[14], -300.0f - 20.0f * t),
                "turning still interpolates the model's position linearly");
        }
    }
    // Exact half-turns have no trigonometric rounding to keep opposing axes apart.
    for (const std::size_t axis : {0u, 1u, 2u}) {
        Matrix end = start;
        for (std::size_t c = 0; c < 3u; ++c) end[c * 5u] = c == axis ? 1.0f : -1.0f;
        const Matrix half = blend_affine(start, end, 0.5f);
        check(near(determinant(half), 1.0f), "an exact half-turn never collapses at its midpoint");
        check(
            near(rotation_angle_degrees(start, half), 90.0f, 0.01f), "an exact half-turn has a quarter-turn midpoint");
        for (std::size_t c = 0; c < 3u; ++c) {
            float length = 0.0f;
            for (std::size_t r = 0; r < 3u; ++r) length += half[c * 4u + r] * half[c * 4u + r];
            check(near(length, 1.0f), "every basis axis retains its length through a half-turn");
        }
    }
    Matrix end = transform(180.0f, 30.0f, 40.0f, -320.0f);
    for (std::size_t c = 0; c < 3u; ++c)
        for (std::size_t r = 0; r < 3u; ++r) end[c * 4u + r] *= static_cast<float>(c + 2u);
    const Matrix scaled = blend_affine(start, end, 0.5f);
    for (std::size_t c = 0; c < 3u; ++c) {
        float length = 0.0f;
        for (std::size_t r = 0; r < 3u; ++r) length += scaled[c * 4u + r] * scaled[c * 4u + r];
        check(near(std::sqrt(length), 1.5f + static_cast<float>(c) * 0.5f),
            "a sharp turn interpolates each scale axis without shrinking it");
    }
    check(near(determinant(scaled), 7.5f), "a scaled turn keeps the expected volume");
    const Matrix half_eye = blend_eye(start, transform(180.0f, 30.0f, 40.0f, -320.0f), {}, {}, 0.5f);
    check(near(determinant(half_eye), 1.0f), "eye-space interpolation also preserves a turning hunter's volume");
}

void turn_boundaries() {
    const Matrix identity = transform(0.0f, 0.0f, 0.0f, 0.0f);
    Matrix reversed = identity;
    reversed[0] = reversed[10] = -1.0f;
    check(near(determinant(blend_affine(identity, reversed, 0.5f, false)), 0.0f),
        "the legacy comparison path reproduces the collapsed half-turn");
    check(blend_affine(identity, reversed, 0.0f) == identity && blend_affine(identity, reversed, 1.0f) == reversed,
        "half-turn endpoints are exact");
    for (const float angle : {-59.0f, -6.0f, 0.0f, 6.0f, 59.0f}) {
        const Matrix after = transform(angle, 10.0f, 0.0f, 0.0f);
        check(blend_affine(identity, after, 0.25f) == blend_affine(identity, after, 0.25f, false),
            "small turns retain the original blend");
    }
    Matrix mirrored = identity;
    mirrored[0] = -1.0f;
    const Matrix mirrored_after = multiply(reversed, mirrored);
    check(near(determinant(blend_affine(mirrored, mirrored_after, 0.5f)), -1.0f),
        "a turning reflected model preserves its handedness");
    check(blend_affine(identity, mirrored, 0.5f) == blend_affine(identity, mirrored, 0.5f, false),
        "a handedness change retains the legacy blend");
    Matrix shear = reversed;
    shear[4] = 0.4f;
    check(blend_affine(identity, shear, 0.5f) == blend_affine(identity, shear, 0.5f, false),
        "a non-rotational shear change retains the legacy blend");
    Matrix flat = identity;
    flat[0] = 0.0f;
    const Matrix flat_after = multiply(reversed, flat);
    const Matrix flat_half = blend_affine(flat, flat_after, 0.5f);
    bool finite = true;
    for (const float value : flat_half) finite = finite && std::isfinite(value);
    check(finite, "a zero-length axis remains finite");
    check(flat_half == blend_affine(flat, flat_after, 0.5f, false), "a degenerate scale uses the legacy blend");
    Matrix dependent = identity;
    dependent[4] = 1.0f;
    dependent[5] = 0.0f;
    const Matrix dependent_after = multiply(reversed, dependent);
    check(blend_affine(dependent, dependent_after, 0.5f) == blend_affine(dependent, dependent_after, 0.5f, false),
        "a dependent basis keeps the legacy fallback");
    Matrix nonfinite = reversed;
    nonfinite[0] = std::numeric_limits<float>::infinity();
    const Matrix invalid = blend_affine(identity, nonfinite, 0.5f);
    check(!std::isfinite(invalid[0]), "an invalid endpoint is not treated as a valid rotation");
    const RigidMotion camera = rigid_motion(transform(15.0f, 0.0f, 0.0f, 0.0f));
    const Matrix end_eye = multiply(rigid_at(camera, 1.0f), reversed);
    const Matrix half_eye = blend_eye(identity, end_eye, camera, rigid_at(camera, 0.5f), 0.5f);
    check(near(determinant(half_eye), 1.0f), "a sharp model turn also works while the camera moves");
    check(near(determinant(blend_eye(identity, reversed, {}, {}, 0.5f, false)), 0.0f),
        "the legacy switch also reaches eye-space interpolation");
}

void replay_plans() {
    DrawSummary draw{};
    draw.view = transform(0, 0, 0, 0);
    draw.world = transform(0, 0, 0, -400);
    draw.projection = perspective();
    std::vector<DrawSummary> a(9, draw), b(9, draw);
    Matching pairs{};
    pairs.newer_of = {-1, 0, 1, -1, 2, 3, 4, -1, 5};
    a[7].eligible = true;
    a[4].projection[0] += 1;
    b[3].view[12] = 4;
    b[4].world[13] = 8;
    b[5].world[12] = 12;
    const auto camera = rigid_motion(transform(8, 3, 0, 0));
    ReplayPlan plan;
    for (bool cache : {true, false}) {
        for (float t : {0.25f, 0.5f, 0.75f}) {
            plan.begin(cache);
            check(plan.reusing() == (cache && t != 0.25f), "only later presents reuse the plan of this pair");
            const auto next = [&](std::uint32_t first, std::uint32_t count = 1u) {
                const auto step = plan.next(first, count, pairs, a, b, true);
                if (step.eye) {
                    const auto &from = a[step.member], &to = b[static_cast<std::size_t>(step.partner)];
                    const auto at = rigid_at(camera, t);
                    check(plan.eye_at(from, to, camera, at, t, true) ==
                            blend_eye(multiply(from.view, from.world), multiply(to.view, to.world), camera, at, t),
                        "prepared eye transforms preserve the current blend factor and camera");
                }
                return step;
            };
            auto step = next(0, 2);
            check(step.member == 1 && step.partner == 0 && step.world && step.projection && step.eye,
                "a joined group starts at its first matched draw");
            step = next(2);
            check(!step.world && !step.projection && !step.eye, "identical consecutive transforms are shared");
            step = next(3);
            check(step.partner < 0 && !step.follow, "an unmatched overlay stays in screen space");
            step = next(4);
            check(!step.eye && !step.world && step.projection, "a projection change after a HUD draw reuses the eye");
            step = next(5);
            check(step.eye && !step.world && step.projection, "a new view changes eye space only");
            step = next(6);
            check(step.eye && step.world && !step.projection, "the newer world matrix also affects lighting");
            check(next(7).follow, "unmatched scenery follows the camera");
            step = next(8);
            check(step.world && step.eye && step.projection, "camera-only motion invalidates the combined transform");
        }
    }

    plan.begin(true);
    check(plan.next(7, 1, pairs, a, b, true).follow, "a plan can be rebuilt after bypass");
    plan.clear();
    plan.begin(true);
    pairs.newer_of[7] = 5;
    const auto step = plan.next(7, 1, pairs, a, b, false);
    check(step.partner == 5 && !step.follow && step.eye, "a new frame pair cannot reuse an old partner");
    const auto eye = plan.eye_at(a[7], b[5], {}, {}, 0.5f, false);
    check(near(eye[12], 6), "without a camera the prepared eye follows the affine blend");
    plan.clear();
    plan.begin(true);
    b[5].world[12] = 80;
    const auto fresh = plan.eye_at(a[7], b[5], {}, {}, 0.5f, false);
    check(near(fresh[12], 40), "clearing a plan also discards its pose endpoints");
}

void animated_layers() {
    DrawSummary layer{};
    layer.eligible = true;
    layer.vertex_address = 32;
    layer.index_address = 64;
    layer.texture_address = 128;
    layer.count = 6;
    layer.view = transform(8, 25, -10, -400);
    layer.world = transform(0, 0, 4, 0);
    layer.projection = perspective();
    auto page = layer;
    page.texture_address += 16;
    Matching matches{};
    matches.newer_of = {Matching::kNoPartner};
    ReplayPlan plan;
    const auto probe = [&](const DrawSummary &candidate, bool guard = true) {
        plan.clear();
        plan.begin(true);
        return plan.next(0, 1, matches, {layer}, {candidate}, true, guard);
    };
    const auto step = probe(page);
    check(step.texture_swap && step.partner == 0 && step.eye && !step.follow,
        "an animated static layer borrows only the next transform when its texture changes");
    // A small residual in the estimated camera must not separate two
    // overlapping surfaces that share exactly the same view in both frames.
    const auto residual = rigid_motion(transform(0, 0, 0, 0.001f));
    const auto fixed = multiply(layer.view, layer.world);
    for (float t : {0.25f, 0.5f, 0.75f}) {
        plan.begin(true);
        const auto cached = plan.next(0, 1, matches, {layer}, {page}, true);
        check(cached.texture_swap && plan.eye_at(layer, page, residual, rigid_at(residual, t), t, true) == fixed,
            "a texture swap preserves identical depth throughout a cached replay");
    }
    check(probe(page, false).follow, "the texture guard can be disabled independently");
    auto changed = page;
    changed.world[12] += 1;
    check(probe(changed).follow, "moving instances cannot borrow another mesh transform");
    changed = page;
    changed.skinned = true;
    check(probe(changed).follow, "animated character geometry stays on the pose path");
    changed = page;
    changed.eligible = false;
    check(probe(changed).follow, "a different target cannot supply a transform");
    changed = page;
    ++changed.index_address;
    check(probe(changed).follow && probe(layer).follow, "a different mesh or unchanged texture stays unmatched");
    matches.newer_of[0] = Matching::kFollowCamera;
    check(probe(page).follow, "an explicit motion rejection cannot be overturned by a texture swap");

    matches.newer_of = {Matching::kNoPartner, 1};
    plan.begin(false);
    const auto grouped = plan.next(0, 2, matches, {layer, layer}, {page, layer}, true);
    check(grouped.member == 1 && grouped.partner == 1 && !grouped.texture_swap,
        "an exact match later in the group takes priority over an animated layer");
    plan.begin(false);
    const auto disabled = plan.next(0, 1, matches, {layer}, {page}, false);
    check(disabled.partner < 0 && !disabled.texture_swap && !disabled.follow,
        "disabling unmatched motion also disables transform borrowing");

    matches.newer_of = {1, Matching::kNoPartner};
    page.view[12] += 3;
    plan.clear();
    plan.begin(false);
    const std::vector<DrawSummary> a{layer, layer}, b{layer, layer, page};
    const auto anchor = plan.next(0, 1, matches, a, b, true);
    const auto shifted = plan.next(1, 1, matches, a, b, true);
    check(anchor.partner == 1 && shifted.partner == 2 && shifted.texture_swap && shifted.eye,
        "an earlier insertion shifts the texture candidate while the camera moves");
    plan.begin(false);
    (void)plan.next(0, 1, matches, a, b, true);
    check(plan.next(1, 1, matches, a, a, true).follow, "a missing next layer stays unmatched");
}

void rigid() {
    // A camera orbiting a point 400 units ahead by 24 degrees and sliding up
    // 5 units along the axis.
    const Matrix to_pivot = transform(0.0f, 0.0f, 0.0f, 400.0f);
    const Matrix from_pivot = transform(0.0f, 0.0f, 5.0f, -400.0f);
    const Matrix orbit = multiply(from_pivot, multiply(transform(24.0f, 0.0f, 0.0f, 0.0f), to_pivot));
    const RigidMotion motion = rigid_motion(orbit);
    check(motion.valid && near(motion.angle * 180.0f / kPi, 24.0f, 0.01f), "the orbit's turn is found");
    check(near(motion.centre[0], 0.0f, 0.05f) && near(motion.centre[2], -400.0f, 0.05f) && near(motion.slide[1], 5.0f),
        "its centre is the orbited point and the slide runs along the axis");
    const Matrix whole = rigid_at(motion, 1.0f);
    bool same = true;
    for (std::size_t i = 0; i < 16u; ++i) same = same && near(whole[i], orbit[i], 1e-2f);
    check(same, "all the way is the motion itself");
    // A distant point stays on its arc about the centre halfway.
    const Matrix half = rigid_at(motion, 0.5f);
    const float px = 0.0f, pz = -3000.0f;
    const float hx = half[0] * px + half[8] * pz + half[12];
    const float hz = half[2] * px + half[10] * pz + half[14];
    const float radius = std::sqrt(hx * hx + (hz + 400.0f) * (hz + 400.0f));
    check(near(radius, 2600.0f, 0.5f), "halfway, a point 2600 units from the centre stays 2600 from it");
    Matrix inverse{};
    check(affine_inverse(orbit, inverse), "an affine transform has an inverse");
    const Matrix product = multiply(orbit, inverse);
    bool identity = true;
    for (std::size_t i = 0; i < 16u; ++i) identity = identity && near(product[i], (i % 5u == 0u) ? 1.0f : 0.0f, 1e-3f);
    check(identity, "times its inverse it is the identity");

    // Scenery that stands still follows the orbit; the followed character,
    // fixed in eye space, stays where it is.
    const Matrix rock = transform(0.0f, 900.0f, 0.0f, -2500.0f);
    const Matrix rock_after = multiply(orbit, rock);
    const Matrix rock_half = blend_eye(rock, rock_after, motion, half, 0.5f);
    const Matrix expected = multiply(half, rock);
    bool follows = true;
    for (std::size_t i = 0; i < 16u; ++i) follows = follows && near(rock_half[i], expected[i], 0.05f);
    check(follows, "still scenery moves along the orbit's arc");
    const Matrix hunter = transform(10.0f, 0.0f, -20.0f, -400.0f);
    const Matrix hunter_half = blend_eye(hunter, hunter, motion, half, 0.5f);
    check(hunter_half == hunter, "the character the camera follows does not move on screen");
    // A character walking 6 units while the camera orbits.
    const Matrix walker = transform(0.0f, 30.0f, 0.0f, -380.0f);
    const Matrix walker_after = multiply(orbit, transform(0.0f, 36.0f, 0.0f, -380.0f));
    const Matrix walker_half = blend_eye(walker, walker_after, motion, half, 0.5f);
    const Matrix walker_expected = multiply(half, transform(0.0f, 33.0f, 0.0f, -380.0f));
    bool walks = true;
    for (std::size_t i = 12u; i < 15u; ++i) walks = walks && near(walker_half[i], walker_expected[i], 0.2f);
    check(walks, "a moving character is halfway along its own path, seen from halfway along the orbit");
}

void skinned_turn_guard() {
    for (const float camera_angle : {0.0f, 24.0f}) {
        for (const float angle : {-180.0f, -121.0f, -119.0f, 0.0f, 119.0f, 121.0f, 180.0f}) {
            std::vector<DrawSummary> older = scene(40u);
            std::vector<DrawSummary> newer = scene(40u, camera_angle);
            DrawSummary before = draw(90u, 0.0f);
            DrawSummary after = draw(90u, 0.0f, camera_angle);
            before.skinned = after.skinned = true;
            after.world = multiply(after.world, transform(angle, 0.0f, 0.0f, 0.0f));
            older.push_back(before);
            newer.push_back(after);
            mark_eligible(older, kShown);
            mark_eligible(newer, kShown);
            Matcher matcher;
            const Matching &matched = matcher.match(older, newer, {});
            const bool abrupt = std::fabs(angle) > 120.0f;
            check(matched.newer_of[40] == (abrupt ? Matching::kFollowCamera : 40),
                "abrupt skinned turns hold the original mesh while smaller turns still blend");
            check(matched.rejected_turns == (abrupt ? 1u : 0u) && matched.cut == nullptr,
                "a skinned basis flip does not stop interpolation of the rest of the scene");
            check(matched.newer_of[0] == 0 && matched.rejected == 0u,
                "camera motion and scenery are preserved by the skinned turn guard");
            CutThresholds legacy{};
            legacy.max_skinned_angle_degrees = 0.0f;
            Matcher original;
            check(original.match(older, newer, legacy).newer_of[40] == 40,
                "disabling the skinned turn guard restores the original match");
            CutThresholds no_distance{};
            no_distance.max_own_motion = 0.0f;
            Matcher rotation_only;
            check(
                rotation_only.match(older, newer, no_distance).newer_of[40] == (abrupt ? Matching::kFollowCamera : 40),
                "the angular guard works independently of the translation guard");
            newer[40].skinned = older[40].skinned = false;
            Matcher rigid_object;
            check(rigid_object.match(older, newer, {}).newer_of[40] == 40,
                "unskinned rigid meshes keep their rotation interpolation");
        }
    }
    std::vector<DrawSummary> older = scene(40u), newer = scene(40u, 24.0f);
    older[3].skinned = newer[3].skinned = true;
    Matcher camera_only;
    check(camera_only.match(older, newer, {}).rejected_turns == 0u,
        "camera rotation by itself never triggers the skin turn guard");
}

void fast_skinned_motion() {
    // Amatsu's opening shot: the camera travels about 113 units while the
    // actor moves just past the 120-unit instance guard in the other direction.
    auto older = scene(40u);
    auto newer = scene(40u, 0.0f, 113.0f);
    for (std::uint32_t i = 0; i < 12u; ++i) {
        auto a = draw(100u + i, 0.0f);
        auto b = draw(100u + i, 124.0f, 0.0f, 113.0f);
        a.skinned = b.skinned = true;
        a.eligible = b.eligible = true;
        older.push_back(a);
        newer.push_back(b);
    }
    Matcher matcher;
    const auto &moving = matcher.match(older, newer, {});
    check(near(moving.camera_distance, 113.0f) && !moving.cut,
        "an actor with the same turn as scenery does not supply camera translation");
    check(moving.fast_skin_pairs == 12u && moving.rejected == 0u && moving.newer_of[40] == 40 &&
            moving.newer_of.back() == 51,
        "a fast skinned actor keeps interpolating across the instance guard");
    CutThresholds legacy{};
    legacy.coherent_skin_motion = false;
    check(matcher.match(older, newer, legacy).fast_skin_pairs == 0u, "legacy mode disables the extra travel");
    // Per-frame travel observed during Sand Barioth combat, plus both
    // sides of the limit. The camera moves independently by 113 units.
    for (const float travel : {180.0f, 182.0f, 189.0f, 195.0f, 200.0f, 200.25f, 301.0f, 351.0f}) {
        for (std::size_t i = 40; i < older.size(); ++i) newer[i].world[12] = travel;
        const auto &step = matcher.match(older, newer, {});
        const bool kept = travel <= 200.0f;
        check(step.extended_skin_pairs == (kept && travel > 180.0f ? 12u : 0u),
            "the trace counts only parts kept above the previous limit");
        check(!step.cut && step.fast_skin_pairs == (kept ? 12u : 0u) && step.rejected == (kept ? 0u : 12u) &&
                step.newer_of[40] == (kept ? 40 : Matching::kFollowCamera),
            "only coherent motion up to 200 units survives the distance guard");
    }
    for (std::size_t i = 40; i < older.size(); ++i) newer[i].world[12] = 195.0f;
    CutThresholds previous{};
    previous.max_coherent_skin_motion = 180.0f;
    check(matcher.match(older, newer, previous).rejected == 12u, "the previous limit holds the 195-unit step");
    // A cached root decision cannot hide a local turn or leak past it.
    const auto original = newer[40].world;
    newer[40].world = newer[41].world = multiply(original, transform(180.0f, 0.0f, 0.0f, 0.0f));
    const auto &turned = matcher.match(older, newer, {});
    check(turned.rejected_turns == 2u && turned.fast_skin_pairs == 10u &&
            turned.newer_of[41] == Matching::kFollowCamera && turned.newer_of[42] == 42,
        "an abrupt turn holds its entire root without freezing the next one");
    newer[40].world = newer[41].world = original;
    newer[40].eligible = false;
    const auto &gap = matcher.match(older, newer, {});
    check(gap.newer_of[40] == Matching::kNoPartner && gap.fast_skin_pairs == 11u,
        "a missing part keeps its own fallback and does not break the following run");
    newer[40].eligible = true;
    newer.back().world[12] += 1.0f;
    const auto &split = matcher.match(older, newer, {});
    check(split.newer_of[50] == 50 && split.newer_of.back() == Matching::kFollowCamera,
        "one pose moving independently does not inherit the previous root's motion");
    for (std::size_t i = 40; i < older.size(); ++i) newer[i].world[12] = 700.0f;
    check(matcher.match(older, newer, {}).rejected == 12u, "even a whole model cannot interpolate a teleport");
    for (std::size_t i = 40; i < older.size(); ++i) {
        newer[i].world[12] = 195.0f;
        older[i].vertex_address = older[40].vertex_address;
        newer[i].vertex_address = newer[40].vertex_address;
        older[i].texture_address = older[40].texture_address;
        newer[i].texture_address = newer[40].texture_address;
    }
    check(matcher.match(older, newer, {}).rejected_shared == 12u, "duplicate instances keep the ordinary motion guard");
}

void skinned_pose_guard() {
    DrawCall call{};
    call.vertex_type = 1u << 9u;
    call.primitive = PrimitiveType::Triangles;
    call.primitive_count = 3u;
    call.vertex_address = 0x09100000u;
    call.target.color_address = kShown;
    call.world = transform(0.0f, 0.0f, 0.0f, -500.0f);
    call.view = transform(0.0f, 0.0f, 0.0f, 0.0f);
    call.projection = perspective();
    call.vertices.resize(3u);
    call.vertices[0].position = {-10.0f, 0.0f, 0.0f, 1.0f};
    call.vertices[1].position = {10.0f, 0.0f, 0.0f, 1.0f};
    call.vertices[2].position = {0.0f, 6.0f, 0.0f, 1.0f};
    check(!summarize(call).skin_position_valid, "default summary does not measure experimental skin positions");
    const auto base = summarize(call, false, true);
    check(base.skin_position_valid && near(base.skin_position[0], 0.0f) && near(base.skin_position[1], 2.0f) &&
            near(base.skin_position[2], -500.0f),
        "decoded skinned centroid is measured in eye space");
    call.indices = {1u, 1u, 2u};
    check(near(summarize(call, false, true).skin_position[0], 20.0f / 3.0f),
        "indexed skin positions use the vertices actually drawn");
    call.indices = {99u};
    check(!summarize(call, false, true).skin_position_valid, "an invalid index has no usable skin position");
    call.indices.clear();
    call.vertices[0].position[0] = std::numeric_limits<float>::infinity();
    check(!summarize(call, false, true).skin_position_valid, "nonfinite skin positions are not matched as valid poses");
    call.vertices[0].position[0] = -10.0f;
    call.through = true;
    check(!summarize(call, false, true).skin_position_valid, "screen-space geometry is not measured as a skinned pose");
    call.through = false;
    call.vertex_type = 0u;
    check(!summarize(call, false, true).skin_position_valid, "rigid geometry does not acquire a skin position");
    call.vertex_type = 1u << 9u;
    std::uint8_t raw{};
    call.raw_vertices = &raw;
    check(!summarize(call, false, true).skin_position_valid, "raw GPU skinning keeps its existing interpolation path");
    call.raw_vertices = nullptr;
    call.vertices.clear();
    check(!summarize(call, false, true).skin_position_valid, "an empty skin has no centroid");

    for (const float camera_angle : {0.0f, 24.0f}) {
        for (const float distance : {0.0f, 119.0f, 121.0f, 1100.0f}) {
            auto older = scene(40u), newer = scene(40u, camera_angle);
            auto from = base, to = base;
            to.view = draw(90u, 0.0f, camera_angle).view;
            // Skinning moves vertices while the root transform stays fixed.
            const Matrix camera = multiply(to.view, transform(0.0f, 0.0f, 0.0f, 0.0f));
            for (std::size_t row = 0; row < 3u; ++row)
                to.skin_position[row] =
                    camera[row] * distance + camera[4u + row] * 2.0f - camera[8u + row] * 500.0f + camera[12u + row];
            older.push_back(from);
            newer.push_back(to);
            mark_eligible(older, kShown);
            mark_eligible(newer, kShown);
            CutThresholds opt_in{};
            opt_in.max_skinned_pose_motion = 120.0f;
            Matcher candidate;
            const auto &matched = candidate.match(older, newer, opt_in);
            const bool jump = distance > 120.0f;
            check(matched.newer_of[40] == (jump ? Matching::kFollowCamera : 40) &&
                    matched.rejected_poses == (jump ? 1u : 0u),
                "the pose guard holds a centroid jump hidden in CPU skinning after camera compensation");
            check(
                near(matched.max_skinned_motion, distance, 0.02f) && matched.cut == nullptr && matched.newer_of[0] == 0,
                "skin motion is measured independently and does not cut the rest of the scene");
            Matcher default_matcher;
            check(default_matcher.match(older, newer, {}).newer_of[40] == 40,
                "the experimental pose guard is disabled by default");
            newer[40].skin_position_valid = false;
            Matcher missing;
            check(missing.match(older, newer, opt_in).newer_of[40] == 40,
                "missing decoded positions retain root-transform matching");
            opt_in.max_own_motion = opt_in.max_skinned_angle_degrees = 0.0f;
            newer[40].skin_position_valid = true;
            Matcher independent;
            check(independent.match(older, newer, opt_in).newer_of[40] == (jump ? Matching::kFollowCamera : 40),
                "the experimental pose guard can run without the root guards");
        }
    }
}

void guards() {
    // The brazier fire in the gathering hall steps its offset by a quarter
    // of the texture each game frame; water scrolls by 0.004.
    check(near(blend_offset(0.25f, 0.5f, 0.5f), 0.25f), "a flipbook's step to its next cell is held");
    check(near(blend_offset(0.75f, 0.0f, 0.33f), 0.75f), "and so is its wrap back to the first");
    check(near(blend_offset(0.1024f, 0.1063f, 0.5f), 0.10435f, 1e-5f), "a scrolling texture blends");
    check(near(blend_offset(-1.7692f, -1.82477f, 0.5f), -1.796985f, 1e-4f), "so does a fast scroll of 0.056");
    check(near(blend_offset(0.25f, 0.5f, 0.5f, 0.5f), 0.375f), "with the old limit the flipbook step blended");

    // Two instances of one mesh swap their drawing order: pairing them in
    // order would blend each towards the other.
    const CutThresholds thresholds{};
    Matcher matcher;
    std::vector<DrawSummary> older = scene(40u);
    std::vector<DrawSummary> newer = scene(40u);
    DrawSummary left = draw(90u, -300.0f), right = draw(90u, 300.0f);
    older.push_back(left);
    older.push_back(right);
    newer.push_back(right);
    newer.push_back(left);
    mark_eligible(older, kShown);
    mark_eligible(newer, kShown);
    const Matching &swapped = matcher.match(older, newer, thresholds);
    check(swapped.newer_of[40] == 41 && swapped.newer_of[41] == 40 && swapped.rejected == 0u && swapped.repaired == 2u,
        "swapped instances pair with themselves, by where they are");
    check(swapped.cut == nullptr, "the rest of the frame still blends");

    CutThresholds in_order = thresholds;
    in_order.nearest_instances = false;
    Matcher ordered;
    const Matching &swapped_in_order = ordered.match(older, newer, in_order);
    check(swapped_in_order.rejected == 2u && swapped_in_order.rejected_shared == 2u &&
            swapped_in_order.newer_of[40] == Matching::kFollowCamera &&
            swapped_in_order.newer_of[41] == Matching::kFollowCamera && swapped_in_order.repaired == 0u,
        "paired in drawing order, swapped instances 600 units apart are not blended into each other");

    // Issue #168: the hot spring's glints are one mesh drawn once per glint,
    // and a new glint is drawn first. In drawing order each glint would pair
    // with the one before it, 60 units away, close enough to pass the motion
    // guard: every frame in between drew it halfway there, away from its place.
    std::vector<DrawSummary> glints_before = scene(40u), glints_after = scene(40u);
    glints_before.push_back(draw(92u, 0.0f));
    glints_before.push_back(draw(92u, 60.0f));
    glints_after.push_back(draw(92u, -60.0f)); // the new one
    glints_after.push_back(draw(92u, 0.0f));
    glints_after.push_back(draw(92u, 60.0f));
    mark_eligible(glints_before, kShown);
    mark_eligible(glints_after, kShown);
    Matcher sparkling;
    const Matching &glints = sparkling.match(glints_before, glints_after, thresholds);
    check(glints.newer_of[40] == 41 && glints.newer_of[41] == 42 && glints.rejected == 0u,
        "a new instance drawn first does not pull the others towards it");
    Matcher sparkling_in_order;
    const Matching &glints_in_order = sparkling_in_order.match(glints_before, glints_after, in_order);
    check(glints_in_order.newer_of[40] == 40 && glints_in_order.newer_of[41] == 41 && glints_in_order.rejected == 0u,
        "in drawing order each would be blended 60 units towards another");

    // Instances of a mesh drawn many times keep drawing order.
    CutThresholds few = thresholds;
    few.max_nearest_instances = 1u;
    Matcher limited;
    check(limited.match(older, newer, few).repaired == 0u, "past the instance limit drawing order is kept");

    // A character walking 20 units a frame while the camera turns keeps its pair.
    std::vector<DrawSummary> before = scene(40u, 0.0f), after = scene(40u, 5.0f);
    DrawSummary walker = draw(91u, 0.0f, 0.0f), walked = draw(91u, 20.0f, 5.0f);
    before.push_back(walker);
    after.push_back(walked);
    mark_eligible(before, kShown);
    mark_eligible(after, kShown);
    Matcher turning;
    const Matching &walking = turning.match(before, after, thresholds);
    check(walking.rejected == 0u && walking.newer_of[40] == 40, "a character's own walk during a turn is kept");
    check(near(walking.max_own_motion, 20.0f, 0.5f), "and measured apart from the camera's turn");

    CutThresholds off = thresholds;
    off.max_own_motion = 0.0f;
    Matcher unguarded;
    check(unguarded.match(older, newer, off).rejected == 0u, "with the guard off every pair is kept, as before");
}

void camera_translation_consensus() {
    // All the draws turn together. Only one rigid object moves independently.
    // Move it through every position so the test cannot depend on how the
    // standard library partitions equal turns.
    const auto older = scene(25);
    for (const float turn : {0.0f, 4.0f}) {
        for (const float slide : {0.0f, 135.0f}) {
            const auto background = scene(25, turn, slide);
            bool stable = true;
            for (std::size_t i = 0; i < older.size(); ++i) {
                auto newer = background;
                newer[i].world[12 + i % 3] += 130.0f;
                Matcher matcher;
                const auto &match = matcher.match(older, newer, {});
                const auto &expected = background.front().view;
                stable &= match.camera_found && !match.cut && match.rejected == 1 &&
                    match.newer_of[i] == Matching::kFollowCamera;
                for (std::size_t axis = 12; axis < 15; ++axis)
                    stable &= near(match.camera[axis], expected[axis], 0.01f);
            }
            check(stable, "a moving rigid object cannot displace the scenery on equal camera turns");
        }
    }

    // Translation alone cannot distinguish opposite turns. With no
    // majority, the last unmatched vote must not win over the median turn.
    Matcher matcher;
    auto before = scene(5);
    auto after = before;
    for (std::size_t i = 0; i < after.size(); ++i) after[i].view = transform(static_cast<float>(i * 3), 0, 0, 0);
    check(
        near(matcher.match(before, after, {}).camera_angle_degrees, 6, .01f), "a split sample retains the median turn");

    // A small spread in an otherwise coherent translation is rounding,
    // while two different outliers cannot supply the camera.
    after = scene(5, 0, 40);
    after[0].world[12] += 270;
    after[1].world[13] += 160;
    after[2].world[14] += .02f;
    after[3].world[14] -= .02f;
    const auto &moving = matcher.match(before, after, {});
    check(near(moving.camera_distance, 40, .01f) && moving.rejected == 2 && !moving.cut,
        "rounding differences preserve the common translation");

    CutThresholds legacy{};
    legacy.camera_consensus = false;
    after = scene(5, 3);
    check(near(matcher.match(before, after, legacy).camera_angle_degrees, 3, .01f),
        "the comparison mode still follows uniform camera motion");
}

void matching() {
    const CutThresholds thresholds{};
    Matcher matcher;

    const std::vector<DrawSummary> still = scene(100u);
    const Matching &same = matcher.match(still, still, thresholds);
    check(same.matched == 100u && same.cut == nullptr, "a still scene matches every draw and is no cut");

    const Matching &walking = matcher.match(scene(100u, 0.0f, 0.0f), scene(100u, 1.5f, 8.0f), thresholds);
    check(walking.matched == 100u && walking.cut == nullptr, "a camera turning 1.5 degrees and moving 8 units blends");
    // Orbiting 1.5 degrees at 400 units moves the eye 10.5 units sideways;
    // the slide takes 8 of them back.
    check(near(walking.camera_angle_degrees, 1.5f, 0.01f) && near(walking.camera_distance, 2.47f, 0.05f),
        "the camera's turn and the eye's own move are measured, in eye space");
    const Matching &orbit = matcher.match(scene(100u, 0.0f), scene(100u, 7.0f), thresholds);
    check(orbit.cut == nullptr && near(orbit.camera_distance, 48.8f, 0.5f),
        "a 7 degree orbit at 400 units moves the eye 49 units, however far the scenery swings");

    const Matching &turned = matcher.match(scene(100u), scene(100u, 40.0f), thresholds);
    check(turned.cut != nullptr && std::strcmp(turned.cut, "camera turned") == 0, "a 40 degree turn is a cut");

    Matcher fresh_matcher;
    const Matching &moved = fresh_matcher.match(scene(100u), scene(100u, 0.0f, 300.0f), thresholds);
    check(moved.cut != nullptr && std::strcmp(moved.cut, "camera moved") == 0, "a 300 unit jump is a cut");

    std::vector<DrawSummary> other = scene(100u);
    for (std::size_t i = 0; i < 60u; ++i) other[i].vertex_address += 0x00100000u;
    const Matching &replaced = matcher.match(scene(100u), other, thresholds);
    check(replaced.matched == 40u && replaced.cut != nullptr && std::strcmp(replaced.cut, "few draws match") == 0,
        "a frame with most draws new is a cut");

    // Instances of one mesh pair up in drawing order.
    std::vector<DrawSummary> older{draw(7u, 0.0f), draw(7u, 50.0f), draw(7u, 100.0f)};
    std::vector<DrawSummary> newer{draw(7u, 1.0f), draw(7u, 51.0f)};
    mark_eligible(older, kShown);
    mark_eligible(newer, kShown);
    const Matching &instances = matcher.match(older, newer, thresholds);
    check(instances.newer_of[0] == 0 && instances.newer_of[1] == 1 && instances.newer_of[2] == -1,
        "instances pair in order and an extra one stays unmatched");

    // Only perspective draws into the shown framebuffer take part.
    std::vector<DrawSummary> mixed{draw(1u, 0.0f), draw(2u, 0.0f), draw(3u, 0.0f)};
    mixed[1].target = 0x04100000u; // render to texture
    mixed[2].perspective = false;  // 2D, orthographic or a clear
    mark_eligible(mixed, kShown);
    const Matching &eligible = matcher.match(mixed, mixed, thresholds);
    check(eligible.eligible_older == 1u && eligible.matched == 1u && eligible.newer_of[1] == -1 &&
            eligible.newer_of[2] == -1,
        "draws into other framebuffers and 2D draws are never matched");

    std::vector<DrawSummary> flat{draw(1u, 0.0f)};
    flat[0].perspective = false;
    mark_eligible(flat, kShown);
    const Matching &nothing = matcher.match(flat, flat, thresholds);
    check(nothing.cut != nullptr && std::strcmp(nothing.cut, "nothing to blend") == 0,
        "a frame without 3D draws, like a loading screen, is not blended");
}

// A fast analog turn keeps the camera turning by about the same angle each
// frame; a cut jumps from slow motion. Issue #39: 720 degrees a second is 24
// a frame in yaw alone, more on a diagonal.
void continuous_motion() {
    const CutThresholds thresholds{};
    Matcher matcher;
    float angle = 0.0f;
    const float steps[] = {20.0f, 26.0f, 34.0f, 36.0f, 36.0f};
    bool blended = true;
    for (const float step : steps) {
        const Matching &turn = matcher.match(scene(50u, angle), scene(50u, angle + step), thresholds);
        blended = blended && turn.cut == nullptr;
        angle += step;
    }
    check(blended, "a turn speeding up to 36 degrees a frame keeps blending");
    const Matching &more = matcher.match(scene(50u, angle), scene(50u, angle + 40.0f), thresholds);
    check(more.cut == nullptr && more.continued, "past 30 degrees it counts as continued motion");
    const Matching &jump = matcher.match(scene(50u, 0.0f), scene(50u, 120.0f), thresholds);
    check(jump.cut != nullptr, "a 120 degree jump during a turn is still a cut");

    Matcher fresh;
    (void)fresh.match(scene(50u), scene(50u, 1.0f), thresholds);
    const Matching &sudden = fresh.match(scene(50u, 1.0f), scene(50u, 41.0f), thresholds);
    check(sudden.cut != nullptr && std::strcmp(sudden.cut, "camera turned") == 0,
        "a 40 degree jump from a slow camera is a cut");

    Matcher moving;
    float x = 0.0f;
    bool moved = true;
    for (const float step : {150.0f, 190.0f, 250.0f, 300.0f}) {
        moved = moved && moving.match(scene(50u, 0.0f, x), scene(50u, 0.0f, x + step), thresholds).cut == nullptr;
        x += step;
    }
    check(moved, "an eye orbiting faster and faster keeps blending");
    moving.forget_motion();
    check(moving.match(scene(50u, 0.0f, x), scene(50u, 0.0f, x + 300.0f), thresholds).cut != nullptr,
        "after forget_motion the plain limits apply again");
}

using namespace mhp3rd::gpu::pacing;

void presentation_images() {
    check(image_count(1, 0, false) == 2, "plain FIFO keeps two images");
    check(image_count(1, 0, true) == 3, "interpolated FIFO requests room for a third image");
    check(image_count(2, 2, true) == 2, "a two-image surface still supports interpolation");
    check(image_count(4, 6, false) == 4 && image_count(4, 0, true) == 4, "respect higher surface minimums");
}

void rates() {
    check(presents_per_frame(45.0) == 1.5 && presents_per_frame(60.0) == 2.0 && presents_per_frame(90.0) == 3.0 &&
            presents_per_frame(120.0) == 4.0,
        "45, 60, 90 and 120 are 1.5, 2, 3 and 4 presents per game frame");
    check(presents_per_frame(59.94) == 2.0 && presents_per_frame(89.9) == 3.0,
        "a display reporting 59.94 or 89.9 Hz counts as 60 or 90");
    check(near(static_cast<float>(presents_per_frame(144.0)), 4.8f), "144 Hz is 4.8 per game frame");
    check(plain_presents_per_frame(60.0) == 1.0 && plain_presents_per_frame(120.0) == 1.0 &&
            plain_presents_per_frame(45.0) == 0.5 && near(static_cast<float>(plain_presents_per_frame(144.0)), 0.2f),
        "presents that fall on a frame's own moment: every frame, every other one at 45, every fifth at 144");
}

// Runs the clock over `frames` game frames with the game's code taking
// `work_us` of each (the flip comes that late) and a present made as soon as
// it is due, checked every 250 us. Returns each present's blend factor, and
// checks that the moment shown never goes back.
std::vector<float> run_clock(double rate, std::int64_t work_us, int frames, bool &monotonic, std::uint32_t &skipped,
    std::int64_t late_frame = -1) {
    PresentClock clock;
    clock.set_presents_per_frame(presents_per_frame(rate));
    std::vector<float> factors;
    monotonic = true;
    skipped = 0u;
    double shown = -1e18;
    std::int64_t next_frame = 0;
    std::int64_t older = 0, newer = 0;
    for (std::int64_t now = 0; now < frames * kGameFrameUs; now += 250) {
        const std::int64_t moment = next_frame * kGameFrameUs;
        const std::int64_t delay = next_frame == late_frame ? kGameFrameUs + 5000 : work_us;
        if (now >= moment + delay) {
            clock.flip(moment, now);
            older = newer;
            newer = moment;
            ++next_frame;
        }
        if (const auto present = clock.take(now)) {
            factors.push_back(present->t);
            skipped += present->skipped;
            const double at = static_cast<double>(older) + present->t * static_cast<double>(newer - older);
            if (at + 1.0 < shown) monotonic = false;
            shown = std::max(shown, at);
        }
    }
    return factors;
}

bool pattern(const std::vector<float> &factors, std::initializer_list<float> expected, std::size_t from) {
    if (std::getenv("SHOW_FACTORS") != nullptr) {
        for (std::size_t i = 0; i < std::min<std::size_t>(factors.size(), 16u); ++i) std::printf("%.3f ", factors[i]);
        std::printf("\n");
    }
    if (factors.size() < from + expected.size() * 3u) return false;
    std::size_t i = from;
    // Find the pattern's start, then follow it for three rounds.
    while (i < from + expected.size() && !near(factors[i], *expected.begin(), 0.01f)) ++i;
    for (int round = 0; round < 3; ++round)
        for (const float value : expected)
            if (!near(factors[i++], value, 0.01f)) return false;
    return true;
}

void present_clock() {
    bool monotonic = false;
    std::uint32_t skipped = 0u;
    const std::vector<float> at60 = run_clock(60.0, 12000, 40, monotonic, skipped);
    check(pattern(at60, {1.0f, 0.5f}, 4u) && monotonic && skipped == 0u,
        "60: each frame as it is, then halfway to the next");
    const std::vector<float> at45 = run_clock(45.0, 12000, 40, monotonic, skipped);
    check(pattern(at45, {1.0f, 2.0f / 3.0f, 1.0f / 3.0f}, 4u) && monotonic && skipped == 0u,
        "45: blend factors 1, 2/3, 1/3 over two game frames");
    const std::vector<float> at90 = run_clock(90.0, 12000, 40, monotonic, skipped);
    check(pattern(at90, {1.0f, 1.0f / 3.0f, 2.0f / 3.0f}, 4u) && monotonic && skipped == 0u, "90: thirds");
    const std::vector<float> at120 = run_clock(120.0, 25000, 40, monotonic, skipped);
    check(pattern(at120, {1.0f, 0.25f, 0.5f, 0.75f}, 4u) && monotonic && skipped == 0u,
        "120: quarters, even when the game's code takes 25 ms of each frame");
    check(at60.size() >= 76u && at60.size() <= 80u, "60 presents twice per game frame");

    // A frame whose code runs past its successor's moment: the presents hold
    // the newest frame instead of going back or guessing.
    const std::vector<float> late = run_clock(60.0, 12000, 40, monotonic, skipped, 20);
    check(monotonic, "a late frame never makes the picture go back");

    PresentClock clock;
    clock.set_presents_per_frame(2.0);
    clock.flip(0, 5000);
    clock.flip(kGameFrameUs, kGameFrameUs + 5000);
    check(clock.work_us() == 6000 && clock.delay_us() == kGameFrameUs / 2 + 6000,
        "at 60 the delay is half a frame plus the game's code time and a millisecond");
    const std::int64_t delay = clock.delay_us();
    check(!clock.take(delay - 10), "nothing is due before the delay has passed");
    const auto first = clock.take(kGameFrameUs + delay);
    check(first && first->t == 1.0f, "the newest frame's own moment shows it as it is");
    const auto behind = clock.take(kGameFrameUs + delay + 5 * kGameFrameUs / 2 + 10);
    check(behind && behind->skipped == 4u, "presents not made in time are skipped, not queued");
    clock.flip(2 * kGameFrameUs, 2 * kGameFrameUs + 15000);
    check(clock.work_us() == 16000, "while few frames are known, the longest code time sets the delay");
    clock.flip(3 * kGameFrameUs + 9000, 3 * kGameFrameUs + 14000);
    const auto moved = clock.next_due();
    check(moved && *moved == 3 * kGameFrameUs + 9000 + clock.delay_us(), "a flip off the grid moves the grid to it");
    clock.set_presents_per_frame(1.0);
    check(!clock.next_due() && !clock.take(10 * kGameFrameUs), "one present per frame stops the clock");

    // 60 frames whose code takes 8 ms, three of them 30 ms (a texture
    // upload): the delay allows for 8, not 30.
    PresentClock steady;
    steady.set_presents_per_frame(3.0);
    for (std::int64_t frame = 0; frame < 60; ++frame) {
        const std::int64_t code = frame % 20 == 7 ? 30000 : 8000;
        steady.flip(frame * kGameFrameUs, frame * kGameFrameUs + code);
    }
    check(steady.work_us() == 9000, "a few slow frames among many do not lengthen the delay");
    for (std::int64_t frame = 60; frame < 120; ++frame) {
        const std::int64_t code = frame % 5 == 0 ? 20000 : 8000;
        steady.flip(frame * kGameFrameUs, frame * kGameFrameUs + code);
    }
    check(steady.work_us() == 21000, "one frame in five that slow does");

    PresentClock gap;
    gap.set_presents_per_frame(3.0);
    check(!gap.flip(0, 5000) && !gap.flip(kGameFrameUs, kGameFrameUs + 5000), "frames in a row go on");
    check(gap.flip(20 * kGameFrameUs, 20 * kGameFrameUs + 5000), "a load's gap starts the frames over");
    check(gap.flip(19 * kGameFrameUs, 19 * kGameFrameUs + 5000), "so does a moment out of order");
}

Second second_with(double speed, double idle_ms, double blend_ms, double plain_ms, double rate) {
    Second second{};
    second.speed = speed;
    second.idle_ms = idle_ms;
    second.blend_ms = blend_ms;
    second.plain_ms = plain_ms;
    second.interpolation_ms = RateGovernor::cost_ms(rate, second);
    second.presents = static_cast<std::uint32_t>(rate);
    return second;
}

void governor() {
    RateGovernor unset;
    unset.restart();
    check(unset.rate() == 30.0 && !unset.update(second_with(1.0, 10.0, 2.0, 0.5, 30.0)),
        "a governor not yet given a rate restarts safely");

    RateGovernor governor;
    governor.set_requested(30.0);
    check(governor.rate() == 30.0 && !governor.update(second_with(0.5, 0.0, 5.0, 0.5, 30.0)),
        "30 stays 30 whatever happens");

    governor.set_requested(120.0);
    check(governor.rate() == 120.0, "the governor starts at the rate asked for");
    bool changed = false;
    for (int i = 0; i < 20; ++i) changed = changed || governor.update(second_with(1.0, 10.0, 3.0, 0.4, 120.0));
    check(!changed && governor.rate() == 120.0, "a game at full speed keeps its rate");

    // Deck-like: 6 ms a blended present, the game at 80%: 120 costs 18.4 ms a
    // frame, the game is short of 6.7 ms plus the margin.
    check(!governor.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0)), "one slow second is not enough");
    check(governor.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0)) && governor.rate() == 60.0,
        "two slow seconds drop straight to the rate that fits (120 to 60)");
    check(!governor.update(second_with(0.8, 0.0, 0.0, 0.0, 60.0)),
        "a slow second without presents to save is not blamed on them");

    for (int i = 0; i < RateGovernor::kSecondsAfterDown + 5; ++i)
        (void)governor.update(second_with(1.0, 20.0, 6.0, 0.4, 60.0));
    check(governor.rate() == 90.0, "with time to spare it tries the next rate up");
    for (int i = 0; i < 10; ++i) (void)governor.update(second_with(1.0, 20.0, 6.0, 0.4, 90.0));
    check(governor.rate() == 90.0, "120 is not tried again right after it failed");
    for (int i = 0; i < RateGovernor::kBlockSeconds; ++i) (void)governor.update(second_with(1.0, 20.0, 6.0, 0.4, 90.0));
    check(governor.rate() == 120.0, "once its wait is over, 120 is tried again");

    // A load: the game at 80% for a few seconds while presents of frames
    // with nothing to blend cost 1.2 ms a frame. Not their fault.
    RateGovernor loading;
    loading.set_requested(120.0);
    bool dropped = false;
    for (int i = 0; i < 5; ++i) dropped = dropped || loading.update(second_with(0.8, 5.0, 0.4, 0.4, 120.0));
    check(!dropped && loading.rate() == 120.0, "a load that slows the game does not drop the rate");

    // Back up from 30 in one go once there is room.
    RateGovernor recover;
    recover.set_requested(120.0);
    (void)recover.update(second_with(0.5, 0.0, 8.0, 0.4, 120.0));
    (void)recover.update(second_with(0.5, 0.0, 8.0, 0.4, 120.0));
    check(recover.rate() == 30.0, "far behind with 8 ms presents: 30");
    for (int i = 0; i < 15; ++i) (void)recover.update(second_with(1.0, 20.0, 5.0, 0.4, recover.rate()));
    check(recover.rate() == 90.0, "with room it climbs from 30 straight to 90 while 120 still waits");
    for (int i = 0; i < 30; ++i) (void)recover.update(second_with(1.0, 20.0, 5.0, 0.4, recover.rate()));
    check(recover.rate() == 120.0, "and to 120 once its wait is over");

    // Deck, entering the village: 90% speed while the kernel still waited
    // 28 ms a frame; plain presents of a loading screen cost 2.5 ms. Not
    // the presents.
    RateGovernor village;
    village.set_requested(90.0);
    for (int i = 0; i < 4; ++i) (void)village.update(second_with(0.9, 28.0, 1.4, 0.76, 90.0));
    check(village.rate() == 90.0, "a slow second with the kernel waiting is not blamed on the presents");

    // The display takes fewer presents than asked (a 90 Hz screen switched
    // to 60): images are not free for a third of them.
    RateGovernor display;
    display.set_requested(90.0);
    Second busy_display = second_with(1.0, 15.0, 2.0, 0.5, 90.0);
    busy_display.presents = 60u;
    busy_display.blocked = 30u;
    bool display_moved = false;
    for (int i = 1; i < RateGovernor::kLateSeconds; ++i) display_moved = display_moved || display.update(busy_display);
    check(!display_moved && display.update(busy_display) && display.rate() == 60.0,
        "presents the display cannot take step down once most seconds have them");

    // Off, the rate stays whatever happens.
    RateGovernor fixed;
    fixed.set_requested(120.0);
    fixed.set_automatic(false);
    bool moved_fixed = false;
    for (int i = 0; i < 10; ++i) moved_fixed = moved_fixed || fixed.update(second_with(0.5, 0.0, 8.0, 0.4, 120.0));
    check(!moved_fixed && fixed.rate() == 120.0, "with the automatic step-down off the rate never changes");
    for (int i = 0; i < 2; ++i) (void)fixed.update(second_with(0.5, 0.0, 8.0, 0.4, 120.0));
    fixed.set_automatic(true);
    for (int i = 0; i < 2; ++i) (void)fixed.update(second_with(0.5, 0.0, 8.0, 0.4, 120.0));
    check(fixed.rate() == 30.0, "turned on again, it steps down");

    RateGovernor busy;
    busy.set_requested(90.0);
    // Full speed, but only because the kernel never waits: 2 blended presents
    // of 16 ms leave no time, and the game's frames drift later and later.
    (void)busy.update(second_with(1.0, 0.2, 16.0, 2.0, 90.0));
    check(busy.update(second_with(1.0, 0.2, 16.0, 2.0, 90.0)) && busy.rate() == 60.0,
        "no spare time at full speed steps down too (90 to 60)");

    RateGovernor late;
    late.set_requested(90.0);
    Second skipping = second_with(1.0, 15.0, 2.0, 0.3, 90.0);
    skipping.presents = 60u;
    skipping.skipped = 30u;
    for (int i = 1; i < RateGovernor::kLateSeconds; ++i) (void)late.update(skipping);
    check(late.update(skipping) && late.rate() == 60.0, "presents that keep coming late step down one rate");

    // Lenovo TB321FU at 120 in the Barioth fight: the monster's breath close
    // to the camera makes a second or three late, then 120 fits again.
    RateGovernor burst;
    burst.set_requested(120.0);
    Second breath = second_with(1.0, 10.0, 2.5, 0.8, 120.0);
    breath.presents = 100u;
    breath.skipped = 20u;
    const Second calm = second_with(1.0, 10.0, 2.5, 0.8, 120.0);
    bool burst_moved = false;
    for (const Second &each : {breath, breath, breath, calm, calm, breath, calm, breath, breath, calm})
        burst_moved = burst_moved || burst.update(each);
    check(!burst_moved && burst.rate() == 120.0, "bursts of late seconds keep the rate");

    RateGovernor ladder;
    ladder.set_requested(144.0);
    check(ladder.rate() == 144.0, "a 144 Hz display is a rate of its own");
    for (int i = 0; i < 2; ++i) (void)ladder.update(second_with(0.5, 0.0, 4.0, 0.3, 144.0));
    check(ladder.rate() == 30.0, "far behind, it drops all the way to 30");
    RateGovernor slow45;
    slow45.set_requested(45.0);
    (void)slow45.update(second_with(0.9, 0.0, 5.0, 0.3, 45.0));
    check(slow45.update(second_with(0.9, 0.0, 5.0, 0.3, 45.0)) && slow45.rate() == 30.0, "45 steps down to 30");

    // Lenovo TB321FU at 120: the title scene's long stretches of the game's
    // code make a fifth of the presents late at full speed, with 14 ms to
    // spare. After the load into the village, 120 fits.
    RateGovernor title;
    title.set_requested(120.0);
    Second late_title = second_with(1.0, 14.0, 2.5, 0.8, 120.0);
    late_title.presents = 96u;
    late_title.skipped = 24u;
    for (int i = 1; i < RateGovernor::kLateSeconds; ++i) (void)title.update(late_title);
    check(title.update(late_title) && title.rate() == 90.0, "late presents at full speed step down one rate");
    bool early = false;
    for (int i = 0; i < RateGovernor::kSettleSeconds + RateGovernor::kLateSeconds - 1; ++i)
        early = early || title.update(late_title);
    check(!early && title.rate() == 90.0, "the first seconds of a new rate do not count against it");
    check(title.update(late_title) && title.rate() == 60.0, "once settled, late presents count again");
    for (int i = 0; i < 5; ++i) (void)title.update(second_with(1.0, 14.0, 2.5, 0.8, 60.0));
    check(title.rate() == 60.0, "in the same scene, the rates left wait");
    title.restart();
    for (int i = 0; i < RateGovernor::kSecondsBeforeUp; ++i)
        (void)title.update(second_with(1.0, 14.0, 2.5, 0.8, title.rate()));
    check(title.rate() == 120.0, "after a load, rates left for late presents are tried again at once");
    bool settled = false;
    for (int i = 0; i < RateGovernor::kSettleSeconds + RateGovernor::kLateSeconds - 1; ++i)
        settled = settled || title.update(late_title);
    check(!settled && title.rate() == 120.0, "a restart's first seconds do not count either");

    // A load running ahead of real time to catch up presents late too.
    RateGovernor catching_up;
    catching_up.set_requested(120.0);
    Second ahead = second_with(1.5, 5.0, 1.0, 0.4, 120.0);
    ahead.presents = 60u;
    ahead.skipped = 60u;
    bool moved_ahead = false;
    for (int i = 0; i < 5; ++i) moved_ahead = moved_ahead || catching_up.update(ahead);
    check(!moved_ahead && catching_up.rate() == 120.0, "late presents of a load catching up do not count");

    // A rate the game was too slow for stays blocked after a load.
    RateGovernor slow_scene;
    slow_scene.set_requested(120.0);
    (void)slow_scene.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0));
    (void)slow_scene.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0));
    check(slow_scene.rate() == 60.0, "a slow scene drops to 60");
    slow_scene.restart();
    for (int i = 0; i < RateGovernor::kSecondsAfterDown + 5; ++i)
        (void)slow_scene.update(second_with(1.0, 20.0, 6.0, 0.4, slow_scene.rate()));
    check(slow_scene.rate() == 90.0, "after a load it climbs, but not to the rate the game was too slow for");

    // A rate that comes late again after a load lifted its block waits it out.
    RateGovernor twice;
    twice.set_requested(120.0);
    for (int i = 0; i < RateGovernor::kLateSeconds; ++i) (void)twice.update(late_title);
    check(twice.rate() == 90.0, "late presents leave 120");
    twice.restart();
    for (int i = 0; i < RateGovernor::kSecondsBeforeUp; ++i)
        (void)twice.update(second_with(1.0, 14.0, 2.5, 0.8, twice.rate()));
    check(twice.rate() == 120.0, "the first time, a load lets 120 be tried again");
    for (int i = 0; i < RateGovernor::kSettleSeconds + RateGovernor::kLateSeconds; ++i) (void)twice.update(late_title);
    check(twice.rate() == 90.0, "late again, it leaves 120 again");
    twice.restart();
    for (int i = 0; i < RateGovernor::kSecondsAfterDown + 5; ++i)
        (void)twice.update(second_with(1.0, 14.0, 2.5, 0.8, twice.rate()));
    check(twice.rate() == 90.0, "the second time, a load does not lift its block");

    // A display that has no image free for the presents is no scene's doing.
    RateGovernor slow_display;
    slow_display.set_requested(90.0);
    for (int i = 0; i < RateGovernor::kLateSeconds; ++i) (void)slow_display.update(busy_display);
    check(slow_display.rate() == 60.0, "a display slower than the rate steps down");
    slow_display.restart();
    for (int i = 0; i < RateGovernor::kSecondsAfterDown + 5; ++i)
        (void)slow_display.update(second_with(1.0, 15.0, 2.0, 0.5, slow_display.rate()));
    check(slow_display.rate() == 60.0, "a load does not lift a block the display caused");

    // A game falling behind is not excused by a load.
    RateGovernor behind;
    behind.set_requested(120.0);
    (void)behind.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0));
    behind.restart();
    check(behind.update(second_with(0.8, 0.0, 6.0, 0.4, 120.0)) && behind.rate() == 60.0,
        "slow seconds count across a restart");

    // Presents whose time is mostly waiting for a GPU that lowered its clock
    // (Lenovo TB321FU at 60: 4.5 ms a present, 1.5 ms of it work). With 6 ms
    // to spare, 90 fits the work (4.5 ms with the margin) but not the waits
    // (7.5 ms).
    Second waiting = second_with(1.0, 6.0, 4.5, 4.2, 60.0);
    waiting.blend_work_ms = 1.5;
    waiting.plain_work_ms = 0.5;
    Second late60 = second_with(1.0, 14.0, 2.5, 0.8, 90.0);
    late60.presents = 72u;
    late60.skipped = 18u;
    RateGovernor climb;
    climb.set_requested(90.0);
    for (int i = 0; i < RateGovernor::kLateSeconds; ++i) (void)climb.update(late60);
    check(climb.rate() == 60.0, "a title scene's late presents leave 90");
    for (int i = 0; i < RateGovernor::kBlockSeconds + RateGovernor::kSecondsBeforeUp; ++i) (void)climb.update(waiting);
    check(climb.rate() == 60.0, "in the same scene, once its block is over, the waits keep 90 from being tried");
    climb.restart();
    for (int i = 0; i < RateGovernor::kSecondsBeforeUp; ++i) (void)climb.update(waiting);
    check(climb.rate() == 90.0, "after the load that lifted its block, the presents' own work says 90 fits");

    // A phone GPU that cannot take a faster rate (Redmi 12C at 60): the try
    // after a load fails, and the waits keep the rate from being tried again.
    RateGovernor phone;
    phone.set_requested(90.0);
    for (int i = 0; i < RateGovernor::kLateSeconds; ++i) (void)phone.update(late60);
    phone.restart();
    for (int i = 0; i < RateGovernor::kSecondsBeforeUp; ++i) (void)phone.update(waiting);
    check(phone.rate() == 90.0, "one try after the load");
    for (int i = 0; i < 2; ++i) (void)phone.update(second_with(0.56, 0.0, 10.0, 1.0, 90.0));
    check(phone.rate() < 90.0, "the try fails: the game fell behind");
    const double after_try = phone.rate();
    for (int i = 0; i < 120; ++i) (void)phone.update(waiting);
    check(phone.rate() == after_try, "without another load, the waits keep it there");

    // How far to step down still counts the waits: 120 at 6 ms a present,
    // 1.5 ms of it work, with the game at 80% lands on 60, not on 30.
    Second slow_waiting = second_with(0.8, 0.0, 6.0, 0.4, 120.0);
    slow_waiting.blend_work_ms = 1.5;
    slow_waiting.plain_work_ms = 0.2;
    RateGovernor counted;
    counted.set_requested(120.0);
    (void)counted.update(slow_waiting);
    check(counted.update(slow_waiting) && counted.rate() == 60.0, "the step down counts the waits");

    // A little behind (Lenovo TB321FU at 120 in a new area: 96%, 0.5 ms to
    // spare, 0.97 ms a blended present): one rate at a time, not 30 at once.
    RateGovernor little;
    little.set_requested(120.0);
    (void)little.update(second_with(0.96, 0.5, 0.97, 0.3, 120.0));
    check(little.update(second_with(0.96, 0.5, 0.97, 0.3, 120.0)) && little.rate() == 90.0,
        "a game a little behind steps down one rate");
    (void)little.update(second_with(0.96, 0.5, 0.97, 0.3, 90.0));
    check(little.update(second_with(0.96, 0.5, 0.97, 0.3, 90.0)) && little.rate() == 60.0,
        "and one more while it stays behind");
    RateGovernor no_spare;
    no_spare.set_requested(120.0);
    (void)no_spare.update(second_with(1.0, 0.2, 0.97, 0.3, 120.0));
    check(no_spare.update(second_with(1.0, 0.2, 0.97, 0.3, 120.0)) && no_spare.rate() == 90.0,
        "a game keeping up without time to spare steps down one rate");
}

} // namespace

int main() {
    using mhp3rd::settings::FrameRate;
    for (int index = 0; index < 5; ++index) {
        const double expected = pacing::kRates[index];
        check(pacing::requested_rate(static_cast<FrameRate>(index), 60.0) == expected,
            "explicit target remains uncapped before the Android surface request");
    }
    check(pacing::requested_rate(FrameRate::Display, 165.0) == 165.0, "match a high refresh display");
    check(pacing::requested_rate(FrameRate::Display, 59.94) == 59.94, "keep fractional display refresh");
    check(pacing::requested_rate(FrameRate::Display, 15.0) == 30.0, "game frame rate is the minimum target");
    for (double unknown :
        {0.0, -1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
        check(pacing::requested_rate(FrameRate::Display, unknown) == 60.0, "unknown display refresh uses 60");
    check(pacing::requested_rate(static_cast<FrameRate>(99), 120.0) == 30.0, "invalid rate uses game frames");
    {
        mhp3rd::gpu::DrawCall decal{};
        decal.projection = perspective();
        decal.target.color_address = kShown;
        decal.vertex_address = 0x08040000u;
        decal.world = decal.view = transform(0, 0, 0, 0);
        decal.texture.address = 0x08060000u;
        decal.primitive_count = 126;
        auto a = std::vector{summarize(decal, true), summarize(decal)};
        decal.vertex_address += 0x1000;
        decal.index_address += 0x800;
        decal.primitive_count = 294;
        decal.world[12] = 4;
        auto b = std::vector{summarize(decal, true), summarize(decal)};
        mark_eligible(a, kShown);
        mark_eligible(b, kShown);
        Matcher matcher;
        const auto &match = matcher.match(a, b, {});
        check(match.newer_of[0] == 0 && match.newer_of[1] < 0,
            "projected silhouettes match across contour changes while guest geometry still checks its count");
    }
    blending();
    turning();
    turn_boundaries();
    skinned_turn_guard();
    fast_skinned_motion();
    skinned_pose_guard();
    replay_plans();
    animated_layers();
    rigid();
    guards();
    camera_translation_consensus();
    matching();
    continuous_motion();
    presentation_images();
    rates();
    present_clock();
    governor();
    std::printf("%s\n", failures == 0 ? "all passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
