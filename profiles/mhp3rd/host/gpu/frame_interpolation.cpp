#include "frame_interpolation.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mhp3rd::gpu::interpolation {
namespace {

constexpr float kPi = 3.14159265358979f;

float length3(const float *v) noexcept {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// The squared distance between where the camera's motion `c` takes the older
// draw and where the newer one is, in eye space.
float distance_squared(const Matrix &c, const DrawSummary &from, const DrawSummary &to) noexcept {
    const std::array<float, 3> before = from.prepared ? from.eye_translation : Matcher::eye_translation_of(from);
    const std::array<float, 3> after = to.prepared ? to.eye_translation : Matcher::eye_translation_of(to);
    float sum = 0.0f;
    for (std::size_t row = 0; row < 3u; ++row) {
        const float d =
            after[row] - (c[row] * before[0] + c[4u + row] * before[1] + c[8u + row] * before[2] + c[12u + row]);
        sum += d * d;
    }
    return sum;
}

} // namespace

DrawSummary summarize(const DrawCall &call, bool projected_shadow, bool measure_skin_position) {
    DrawSummary draw{};
    // A shadow's original foot strip can live in alternating guest buffers. Its
    // atlas persists; the matcher separates actors sharing it by their positions.
    draw.vertex_address = projected_shadow ? call.texture.address : call.vertex_address;
    draw.index_address = projected_shadow ? 0u : call.index_address;
    draw.vertex_type = call.vertex_type;
    draw.texture_address = call.texture.enabled ? call.texture.address : 0u;
    // The projected mesh has no guest vertex count. Its source decal identifies
    // it across animated poses. Empty guest draws never reach the renderer.
    draw.count = projected_shadow ? 0u : call.primitive_count;
    draw.primitive = call.primitive;
    draw.target = call.target.color_address;
    draw.perspective = !call.through && !call.clear_mode && !is_orthographic(call.projection);
    // Vertex type bits 9..10 give the weight format; ge_state.cpp's
    // decode_vertices skins exactly the transformed vertices that have one.
    draw.skinned = ((call.vertex_type >> 9u) & 3u) != 0u && !call.through;
    draw.world = call.world;
    draw.view = call.view;
    draw.projection = call.projection;
    draw.key_hash = Matcher::hash_of(draw);
    draw.eye_translation = Matcher::eye_translation_of(draw);
    draw.prepared = true;
    if (measure_skin_position && draw.skinned && call.raw_vertices == nullptr && !call.vertices.empty()) {
        const std::size_t count = call.indices.empty() ? call.vertices.size() : call.indices.size();
        std::array<double, 3> sum{};
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t index = call.indices.empty() ? i : call.indices[i];
            if (index >= call.vertices.size()) return draw;
            const auto &position = call.vertices[index].position;
            for (std::size_t axis = 0; axis < 3u; ++axis) sum[axis] += position[axis];
        }
        const Matrix eye = multiply(draw.view, draw.world);
        for (std::size_t row = 0; row < 3u; ++row) {
            double position = eye[12u + row];
            for (std::size_t axis = 0; axis < 3u; ++axis)
                position += eye[axis * 4u + row] * (sum[axis] / static_cast<double>(count));
            draw.skin_position[row] = static_cast<float>(position);
            if (!std::isfinite(draw.skin_position[row])) return draw;
        }
        draw.skin_position_valid = true;
    }
    return draw;
}

void mark_eligible(std::vector<DrawSummary> &draws, std::uint32_t displayed) noexcept {
    for (DrawSummary &draw : draws) draw.eligible = draw.perspective && draw.target == displayed;
}

bool is_orthographic(const Matrix &projection) noexcept {
    // A perspective projection copies -z into w: row 3 is (0, 0, -1, 0).
    return std::fabs(projection[11]) < 1e-6f;
}

std::size_t Matcher::KeyHash::operator()(const Key &key) const noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](std::uint32_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(key.vertex_address);
    mix(key.index_address);
    mix(key.vertex_type);
    mix(key.texture_address);
    mix(key.count);
    mix(key.primitive);
    return static_cast<std::size_t>(hash);
}

std::uint64_t Matcher::hash_of(const DrawSummary &draw) noexcept {
    return KeyHash{}(key_of(draw));
}

std::array<float, 3> Matcher::eye_translation_of(const DrawSummary &draw) noexcept {
    // Column 3 of multiply(view, world), term for term as multiply() sums it.
    std::array<float, 3> column{};
    for (std::uint32_t row = 0; row < 3u; ++row) {
        float sum = 0.0f;
        for (std::uint32_t k = 0; k < 4u; ++k) sum += draw.view[k * 4u + row] * draw.world[12u + k];
        column[row] = sum;
    }
    return column;
}

