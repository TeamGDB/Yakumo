#include "input/adaptive_attack.hpp"

#include <algorithm>
#include <cmath>

namespace mhp3rd::input::touch {

bool weapon_profile(AttackProfile profile) {
    return profile >= AttackProfile::LongSword && profile <= AttackProfile::Bow;
}
bool ranged_profile(AttackProfile profile) {
    return profile == AttackProfile::LightBowgun || profile == AttackProfile::HeavyBowgun ||
        profile == AttackProfile::Bow;
}
AttackProfile secondary_profile(AttackProfile profile) {
    using P = AttackProfile;
    switch (profile) {
    case P::SwordAndShield:
        return P::Guard;
    case P::GreatSword:
        return P::GreatSwordGuard;
    case P::Hammer:
        return P::HammerCharge;
    case P::DualBlades:
        return P::DemonToggle;
    case P::HuntingHorn:
    case P::SwitchAxe:
        return P::WeaponAction;
    case P::LightBowgun:
    case P::HeavyBowgun:
        return P::BowgunAim;
    case P::Lance:
        return P::LanceGuard;
    case P::Gunlance:
        return P::GunlanceGuard;
    case P::Bow:
        return P::Aim;
    default:
        return P::Off;
    }
}
namespace {
bool is_flick(AttackDirection d) {
    return d >= AttackDirection::Up && d <= AttackDirection::Right;
}
bool guard_selector(AttackProfile p) {
    return p == AttackProfile::Guard || p == AttackProfile::LanceGuard || p == AttackProfile::GunlanceGuard;
}
bool captured_r(AttackProfile p) {
    return p == AttackProfile::HammerCharge || p == AttackProfile::DemonToggle || p == AttackProfile::GreatSwordGuard ||
        p == AttackProfile::WeaponAction || p == AttackProfile::Aim;
}

// Each flick is one native button chord. Keep the arrows and emitted buttons
// on the same table so unused directions cannot trigger a different attack.
struct Flicks {
    std::uint16_t up, down, left, right;
};
constexpr Flicks flicks(AttackProfile profile) {
    using P = AttackProfile;
    constexpr std::uint16_t triangle = 0x1000u, circle = 0x2000u, both = triangle | circle;
    constexpr std::uint16_t select = 0x0001u, guard = 0x0200u;
    switch (profile) {
    case P::LongSword:
        return {circle, both, both, both};
    case P::GreatSword:
        return {triangle, both, select, circle};
    case P::SwordAndShield:
        return {both, circle, circle, select};
    case P::DualBlades:
        return {both, 0, circle, circle};
    case P::Hammer:
        return {0, 0, 0, circle};
    case P::HuntingHorn:
        return {both, select, both, circle};
    case P::Lance:
        return {circle, select, 0, both};
    case P::Gunlance:
        return {both, guard | both, 0, circle};
    case P::SwitchAxe:
        return {select, both, 0, circle};
    case P::LightBowgun:
        return {select, 0, 0, 0};
    case P::HeavyBowgun:
        return {select, 0, both, 0};
    case P::Bow:
        return {circle, 0, 0, 0};
    case P::BowgunAim:
        return {guard, 0, 0, 0};
    case P::Guard:
        return {0, guard | triangle, guard | circle, guard | circle};
    case P::LanceGuard:
        return {guard | triangle, 0, guard | triangle, guard | circle};
    case P::GunlanceGuard:
        return {0, 0, guard | triangle, 0};
    default:
        return {};
    }
}
} // namespace
std::uint8_t gesture_directions(AttackProfile profile) {
    const auto routes = flicks(profile);
    const auto bit = [](AttackDirection d) { return 1u << static_cast<unsigned>(d); };
    return static_cast<std::uint8_t>((routes.up ? bit(AttackDirection::Up) : 0u) |
        (routes.down ? bit(AttackDirection::Down) : 0u) | (routes.left ? bit(AttackDirection::Left) : 0u) |
        (routes.right ? bit(AttackDirection::Right) : 0u));
}

bool AdaptiveAttack::begin(std::uint64_t id, Point at, float radius, std::uint64_t ms, AttackProfile profile) {
    if (owner_ || !std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(radius) || radius <= 0.0f)
        return false;
    profile_ = profile;
    bow_hold_ = false;
    owner_ = id;
    origin_ = at;
    threshold_ = std::max(6.0f, radius * 0.42f);
    started_ = ms;
    selected_ = AttackDirection::Pending;
    pulse_ = AttackDirection::None;
    return true;
}

void AdaptiveAttack::move(std::uint64_t id, Point at, std::uint64_t ms) {
    if (owner_ != id) return;
    const float x = at.x - origin_.x;
    const float y = at.y - origin_.y;
    if (!std::isfinite(x) || !std::isfinite(y) || ms < started_) {
        clear();
        return;
    }
    // A Bow flick may add Circle without dropping an already-held Triangle.
    // This preserves native charge/Arc Shot handling instead of predicting it.
    if (profile_ == AttackProfile::Bow &&
        (selected_ == AttackDirection::Pending || selected_ == AttackDirection::Primary) && -y >= threshold_ &&
        -y > std::abs(x)) {
        selected_ = AttackDirection::Up;
        bow_hold_ = ms - started_ >= kHoldMs;
        return;
    }
    if (selected_ != AttackDirection::Pending) return;
    // A held charge must not discharge when the finger drifts off its circle.
    // Mode switching is a button, not another attack selector.
    if (captured_r(profile_)) return;
    // Upward shield motion keeps guarding; evade has its own button. Do not
    // consume the contact, so the player can still choose a shield attack.
    if (profile_ == AttackProfile::Guard && -y >= threshold_ && -y >= std::abs(x)) return;
    // A long press has already selected the primary action. It cannot turn
    // into another attack on a later motion event.
    if (!guard_selector(profile_) && profile_ != AttackProfile::BowgunAim && ms - started_ >= kHoldMs) {
        selected_ = AttackDirection::Primary;
    } else if (std::hypot(x, y) >= threshold_) {
        if (std::abs(x) > std::abs(y))
            selected_ = x < 0.0f ? AttackDirection::Left : AttackDirection::Right;
        else
            selected_ = y < 0.0f ? AttackDirection::Up : AttackDirection::Down;
    }
    // Check a new flick once. Closing the window after the game accepts it
    // must not release an ongoing charge or change a held guard.
    const bool closed =
        swipes_ && is_flick(selected_) && !(swipes_->enabled & (1u << static_cast<unsigned>(selected_)));
    if (selected_ != AttackDirection::Pending && (closed || !allowed(selected_)))
        selected_ = guard_selector(profile_) ? AttackDirection::Pending : AttackDirection::Blocked;
}

void AdaptiveAttack::set_available(std::optional<std::uint8_t> mask) {
    available_ = mask;
    if (profile_ != AttackProfile::LongSword || !mask) return;
    // A window can close and reopen between pad reads. Keep the canceled
    // contact blocked until lift, and discard any canceled release pulse.
    if (is_flick(selected_) && !allowed(selected_)) selected_ = AttackDirection::Blocked;
    if (is_flick(pulse_) && !allowed(pulse_)) pulse_ = AttackDirection::None;
}
bool AdaptiveAttack::allowed(AttackDirection direction) const {
    return direction != AttackDirection::Blocked &&
        (!is_flick(direction) || ((gesture_directions(profile_) >> static_cast<unsigned>(direction)) & 1u)) &&
        (profile_ != AttackProfile::LongSword || !available_ ||
            ((*available_ >> static_cast<unsigned>(direction)) & 1u));
}

void AdaptiveAttack::end(std::uint64_t id, std::uint64_t ms, bool canceled) {
    if (owner_ != id) return;
    const auto chosen = selected_ == AttackDirection::Pending ? AttackDirection::Primary : selected_;
    // Releasing a charged/guarded hold must release its button immediately.
    const bool release_hold = profile_ == AttackProfile::HammerCharge || profile_ == AttackProfile::GreatSwordGuard ||
        profile_ == AttackProfile::Aim ||
        (ranged_profile(profile_) && chosen == AttackDirection::Primary && ms >= started_ &&
            ms - started_ >= kHoldMs) ||
        (profile_ == AttackProfile::Bow && bow_hold_) ||
        (profile_ == AttackProfile::GreatSword &&
            (chosen == AttackDirection::Up ||
                (chosen == AttackDirection::Primary && ms >= started_ && ms - started_ >= kHoldMs))) ||
        ((guard_selector(profile_) || profile_ == AttackProfile::WeaponAction) && ms >= started_ &&
            ms - started_ >= kHoldMs);
    const bool valid = !canceled && ms >= started_ && !release_hold && allowed(chosen);
    clear();
    if (valid) {
        pulse_ = chosen;
        released_ = ms;
    }
}

void AdaptiveAttack::clear() {
    owner_.reset();
    selected_ = pulse_ = AttackDirection::None;
    bow_hold_ = false;
}

bool AdaptiveAttack::held() const {
    return owner_.has_value();
}

AttackDirection AdaptiveAttack::direction(std::uint64_t ms) const {
    if (owner_) {
        if (ms < started_) return AttackDirection::None;
        return selected_ == AttackDirection::Pending && ms - started_ >= kHoldMs ? AttackDirection::Primary : selected_;
    }
    return pulse_ != AttackDirection::None && ms >= released_ && ms - released_ < kPulseMs ? pulse_
                                                                                           : AttackDirection::None;
}

AttackOutput AdaptiveAttack::output(std::uint64_t ms) const {
    const auto d = direction(ms);
    if (profile_ == AttackProfile::Off || !allowed(d)) return {};
    // A scope flick is always a short R on release, even if the thumb lingers.
    // The touch controller handles the separate latched quick-aim tap.
    if (profile_ == AttackProfile::BowgunAim && (owner_ || d != AttackDirection::Up)) return {};
    if (captured_r(profile_)) return d == AttackDirection::None ? AttackOutput{} : AttackOutput{0x0200u, 0};
    if (guard_selector(profile_) && (d == AttackDirection::Pending || d == AttackDirection::Primary))
        return {0x0200u, 0};
    const auto routes = flicks(profile_);
    switch (d) {
    case AttackDirection::Primary:
        if (profile_ == AttackProfile::LightBowgun || profile_ == AttackProfile::HeavyBowgun) return {0x2000u, 0};
        return {0x1000u, 0};
    case AttackDirection::Up:
        // A late Bow flick adds Circle to the charge without releasing Triangle.
        if (profile_ == AttackProfile::Bow && bow_hold_) return {0x3000u, 0};
        return {routes.up, 0, profile_ == AttackProfile::HuntingHorn || profile_ == AttackProfile::LanceGuard};
    case AttackDirection::Down:
        return {routes.down, 0, false, profile_ == AttackProfile::SwordAndShield};
    case AttackDirection::Left:
        // Dual Blades use the native side selector. Deflecting the movement
        // stick here would turn the hunter before the attack starts.
        return {routes.left, profile_ == AttackProfile::LongSword ? -1.f : 0.f, false,
            profile_ == AttackProfile::HuntingHorn || profile_ == AttackProfile::LanceGuard ||
                profile_ == AttackProfile::DualBlades};
    case AttackDirection::Right:
        return {routes.right, profile_ == AttackProfile::LongSword ? 1.f : 0.f, false,
            profile_ == AttackProfile::DualBlades};
    default:
        return {};
    }
}
} // namespace mhp3rd::input::touch
