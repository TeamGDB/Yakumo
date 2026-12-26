#include "game/weapon_state.hpp"

#include "game/equipment_models.hpp"
#include "game/control_context.hpp"
#include "game/game_data.hpp"
#include "game/guest_ram.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace mhp3rd::game::weapon {
namespace {
Posture posture = Posture::Unknown;
bool scoped{};
bool gunlance_guard{};
std::optional<LongSwordActions> actions;
std::optional<ComboWindow> combo;
std::optional<HornNotes> horn_notes;
bool mapped(const Ram &ram, std::uint32_t address, std::size_t size) {
    return address >= 0x08800000u && address < 0x0C000000u && !(address & 3u) && size <= 0x0C000000u - address &&
        ram.contains(address, size);
}
std::optional<Equipped> &snapshot() {
    static std::optional<Equipped> value;
    return value;
}
std::optional<Equipped> character_weapon(const Ram &ram) {
    const auto piece = carried_weapon(ram);
    if (!piece || piece->id == 0u) return std::nullopt;
    // carried_weapon rejects armor, the unused kind 10 and unknown kinds.
    return Equipped{static_cast<Type>(piece->kind), piece->id};
}

std::uint32_t local_actor(const Ram &ram) {
    if (control_context::read(ram).scene != control_context::Scene::Quest) return 0u;
    // NPJB-40001: the camera calls the six-slot actor lookup at 0x088B6B30.
    // Validate its table access and the camera's test of actor +0x27C bit 3.
    if (!ram.contains(0x088B6B68u, 4u) || ram.load32(0x088B6B68u) != 0x8C420008u || !ram.contains(0x088E49C8u, 4u) ||
        ram.load32(0x088E49C8u) != 0x30420008u || !ram.contains(0x09FBE794u, 4u))
        return 0u;
    const auto table = ram.load32(0x09FBE794u);
    if (!mapped(ram, table, 8u + 6u * 4u)) return 0u;
    std::uint32_t local{};
    for (unsigned slot = 0; slot < 6u; ++slot) {
        const auto actor = ram.load32(table + 8u + slot * 4u);
        if (!mapped(ram, actor, 0x280u) || ram.load16(actor + 0x60u) != 0u) continue;
        const auto vtable = ram.load32(actor);
        if (!mapped(ram, vtable, 0xACu) || ram.load32(vtable + 0xA8u) != 0x088A58DCu) continue;
        if (local && local != actor) return 0u;
        local = actor;
    }
    return local;
}

std::optional<Equipped> actor_weapon(const Ram &ram, std::uint32_t actor) {
    // The quest initializer copies the weapon to +0x488 and separately
    // stores kind - 5 at +0x62. The copy has no reliable inventory used flag.
    if (!actor || !mapped(ram, actor, 0x48Cu) || control_context::read(ram).interface_open ||
        !ram.contains(0x088A6DD0u, 20u) || ram.load32(0x088A6DD0u) != 0xAE020488u ||
        ram.load32(0x088A6DE0u) != 0xA2020062u)
        return std::nullopt;
    const auto kind = ram.load8(actor + 0x489u);
    const auto id = ram.load16(actor + 0x48Au);
    if (!id || !is_weapon(kind) || ram.load8(actor + 0x62u) != kind - 5u) return std::nullopt;
    return Equipped{static_cast<Type>(kind), id};
}

Posture actor_posture(const Ram &ram, std::uint32_t actor) {
    return (ram.load32(actor + 0x27Cu) & 8u) ? Posture::Drawn : Posture::Sheathed;
}
} // namespace

std::optional<Equipped> read(const Ram &ram) {
    if (auto equipped = character_weapon(ram)) return equipped;
    return actor_weapon(ram, local_actor(ram));
}

std::uint32_t hunter_actor(const Ram &ram) {
    // Damage attribution still requires the loaded character record.
    return character_weapon(ram) ? local_actor(ram) : 0u;
}