Matcher::Key Matcher::key_of(const DrawSummary &draw) noexcept {
    return Key{draw.vertex_address, draw.index_address, draw.vertex_type, draw.texture_address, draw.count,
        static_cast<std::uint8_t>(draw.primitive)};
}

const Matcher::CameraSample &Matcher::camera_sample(bool consensus) {
    auto &samples = camera_samples_;
    // A moving object can turn by exactly the same angle as the scenery.
    // Look for a shared transform, including translation. Allow sub-unit
    // rounding differences from inverting different world matrices.
    const auto agrees = [](const CameraSample &a, const CameraSample &b) {
        constexpr float position_tolerance = 0.5f;
        constexpr float basis_tolerance = 0.0005f;
        for (std::size_t row = 0; row < 3; ++row) {
            if (!(std::fabs(a.motion[12 + row] - b.motion[12 + row]) <= position_tolerance)) return false;
            for (std::size_t col = 0; col < 3; ++col) {
                const auto i = col * 4 + row;
                if (!(std::fabs(a.motion[i] - b.motion[i]) <= basis_tolerance)) return false;
            }
        }
        return true;
    };
    if (consensus && samples.size() > 2) {
        // A linear vote proposes a candidate. Only use it if a second pass
        // confirms that it describes a strict majority of the sample.
        const auto *candidate = &samples.front();
        std::size_t votes = 0;
        for (const auto &sample : samples) {
            if (!votes) {
                candidate = &sample;
                votes = 1;
            } else if (agrees(*candidate, sample)) {
                ++votes;
            } else {
                --votes;
            }
        }
        if (votes) {
            std::size_t support = 0;
            for (const auto &sample : samples)
                if (agrees(*candidate, sample) && ++support > samples.size() / 2) return *candidate;
        }
    }

    // No dominant motion, or the comparison mode: use the original median turn.
    const auto middle = samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2u);
    std::nth_element(samples.begin(), middle, samples.end(),
        [](const CameraSample &a, const CameraSample &b) { return a.turn < b.turn; });
    return *middle;
}

const Matching &Matcher::match(
    const std::vector<DrawSummary> &older, const std::vector<DrawSummary> &newer, const CutThresholds &thresholds) {
    Matching &out = result_;
    // The vector keeps its capacity from one frame to the next.
    std::vector<std::int32_t> newer_of = std::move(out.newer_of);
    out = Matching{};
    out.newer_of = std::move(newer_of);
    out.newer_of.assign(older.size(), -1);

    // The newer frame's eligible draws by key, in an open-addressed table
    // rebuilt each frame: each key's draws are chained in drawing order, and
    // the chain's cursor hands them to the older frame's draws of that key
    // one after another.
    std::size_t eligible = 0u;
    for (const DrawSummary &draw : newer) eligible += draw.eligible ? 1u : 0u;
    std::size_t capacity = 64u;
    while (capacity < eligible * 2u) capacity *= 2u;
    slots_.assign(capacity, Slot{});
    next_.assign(newer.size(), -1);
    const std::size_t mask = capacity - 1u;
    const auto slot_for = [&](const Key &key, const DrawSummary &draw) -> Slot & {
        std::size_t at = static_cast<std::size_t>(draw.prepared ? draw.key_hash : KeyHash{}(key)) & mask;
        while (slots_[at].first >= 0 && !(slots_[at].key == key)) at = (at + 1u) & mask;
        return slots_[at];
    };
    for (std::size_t i = 0; i < newer.size(); ++i) {
        if (!newer[i].eligible) continue;
        ++out.eligible_newer;
        const Key key = key_of(newer[i]);
        Slot &slot = slot_for(key, newer[i]);
        const auto index = static_cast<std::int32_t>(i);
        if (slot.first < 0) {
            slot.key = key;
            slot.first = slot.cursor = index;
        } else {
            next_[static_cast<std::size_t>(slot.last)] = index;
        }
        slot.last = index;
        ++slot.newer_count;
    }
    shared_.assign(older.size(), 0u);
    older_slot_.assign(older.size(), -1);
    older_next_.assign(older.size(), -1);
    for (std::size_t i = 0; i < older.size(); ++i) {
        if (!older[i].eligible) continue;
        ++out.eligible_older;
        Slot &slot = slot_for(key_of(older[i]), older[i]);
        if (slot.first < 0) continue;
        const auto index = static_cast<std::int32_t>(i);
        older_slot_[i] = static_cast<std::int32_t>(&slot - slots_.data());
        if (slot.older_first < 0)
            slot.older_first = index;
        else
            older_next_[static_cast<std::size_t>(slot.older_last)] = index;
        slot.older_last = index;
        ++slot.older_count;
        if (slot.cursor < 0) continue;
        out.newer_of[i] = slot.cursor;
        shared_[i] = slot.first != slot.last ? 1u : 0u;
        slot.cursor = next_[static_cast<std::size_t>(slot.cursor)];
        ++out.matched;
    }

    // How the camera moved: this game keeps the view matrix almost fixed and
    // puts the camera's rotation into every world matrix, so the camera shows
    // in how each matched draw moved in eye space (view times world). Sample
    // matched draws across the frame to estimate the shared motion.
    auto &samples = camera_samples_;
    samples.clear();
    std::size_t rigid_samples = 0u;
    const std::size_t stride = std::max<std::size_t>(1u, out.matched / 256u);
    std::size_t seen = 0u;
    for (std::size_t i = 0; i < older.size(); ++i) {
        const std::int32_t partner = out.newer_of[i];
        if (partner < 0 || seen++ % stride != 0u) continue;
        const DrawSummary &from = older[i];
        const DrawSummary &to = newer[static_cast<std::size_t>(partner)];
        Matrix before_inverse{};
        if (!affine_inverse(multiply(from.view, from.world), before_inverse)) continue;
        const Matrix motion = multiply(multiply(to.view, to.world), before_inverse);
        Matrix identity{};
        identity[0] = identity[5] = identity[10] = identity[15] = 1.0f;
        samples.push_back({rotation_angle_degrees(identity, motion), motion, from.skinned});
        if (!from.skinned) ++rigid_samples;
    }
    if (!samples.empty()) {
        // The same turn can come from scenery and a fast actor with very
        // different translations. Do not let a tie pick the actor as the
        // camera when rigid draws account for most of the sample.
        if (thresholds.coherent_skin_motion && rigid_samples * 2u > samples.size() && rigid_samples < samples.size())
            std::erase_if(samples, [](const CameraSample &sample) { return sample.skinned; });
        const auto &chosen = camera_sample(thresholds.camera_consensus);
        out.camera_found = true;
        out.camera_angle_degrees = chosen.turn;
        out.camera = chosen.motion;
        out.camera_distance = std::sqrt(
            out.camera[12] * out.camera[12] + out.camera[13] * out.camera[13] + out.camera[14] * out.camera[14]);
    }

    if (out.camera_found && thresholds.nearest_instances) pair_nearest_instances(older, newer, thresholds);

    // Each pair's own motion: where the camera's motion would have taken the
    // older draw against where the newer one is, in eye space.
    if (out.camera_found &&
        (thresholds.max_own_motion > 0.0f || thresholds.max_skinned_angle_degrees > 0.0f ||
            thresholds.max_skinned_pose_motion > 0.0f)) {
        const Matrix &c = out.camera;
        std::size_t skin_end = 0u;
        bool abrupt = false;
        bool coherent = false;
        float distance = 0.0f;
        // The distance guard only needs the translation column; summarize()
        // stores it (eye_translation_of, the same sums as multiply()).
        for (std::size_t i = 0; i < older.size(); ++i) {
            const std::int32_t partner = out.newer_of[i];
            if (partner < 0) continue;
            const DrawSummary &from = older[i];
            const DrawSummary &to = newer[static_cast<std::size_t>(partner)];
            if (i >= skin_end) {
                distance = std::sqrt(distance_squared(c, from, to));
                abrupt = coherent = false;
                if (from.skinned && to.skinned) {
                    // A character is drawn in many pieces. Test its root turn
                    // once per run; each piece still keeps its own pose check.
                    if (thresholds.max_skinned_angle_degrees > 0.0f) {
                        const Matrix predicted = multiply(c, multiply(from.view, from.world));
                        abrupt = rotation_angle_degrees(predicted, multiply(to.view, to.world)) >
                            thresholds.max_skinned_angle_degrees;
                    }
                    const auto same_root = [](const DrawSummary &a, const DrawSummary &b) {
                        return b.skinned && std::memcmp(a.world.data(), b.world.data(), sizeof(Matrix)) == 0 &&
                            std::memcmp(a.view.data(), b.view.data(), sizeof(Matrix)) == 0;
                    };
                    skin_end = i + 1;
                    while (skin_end < older.size() && out.newer_of[skin_end] >= 0 && same_root(from, older[skin_end]) &&
                        same_root(to, newer[static_cast<std::size_t>(out.newer_of[skin_end])]))
                        ++skin_end;
                    coherent = thresholds.coherent_skin_motion && skin_end > i + 1;
                }
            }
            if (abrupt) {
                out.newer_of[i] = Matching::kFollowCamera;
                ++out.rejected_turns;
                continue;
            }
            if (thresholds.max_skinned_pose_motion > 0.0f && from.skin_position_valid && to.skin_position_valid) {
                float squared = 0.0f;
                for (std::size_t row = 0; row < 3u; ++row) {
                    const float predicted = c[row] * from.skin_position[0] + c[4u + row] * from.skin_position[1] +
                        c[8u + row] * from.skin_position[2] + c[12u + row];
                    const float d = to.skin_position[row] - predicted;
                    squared += d * d;
                }
                const float motion = std::sqrt(squared);
                out.max_skinned_motion = std::max(out.max_skinned_motion, motion);
                if (motion > thresholds.max_skinned_pose_motion) {
                    out.newer_of[i] = Matching::kFollowCamera;
                    ++out.rejected_poses;
                    continue;
                }
            }
            if (thresholds.max_own_motion > 0.0f && distance > thresholds.max_own_motion) {
                // Fast actors can pass the instance limit for many frames
                // (Amatsu's intro). Only trust unambiguous parts of a common
                // root, and keep holding teleports and reused mesh instances.
                // Sand Barioth combat showed sustained steps of 182-195 units.
                if (coherent && distance <= thresholds.max_coherent_skin_motion && shared_[i] == 0u &&
                    slots_[static_cast<std::size_t>(older_slot_[i])].older_count == 1u) {
                    ++out.fast_skin_pairs;
                    if (distance > 180.0f) ++out.extended_skin_pairs;
                    out.max_own_motion = std::max(out.max_own_motion, distance);
                    continue;
                }
                out.newer_of[i] = Matching::kFollowCamera;
                ++out.rejected;
                out.max_rejected_motion = std::max(out.max_rejected_motion, distance);
                if (shared_[i] != 0u) ++out.rejected_shared;
            } else {
                out.max_own_motion = std::max(out.max_own_motion, distance);
            }
        }
    }

    float max_angle = thresholds.max_camera_angle_degrees;
    float max_distance = thresholds.max_camera_distance;
    if (previous_blended_) {
        max_angle = std::clamp(
            previous_angle_degrees_ * thresholds.continuous_growth + thresholds.continuous_angle_margin_degrees,
            max_angle, std::max(max_angle, thresholds.max_continuous_angle_degrees));
        max_distance =
            std::clamp(previous_distance_ * thresholds.continuous_growth + thresholds.continuous_distance_margin,
                max_distance, std::max(max_distance, thresholds.max_continuous_distance));
    }
    if (out.eligible_newer == 0u || out.matched == 0u) {
        out.cut = "nothing to blend";
    } else if (static_cast<float>(out.matched) <
        thresholds.min_matched_fraction * static_cast<float>(std::max(out.eligible_newer, out.eligible_older))) {
        out.cut = "few draws match";
    } else if (out.camera_found && out.camera_angle_degrees > max_angle) {
        out.cut = "camera turned";
    } else if (out.camera_found && out.camera_distance > max_distance) {
        out.cut = "camera moved";
    }
    out.continued = out.cut == nullptr && out.camera_found &&
        (out.camera_angle_degrees > thresholds.max_camera_angle_degrees ||
            out.camera_distance > thresholds.max_camera_distance);
    previous_blended_ = out.cut == nullptr;
    previous_angle_degrees_ = out.camera_found ? out.camera_angle_degrees : 0.0f;
    previous_distance_ = out.camera_found ? out.camera_distance : 0.0f;
    return out;
}