bool local_dual_blades_drawn(const Ram &ram, std::uint32_t actor) {
    return actor && actor == local_actor(ram) && ram.load8(actor + 0x62u) == static_cast<unsigned>(Type::DualBlades) - 5u &&
        actor_posture(ram, actor) == Posture::Drawn;
}

Posture read_posture(const Ram &ram) {
    const auto actor = local_actor(ram);
    if (!actor || (!character_weapon(ram) && !actor_weapon(ram, actor))) return Posture::Unknown;
    return actor_posture(ram, actor);
}

namespace {
std::optional<HornNotes> read_horn_notes(const Ram &ram, std::uint32_t actor, std::uint16_t equipped_id) {
    // NPJB-40001 caches the equipped horn's note set at 0x088A6E18.
    // The horn attack handler at 0x0A250E64 indexes three bytes per set.
    if (!mapped(ram, actor, 0x5BCu) || ram.load8(actor + 0x62u) != static_cast<unsigned>(Type::HuntingHorn) - 5u)
        return std::nullopt;
    const auto id = ram.load16(actor + 0x48Au);
    if (id && (id != equipped_id || ram.load8(actor + 0x489u) != static_cast<unsigned>(Type::HuntingHorn)))
        return std::nullopt;
    const auto set = ram.load8(actor + 0x5BBu);
    const auto at = 0x089E8398u + 3u * set;
    if (set >= 50u || !ram.contains(at, 3u)) return std::nullopt;
    const auto first = ram.load8(at), second = ram.load8(at + 1u), third = ram.load8(at + 2u);
    if (first < 1u || first > 2u || second < 3u || second > 8u || third < 3u || third > 8u || second == third)
        return std::nullopt;
    return HornNotes{static_cast<HornNote>(first), static_cast<HornNote>(second), static_cast<HornNote>(third)};
}

bool action_table_supported(const Ram &ram, std::uint32_t actor, Type type) {
    if (!actor || !ram.contains(actor, 0x14B4u) || ram.load8(actor + 0x62u) != static_cast<unsigned>(type) - 5u ||
        !(ram.load32(actor + 0x27Cu) & 8u))
        return false;
    // NPJB-40001's action-table dispatcher, request predicate and animation accessor.
    return ram.contains(0x0A10A3CCu, 4u) && ram.load32(0x0A10A3CCu) == 0x8C8214A8u && ram.contains(0x0A10790Cu, 4u) &&
        ram.load32(0x0A10790Cu) == 0x8C620304u && ram.contains(0x088A687Cu, 4u) &&
        ram.load32(0x088A687Cu) == 0x24820F80u && ram.load32(ram.load32(actor) + 0x44u) == 0x088A687Cu;
}

struct Animation {
    float duration, next;
};
std::optional<Animation> animation(const Ram &ram, std::uint32_t actor) {
    const auto real = [&](std::uint32_t offset) { return std::bit_cast<float>(ram.load32(actor + offset)); };
    const float frame = real(0x0F84u), step = real(0x0F8Cu), duration = real(0x0F94u);
    if (!std::isfinite(frame) || !std::isfinite(step) || !std::isfinite(duration) || frame < 0 || step < 0 ||
        duration <= 0 || frame > duration)
        return std::nullopt;
    const auto flags = ram.load16(actor + 0x0FD0u);
    const bool stopped = (flags & 2u) || static_cast<std::int32_t>(ram.load32(actor + 0x0FC8u)) > 0 ||
        (ram.load32(actor + 0x0FA8u) == 1u && !(ram.load32(actor + 0x0FC0u) & 1u));
    return Animation{duration, std::min(frame + (stopped ? 0.f : step), duration)};
}

std::optional<bool> in_window(const Ram &ram, std::uint32_t actor, std::uint32_t entry, Animation motion) {
    const auto threshold = [&](unsigned offset, unsigned override_offset) {
        const auto replacement = ram.load16(actor + override_offset);
        return replacement ? static_cast<int>(replacement)
                           : static_cast<int>(static_cast<std::int16_t>(ram.load16(entry + offset)));
    };
    const int first = threshold(16u, 0x14ACu), last = threshold(18u, 0x14B0u), buffer = threshold(20u, 0x14AEu);
    if (first >= 999 || last >= 999 || buffer < 0 || buffer >= 999) return std::nullopt;
    const float begin = (first < 0 ? motion.duration + first : static_cast<float>(first)) - buffer;
    const float end = last == 0 ? motion.duration
        : last < 0              ? motion.duration + last
                                : std::min(motion.duration, static_cast<float>(last));
    if (end < 0 || begin > end) return std::nullopt;
    return motion.next >= begin && motion.next <= end;
}

enum class Requirement { Met, Unmet, Conditional, Unknown };
Requirement requirement(const Ram &ram, std::uint32_t actor, Type type, unsigned condition) {
    // The dispatcher tests Demon / Archdemon mode and the signed Switch Gauge
    // directly. Leave virtual checks (notes, shells, ammo) to the game.
    if (type == Type::DualBlades && (condition == 62u || condition == 63u)) {
        const auto mask = condition == 62u ? 0x10u : 0x200u;
        return (ram.load32(actor + 0x27Cu) & mask) ? Requirement::Met : Requirement::Unmet;
    }
    if (type == Type::SwitchAxe && (condition == 45u || condition == 53u)) {
        if (!mapped(ram, actor, 0x153Eu)) return Requirement::Unknown;
        const auto gauge = static_cast<std::int16_t>(ram.load16(actor + 0x153Cu));
        return (condition == 45u ? gauge > 0 : gauge < 42) ? Requirement::Met : Requirement::Unmet;
    }
    if (type == Type::HuntingHorn && condition == 64u) return Requirement::Conditional;
    if (type == Type::Gunlance && (condition == 16u || (condition >= 58u && condition <= 60u)))
        return Requirement::Conditional;
    if ((type == Type::LightBowgun || type == Type::HeavyBowgun) &&
        (condition == 0u || (condition >= 14u && condition <= 16u) || condition == 67u || condition == 71u ||
            condition == 72u))
        return Requirement::Conditional;
    return Requirement::Unknown;
}

std::optional<ComboWindow> read_combo_window(const Ram &ram, std::uint32_t actor, Equipped weapon, bool &guard_ready) {
    const auto type = weapon.type;
    if (!action_table_supported(ram, actor, type) || control_context::read(ram).interface_open) return std::nullopt;
    const auto id = ram.load16(actor + 0x48Au);
    if (id && (id != weapon.id || ram.load8(actor + 0x489u) != static_cast<unsigned>(type))) return std::nullopt;

    const auto flags = ram.load32(actor + 0x220u);
    const auto state = flags & 0xFFu;
    const bool walking = state == 8u && (flags & 0x1000u) && ram.load8(actor + 0x18Cu) == 1u &&
        ram.load8(actor + 0x18Du) == 0u;
    const bool combo_state = state == 0u || state == 9u || walking;
    // Guard is identified by its own table, independently of attack and movement hints.
    if (!combo_state && type != Type::Gunlance) return std::nullopt;
    const auto table = ram.load32(actor + 0x14A8u);
    if (table < 0x08800000u || table >= 0x0C000000u || (table & 1u) ||
        static_cast<std::int8_t>(ram.load8(actor + 0x1475u)) > 0)
        return std::nullopt;
    const auto motion = animation(ram, actor);
    if (!motion) return std::nullopt;
    const bool gun = type == Type::LightBowgun || type == Type::HeavyBowgun;
    ComboWindow result;
    bool has_request = false;
    bool ready = false;
    bool full_reload = false, guarded_thrust = false, wyvern_fire = false;
    for (unsigned row = 0; row < 48u; ++row) {
        const auto entry = table + row * 22u;
        if (entry > 0x0C000000u - 22u || !ram.contains(entry, 22u)) return std::nullopt;
        const auto kind = ram.load16(entry);
        if (kind == 0xFFu) {
            guard_ready = full_reload && guarded_thrust && wyvern_fire;
            // Utility-only lists and stale recoveries cannot certify idle/moving input.
            if (!combo_state || !has_request || (state != 9u && !ready)) return std::nullopt;
            result.conditional &= ~result.open;
            return result;
        }
        if (kind != 4u && kind != 0x84u) continue;
        const auto selector = ram.load16(entry + 6u);
        const auto predicate = selector & 0x3FFFu;
        // Automatic transitions and common controls do not use weapon requests.
        if (predicate == 0u || predicate == 8u || predicate == 22u) continue;
        if ((predicate != 25u && predicate != 26u && predicate != 29u) || (selector & 0x4000u) ||
            (kind == 0x84u && !gun))
            return std::nullopt;
        const auto request = ram.load16(entry + 8u);
        const auto direction = ram.load16(entry + 12u);
        const auto condition = ram.load16(entry + 14u);
        if (request >= 64u || ram.load16(entry + 10u) || (!(selector & 0x8000u) && condition) ||
            (predicate == 26u ? (!direction || (direction & ~0x3E00u)) : direction != 0u))
            return std::nullopt;
        const auto check = (selector & 0x8000u) ? requirement(ram, actor, type, condition) : Requirement::Met;
        const auto active = in_window(ram, actor, entry, *motion);
        if (!active || check == Requirement::Unknown) return std::nullopt;
        has_request = true;
        if (!*active || check == Requirement::Unmet) continue;
        // The ready tables have an untimed request 0 (melee) or 6 (bowguns).
        // Hunting Horn splits its first note into moving and stationary attacks.
        const bool primary = type == Type::HuntingHorn
            ? (request == 0u && selector == 29u) || (request == 1u && selector == 25u)
            : request == (gun ? 6u : 0u) && selector == 25u;
        if ((primary || type == Type::Gunlance) && !ram.load16(entry + 16u) && !ram.load16(entry + 18u) &&
            !ram.load16(entry + 20u)) {
            ready |= primary;
            if (type == Type::Gunlance) {
                // Both guard lists pair the untimed reload (action 21) with the two
                // guarded attacks. A timed follow-up reuses request 12 for action 22.
                full_reload |= request == 12u && selector == 0x8019u && condition == 16u && ram.load16(entry + 2u) == 21u;
                guarded_thrust |= request == 7u && selector == 25u;
                wyvern_fire |= request == 17u && selector == 25u;
            }
        }
        // Predicates 26 and 29 also consult directional input at dispatch.
        const bool conditional = predicate != 25u || kind == 0x84u || check == Requirement::Conditional;
        (conditional ? result.conditional : result.open) |= std::uint64_t{1} << request;
    }
    return std::nullopt;
}
} // namespace