namespace {

// How far a pair of instances may be apart, once the camera's motion is taken
// out, and still count as standing still: a unit, squared.
constexpr float kStillSquared = 1.0f;

} // namespace

void Matcher::pair_nearest_instances(
    const std::vector<DrawSummary> &older, const std::vector<DrawSummary> &newer, const CutThresholds &thresholds) {
    Matching &out = result_;
    const Matrix &c = out.camera;
    done_slot_.assign(slots_.size(), 0u);
    for (std::size_t i = 0; i < older.size(); ++i) {
        const std::int32_t at = older_slot_[i];
        if (at < 0 || done_slot_[static_cast<std::size_t>(at)] != 0u) continue;
        done_slot_[static_cast<std::size_t>(at)] = 1u;
        const Slot &slot = slots_[static_cast<std::size_t>(at)];
        if (slot.newer_count < 2u && slot.older_count < 2u) continue;
        if (slot.newer_count > thresholds.max_nearest_instances || slot.older_count > thresholds.max_nearest_instances)
            continue;
        // Most instances are scenery that stands still, drawn in the same
        // order every frame: when every pair in drawing order is where the
        // camera's motion puts it, that order is kept without a search.
        if (slot.older_count == slot.newer_count) {
            bool still = true;
            for (std::int32_t k = slot.older_first; k >= 0 && still; k = older_next_[static_cast<std::size_t>(k)]) {
                const std::int32_t partner = out.newer_of[static_cast<std::size_t>(k)];
                still = partner >= 0 &&
                    distance_squared(c, older[static_cast<std::size_t>(k)], newer[static_cast<std::size_t>(partner)]) <=
                        kStillSquared;
            }
            if (still) continue;
        }
        instance_older_.clear();
        instance_newer_.clear();
        for (std::int32_t k = slot.older_first; k >= 0; k = older_next_[static_cast<std::size_t>(k)])
            instance_older_.push_back(k);
        for (std::int32_t k = slot.first; k >= 0; k = next_[static_cast<std::size_t>(k)]) instance_newer_.push_back(k);
        // Every pair's distance in the newer frame's eye space, with the
        // older instance carried there by the camera's motion; the nearest
        // pairs are taken first.
        candidates_.clear();
        for (std::size_t a = 0; a < instance_older_.size(); ++a) {
            const DrawSummary &from = older[static_cast<std::size_t>(instance_older_[a])];
            for (std::size_t b = 0; b < instance_newer_.size(); ++b)
                candidates_.push_back({distance_squared(c, from, newer[static_cast<std::size_t>(instance_newer_[b])]),
                    static_cast<std::int32_t>(a), static_cast<std::int32_t>(b)});
        }
        // Ties keep drawing order, so instances that stand still pair as before.
        std::sort(candidates_.begin(), candidates_.end(), [](const Candidate &x, const Candidate &y) {
            if (x.distance != y.distance) return x.distance < y.distance;
            if (x.older != y.older) return x.older < y.older;
            return x.newer < y.newer;
        });
        std::vector<std::int32_t> &partner = instance_partner_;
        std::vector<std::uint8_t> &taken = instance_taken_;
        partner.assign(instance_older_.size(), Matching::kNoPartner);
        taken.assign(instance_newer_.size(), 0u);
        std::size_t left = std::min(instance_older_.size(), instance_newer_.size());
        for (const Candidate &candidate : candidates_) {
            if (left == 0u) break;
            const auto a = static_cast<std::size_t>(candidate.older);
            const auto b = static_cast<std::size_t>(candidate.newer);
            if (partner[a] != Matching::kNoPartner || taken[b] != 0u) continue;
            partner[a] = instance_newer_[b];
            taken[b] = 1u;
            --left;
        }
        for (std::size_t a = 0; a < instance_older_.size(); ++a) {
            std::int32_t &was = out.newer_of[static_cast<std::size_t>(instance_older_[a])];
            if (was == partner[a]) continue;
            if (was >= 0) --out.matched;
            if (partner[a] >= 0) ++out.matched;
            was = partner[a];
            ++out.repaired;
        }
    }
}

Matrix blend_affine(const Matrix &a, const Matrix &b, float t, bool stable_turns) noexcept {
    if (t == 0.0f) return a;
    if (t == 1.0f) return b;
    Matrix out = blend_linear(a, b, t);
    std::array<float, 3> from_lengths{}, to_lengths{}, wanted_lengths{};
    bool sharp = false;
    for (std::uint32_t column = 0; column < 3u; ++column) {
        const std::size_t at = column * 4u;
        const float from = length3(a.data() + at), to = length3(b.data() + at);
        from_lengths[column] = from;
        to_lengths[column] = to;
        wanted_lengths[column] = from * (1.0f - t) + to * t;
        const float alignment = a[at] * b[at] + a[at + 1u] * b[at + 1u] + a[at + 2u] * b[at + 2u];
        sharp = sharp || alignment < 0.5f * from * to;
        float *axis = out.data() + at;
        const float length = length3(axis);
        if (length < 1e-12f) continue;
        const float scale = wanted_lengths[column] / length;
        for (std::uint32_t row = 0; row < 3u; ++row) axis[row] *= scale;
    }
    if (!stable_turns || !sharp) return out;

    // Opposing basis vectors cancel in a linear blend. Turn the whole basis
    // along its rotation instead, keeping translation and each scale linear.
    // Small changes retain the existing inexpensive normalized blend.
    Matrix before{}, after{};
    before[15] = after[15] = 1.0f;
    for (std::size_t column = 0; column < 3u; ++column) {
        const float from = from_lengths[column], to = to_lengths[column];
        if (!(from > 1e-12f && to > 1e-12f) || !std::isfinite(from) || !std::isfinite(to)) return out;
        for (std::size_t row = 0; row < 3u; ++row) {
            const std::size_t at = column * 4u + row;
            before[at] = a[at] / from;
            after[at] = b[at] / to;
        }
    }
    Matrix inverse{};
    if (!affine_inverse(before, inverse)) return out;
    const Matrix relative = multiply(after, inverse);
    const RigidMotion turn = rigid_motion(relative);
    if (!turn.valid) return out;
    const Matrix whole = rigid_at(turn, 1.0f);
    // A change of handedness or shear is not a rotation. Preserve the old
    // blend for these rather than replacing it with a different transform.
    for (std::size_t column = 0; column < 3u; ++column)
        for (std::size_t row = 0; row < 3u; ++row) {
            const std::size_t at = column * 4u + row;
            if (std::fabs(whole[at] - relative[at]) > 1e-3f) return out;
        }
    const Matrix rotated = multiply(rigid_at(turn, t), before);
    for (std::size_t column = 0; column < 3u; ++column)
        for (std::size_t row = 0; row < 3u; ++row)
            out[column * 4u + row] = rotated[column * 4u + row] * wanted_lengths[column];
    return out;
}