std::optional<LongSwordActions> read_actions(const Ram &ram) {
    const auto equipped = read(ram);
    if (!equipped || equipped->type != Type::LongSword || control_context::read(ram).interface_open)
        return std::nullopt;
    const auto actor = local_actor(ram);
    if (!action_table_supported(ram, actor, Type::LongSword)) return std::nullopt;
    LongSwordActions result;
    const auto action_flags = ram.load32(actor + 0x220u);
    const auto state = action_flags & 0xFFu;
    if (state == 8u) {
        // Draw, sheathe and evade can retain stale routes. Drawn movement (action 1, subaction 0)
        // shares this low byte but sets bit 12 and installs the idle attack table at 0x0A12E714.
        if (!(action_flags & 0x1000u) || ram.load8(actor + 0x18Cu) != 1u || ram.load8(actor + 0x18Du) != 0u)
            return result;
    } else if (state != 0u && state != 9u) {
        return std::nullopt;
    }
    const auto table = ram.load32(actor + 0x14A8u);
    // The original dispatcher also refuses a missing/suspended transition table.
    if (!table || static_cast<std::int8_t>(ram.load8(actor + 0x1475u)) > 0) return result;
    if (table < 0x08800000u || table >= 0x0C000000u || (table & 1u)) return std::nullopt;
    const auto motion = animation(ram, actor);
    if (!motion) return std::nullopt;
    for (unsigned row = 0; row < 48u; ++row) {
        const auto entry = table + row * 22u;
        if (entry >= 0x0C000000u || !ram.contains(entry, 22u)) return std::nullopt;
        const auto kind = ram.load16(entry);
        if (kind == 0xFFu) return result;
        // Only ordinary weapon-input routes: utility/automatic/guard predicates
        // are not substituted for main-selector attacks.
        if (kind != 4u || (ram.load16(entry + 6u) & 0x3FFFu) != 25u) continue;
        const unsigned request = ram.load16(entry + 8u);
        constexpr std::uint32_t strike = (1u << 0) | (1u << 3) | (1u << 8);
        constexpr std::uint32_t thrust = (1u << 2) | (1u << 5) | (1u << 14);
        constexpr std::uint32_t fade = (1u << 1) | (1u << 4);
        if (request >= 32u || !(((strike | thrust | fade | (3u << 17)) >> request) & 1u)) continue;
        if (ram.load16(entry + 0x0Au) || ram.load16(entry + 0x0Cu) || ram.load16(entry + 0x0Eu))
            return std::nullopt; // An additional unverified condition must not block a valid gesture.
        const auto active = in_window(ram, actor, entry, *motion);
        if (!active) return std::nullopt;
        if (!*active) continue;
        result.strike |= ((strike >> request) & 1u) != 0;
        result.thrust |= ((thrust >> request) & 1u) != 0;
        result.fade |= ((fade >> request) & 1u) != 0;
        result.left |= request == 17u;
        result.right |= request == 18u;
    }
    return std::nullopt; // No sentinel within the game's bounded row capacity.
}
std::optional<LongSwordActions> current_actions() {
    return actions;
}