Matrix multiply(const Matrix &a, const Matrix &b) noexcept {
    Matrix out{};
    for (std::uint32_t column = 0; column < 4u; ++column) {
        for (std::uint32_t row = 0; row < 4u; ++row) {
            float sum = 0.0f;
            for (std::uint32_t k = 0; k < 4u; ++k) sum += a[k * 4u + row] * b[column * 4u + k];
            out[column * 4u + row] = sum;
        }
    }
    return out;
}

Matrix blend_linear(const Matrix &a, const Matrix &b, float t) noexcept {
    Matrix out{};
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = a[i] + (b[i] - a[i]) * t;
    return out;
}

float rotation_angle_degrees(const Matrix &a, const Matrix &b) noexcept {
    // trace(Ra^T Rb) = 1 + 2 cos(angle) for two rotations; the columns are
    // normalised first so a uniform scale does not read as a turn.
    float trace = 0.0f;
    for (std::uint32_t column = 0; column < 3u; ++column) {
        const float *x = a.data() + column * 4u;
        const float *y = b.data() + column * 4u;
        const float lengths = length3(x) * length3(y);
        if (lengths < 1e-12f) return 180.0f;
        trace += (x[0] * y[0] + x[1] * y[1] + x[2] * y[2]) / lengths;
    }
    const float cosine = std::clamp((trace - 1.0f) * 0.5f, -1.0f, 1.0f);
    return std::acos(cosine) * 180.0f / kPi;
}

float blend_offset(float from, float to, float t, float max_scroll) noexcept {
    return scrolls(from, to, max_scroll) ? from + (to - from) * t : from;
}

bool affine_inverse(const Matrix &m, Matrix &out) noexcept {
    // The 3x3 part by its adjugate; column-major, element (row, column) at
    // column * 4 + row.
    const auto at = [&](int row, int column) { return m[static_cast<std::size_t>(column * 4 + row)]; };
    const float c00 = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
    const float c01 = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
    const float c02 = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
    const float determinant = at(0, 0) * c00 + at(0, 1) * c01 + at(0, 2) * c02;
    if (!(std::fabs(determinant) > 1e-12f)) return false;
    const float f = 1.0f / determinant;
    Matrix r{};
    const auto set = [&](int row, int column, float value) { r[static_cast<std::size_t>(column * 4 + row)] = value; };
    set(0, 0, c00 * f);
    set(1, 0, c01 * f);
    set(2, 0, c02 * f);
    set(0, 1, (at(0, 2) * at(2, 1) - at(0, 1) * at(2, 2)) * f);
    set(1, 1, (at(0, 0) * at(2, 2) - at(0, 2) * at(2, 0)) * f);
    set(2, 1, (at(0, 1) * at(2, 0) - at(0, 0) * at(2, 1)) * f);
    set(0, 2, (at(0, 1) * at(1, 2) - at(0, 2) * at(1, 1)) * f);
    set(1, 2, (at(0, 2) * at(1, 0) - at(0, 0) * at(1, 2)) * f);
    set(2, 2, (at(0, 0) * at(1, 1) - at(0, 1) * at(1, 0)) * f);
    for (int row = 0; row < 3; ++row) {
        float sum = 0.0f;
        for (int k = 0; k < 3; ++k)
            sum += r[static_cast<std::size_t>(k * 4 + row)] * m[static_cast<std::size_t>(12 + k)];
        set(row, 3, -sum);
    }
    r[15] = 1.0f;
    out = r;
    return true;
}

namespace {

using Vec3 = std::array<float, 3>;

Vec3 cross(const Vec3 &a, const Vec3 &b) noexcept {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float dot(const Vec3 &a, const Vec3 &b) noexcept {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// The rotation by `angle` radians about the unit `axis`, as a 3x3 inside a
// column-major 4x4.
void put_rotation(Matrix &m, const Vec3 &u, float angle) noexcept {
    const float c = std::cos(angle), s = std::sin(angle), k = 1.0f - c;
    m[0] = c + u[0] * u[0] * k;
    m[1] = u[1] * u[0] * k + u[2] * s;
    m[2] = u[2] * u[0] * k - u[1] * s;
    m[4] = u[0] * u[1] * k - u[2] * s;
    m[5] = c + u[1] * u[1] * k;
    m[6] = u[2] * u[1] * k + u[0] * s;
    m[8] = u[0] * u[2] * k + u[1] * s;
    m[9] = u[1] * u[2] * k - u[0] * s;
    m[10] = c + u[2] * u[2] * k;
}

} // namespace

RigidMotion rigid_motion(const Matrix &m) noexcept {
    RigidMotion motion{};
    if (!affine_inverse(m, motion.inverse)) return motion;
    // The nearest rotation's quaternion, from the columns normalised.
    std::array<Vec3, 3> column{};
    for (std::size_t c = 0; c < 3u; ++c) {
        const float length = length3(m.data() + c * 4u);
        if (length < 1e-12f) return motion;
        for (std::size_t r = 0; r < 3u; ++r) column[c][r] = m[c * 4u + r] / length;
    }
    const float trace = column[0][0] + column[1][1] + column[2][2];
    float w = 0.0f, x = 0.0f, y = 0.0f, z = 0.0f;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        w = 0.25f * s;
        x = (column[1][2] - column[2][1]) / s;
        y = (column[2][0] - column[0][2]) / s;
        z = (column[0][1] - column[1][0]) / s;
    } else if (column[0][0] > column[1][1] && column[0][0] > column[2][2]) {
        const float s = std::sqrt(1.0f + column[0][0] - column[1][1] - column[2][2]) * 2.0f;
        w = (column[1][2] - column[2][1]) / s;
        x = 0.25f * s;
        y = (column[1][0] + column[0][1]) / s;
        z = (column[2][0] + column[0][2]) / s;
    } else if (column[1][1] > column[2][2]) {
        const float s = std::sqrt(1.0f + column[1][1] - column[0][0] - column[2][2]) * 2.0f;
        w = (column[2][0] - column[0][2]) / s;
        x = (column[1][0] + column[0][1]) / s;
        y = 0.25f * s;
        z = (column[2][1] + column[1][2]) / s;
    } else {
        const float s = std::sqrt(1.0f + column[2][2] - column[0][0] - column[1][1]) * 2.0f;
        w = (column[0][1] - column[1][0]) / s;
        x = (column[2][0] + column[0][2]) / s;
        y = (column[2][1] + column[1][2]) / s;
        z = 0.25f * s;
    }
    if (w < 0.0f) {
        w = -w;
        x = -x;
        y = -y;
        z = -z;
    }
    const float sine = std::sqrt(x * x + y * y + z * z);
    motion.translation = {m[12], m[13], m[14]};
    motion.angle = 2.0f * std::atan2(sine, w);
    motion.valid = true;
    if (sine < 1e-6f) {
        motion.angle = 0.0f;
        motion.slide = motion.translation;
        return motion;
    }
    motion.axis = {x / sine, y / sine, z / sine};
    const Vec3 &u = motion.axis;
    const Vec3 &p = motion.translation;
    const float along = dot(p, u);
    motion.slide = {u[0] * along, u[1] * along, u[2] * along};
    const Vec3 across{p[0] - motion.slide[0], p[1] - motion.slide[1], p[2] - motion.slide[2]};
    // The point the turn leaves in place: (I - R) c = across, with c on the
    // plane through the origin across the axis.
    const float cotangent = 1.0f / std::tan(0.5f * motion.angle);
    const Vec3 side = cross(u, across);
    motion.centre = {0.5f * (across[0] + cotangent * side[0]), 0.5f * (across[1] + cotangent * side[1]),
        0.5f * (across[2] + cotangent * side[2])};
    return motion;
}

Matrix rigid_at(const RigidMotion &motion, float t) noexcept {
    Matrix out{};
    out[0] = out[5] = out[10] = out[15] = 1.0f;
    if (!motion.valid) return out;
    put_rotation(out, motion.axis, motion.angle * t);
    // x -> R_t (x - c) + c + t * slide
    const Vec3 &c = motion.centre;
    for (std::size_t row = 0; row < 3u; ++row) {
        const float turned = out[row] * c[0] + out[4u + row] * c[1] + out[8u + row] * c[2];
        out[12u + row] = c[row] - turned + t * motion.slide[row];
    }
    return out;
}

Matrix blend_eye(const Matrix &older, const Matrix &newer, const RigidMotion &camera, const Matrix &camera_at_t,
    float t, bool stable_turns) noexcept {
    return EyeMotion(older, newer, camera).at(camera_at_t, t, stable_turns);
}

EyeMotion::EyeMotion(const Matrix &older, const Matrix &newer, const RigidMotion &camera) noexcept
    : from(older), to(newer), fixed(older == newer), follows(camera.valid && !fixed) {
    // The newer transform as the older camera would have seen it.
    if (follows) to = multiply(camera.inverse, newer);
}

Matrix EyeMotion::at(const Matrix &camera_at_t, float t, bool stable_turns) const noexcept {
    if (fixed) return from;
    const Matrix own = blend_affine(from, to, t, stable_turns);
    return follows ? multiply(camera_at_t, own) : own;
}

namespace {

// An animated water layer may change texture pages. Borrow only its
// transform to keep its depth aligned with the other passes. An estimated
// camera can put one layer just in front of the other.
void match_texture_swap(ReplayPlan::Step &step, const ReplayPlan::Step &previous, const DrawSummary &from,
    const std::vector<DrawSummary> &newer) {
    if (!from.eligible || from.skinned || !from.texture_address || !from.count) return;
    // The last matched draw accounts for insertions earlier in the frame.
    const auto candidate = previous.partner < 0
        ? static_cast<std::size_t>(step.member)
        : static_cast<std::size_t>(previous.partner) + (step.member - previous.member);
    if (candidate >= newer.size()) return;
    const auto &to = newer[candidate];
    if (!to.eligible || to.skinned || !to.texture_address || from.texture_address == to.texture_address) return;
    if (from.vertex_address != to.vertex_address || from.index_address != to.index_address ||
        from.vertex_type != to.vertex_type || from.primitive != to.primitive || from.count != to.count ||
        from.world != to.world || from.projection != to.projection)
        return;
    step.partner = static_cast<std::int32_t>(candidate);
    step.texture_swap = true;
}

void mark_transform_changes(ReplayPlan::Step &step, const ReplayPlan::Step &previous,
    const std::vector<DrawSummary> &older, const std::vector<DrawSummary> &newer) {
    if (previous.partner < 0) {
        step.projection = step.world = step.eye = true;
        return;
    }
    const auto &from = older[step.member], &to = newer[static_cast<std::size_t>(step.partner)];
    const auto &last_from = older[previous.member], &last_to = newer[static_cast<std::size_t>(previous.partner)];
    const auto changed = [&](Matrix DrawSummary::*field) {
        return std::memcmp(&(from.*field), &(last_from.*field), sizeof(Matrix)) != 0 ||
            std::memcmp(&(to.*field), &(last_to.*field), sizeof(Matrix)) != 0;
    };
    step.projection = changed(&DrawSummary::projection);
    step.world = changed(&DrawSummary::world);
    step.eye = step.world || changed(&DrawSummary::view);
}

} // namespace

void ReplayPlan::clear() noexcept {
    steps_.clear();
    eyes_.clear();
}

void ReplayPlan::begin(bool cache) noexcept {
    if (!cache) clear();
    cache_ = cache;
    step_ = eye_ = 0;
    previous_ = {};
}

ReplayPlan::Step ReplayPlan::next(std::uint32_t first, std::uint32_t count, const Matching &matching,
    const std::vector<DrawSummary> &older, const std::vector<DrawSummary> &newer, bool follow_unmatched,
    bool stable_layers) {
    if (step_ < steps_.size()) return steps_[step_++];
    Step step{};
    step.member = first;
    for (auto i = first; i < first + count; ++i) {
        if (matching.newer_of[i] < 0) continue;
        step.member = i;
        step.partner = matching.newer_of[i];
        break;
    }
    // Never override a motion rejection or a match from another group member.
    if (stable_layers && follow_unmatched && step.partner < 0 && matching.newer_of[first] == Matching::kNoPartner)
        match_texture_swap(step, previous_, older[first], newer);
    if (step.partner < 0) {
        step.follow = follow_unmatched && older[first].eligible;
        // A camera-only draw disturbs the current transform. A 2D
        // overlay has its own push constants and leaves it reusable.
        if (step.follow) previous_ = {};
    } else {
        mark_transform_changes(step, previous_, older, newer);
        previous_ = step;
    }
    if (cache_) {
        steps_.push_back(step);
        ++step_;
    }
    return step;
}

Matrix ReplayPlan::eye_at(const DrawSummary &from, const DrawSummary &to, const RigidMotion &camera,
    const Matrix &camera_at_t, float t, bool stable_turns) {
    if (eye_ < eyes_.size()) return eyes_[eye_++].at(camera_at_t, t, stable_turns);
    const Matrix a = multiply(from.view, from.world), b = multiply(to.view, to.world);
    if (!cache_) return blend_eye(a, b, camera, camera_at_t, t, stable_turns);
    ++eye_;
    return eyes_.emplace_back(a, b, camera).at(camera_at_t, t, stable_turns);
}

} // namespace mhp3rd::gpu::interpolation