std::optional<ComboWindow> current_combo_window() {
    return combo;
}

Posture current_posture() {
    return posture;
}

std::optional<HornNotes> current_horn_notes() {
    return horn_notes;
}

bool scope_active() {
    return scoped;
}

bool gunlance_guard_ready() {
    return gunlance_guard;
}

bool refresh(const Ram &ram) {
    const auto actor = local_actor(ram);
    auto next = character_weapon(ram);
    if (!next) next = actor_weapon(ram, actor);
    posture = actor && next ? actor_posture(ram, actor) : Posture::Unknown;
    // Match game_camera's hunter extent and the scope flag tested at 0x088E4DCC.
    scoped = next && posture == Posture::Drawn && (next->type == Type::LightBowgun || next->type == Type::HeavyBowgun) &&
        mapped(ram, actor, 0x1458u) && ram.load8(actor + 0x62u) == static_cast<unsigned>(next->type) - 5u &&
        (ram.load32(actor + 0xBB0u) & 0x1000u) != 0u;
    horn_notes = next && next->type == Type::HuntingHorn && posture == Posture::Drawn
        ? read_horn_notes(ram, actor, next->id) : std::nullopt;
    actions = next && next->type == Type::LongSword && posture == Posture::Drawn ? read_actions(ram) : std::nullopt;
    gunlance_guard = false;
    combo = next && next->type != Type::LongSword && next->type != Type::Bow && posture == Posture::Drawn
        ? read_combo_window(ram, actor, *next, gunlance_guard)
        : std::nullopt;
    auto &previous = snapshot();
    const bool changed = previous != next;
    previous = next;
    return changed;
}

std::optional<Equipped> current() {
    return snapshot();
}

} // namespace mhp3rd::game::weapon
