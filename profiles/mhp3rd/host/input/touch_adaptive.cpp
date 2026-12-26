#include "input/touch_adaptive.hpp"
#include "input/chords.hpp"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace mhp3rd::input::touch {
namespace {
using E = AdaptiveElement;
constexpr unsigned kWeaponTapReads = 2u;
constexpr unsigned kGuardWaitReads = 15u;
constexpr std::size_t index(E e) {
    return static_cast<std::size_t>(e);
}
bool finite(Point p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}
const AdaptiveInfo kInfo[] = {{"stick", "Movement Stick"}, {"attack", "Attack Selector"},
    {"alternate", "Alternate / Ammunition"}, {"special", "Special / Sprint"}, {"evade", "Evade"},
    {"interact", "Interact / Sheathe"}, {"items", "Items / HUD"}, {"dpad", "D-Pad"}, {"dpad_toggle", "D-Pad Toggle"},
    {"r3", "R3 / Lock-On"}, {"pause", "Commands"}, {"start", "Game Menu"}, {"select", "Select"},
    {"left_shoulder", "L / Previous Page"}, {"interface_toggle", "Interface / Auto"}, {"left_fire", "Left Fire Button"},
    {"scope", "Bowgun Scope"}, {"reload", "Reload"}, {"yakumo_menu", "Yakumo Menu"}};
static_assert(std::size(kInfo) == kAdaptiveElements);

// The weapon dispatchers build local request bits from PSP inputs. A single
// button can set several bits depending on stance, movement and the last hit.
// Match the current transition window, never a timer since the last touch.
constexpr std::uint64_t requests(std::initializer_list<unsigned> ids) {
    std::uint64_t bits = 0;
    for (auto id : ids) bits |= std::uint64_t{1} << id;
    return bits;
}
std::optional<SwipeChoices> combo_swipes(
    AttackProfile profile, const std::optional<game::weapon::ComboWindow> &window, bool scoped) {
    using P = AttackProfile;
    using D = AttackDirection;
    const auto configured = gesture_directions(profile);
    if (!configured || profile == P::LongSword || profile == P::Bow || profile == P::BowgunAim) return std::nullopt;
    SwipeChoices result;
    const auto check = [&](D dir, std::uint64_t routes, std::uint64_t alternatives = 0) {
        const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(dir));
        if (!(configured & bit)) return;
        const bool open = window && (window->open & routes);
        if (!open && window && !(window->conditional & routes) &&
            !((window->open | window->conditional) & alternatives))
            return;
        result.enabled |= bit;
        if (!open) result.uncertain |= bit;
    };
    switch (profile) {
    case P::GreatSword:
        check(D::Up, requests({3, 4, 6, 12, 16, 18, 19}));
        check(D::Down, requests({1, 4, 8}));
        check(D::Left, requests({20}));
        check(D::Right, requests({2, 4, 9}));
        break;
    case P::SwordAndShield:
        check(D::Up, requests({7, 9, 25}));
        check(D::Down, requests({2, 9, 11, 12, 17, 18, 24}));
        check(D::Left, requests({1, 2, 9, 11, 12, 15, 17, 18, 24}));
        check(D::Right, requests({15, 19}));
        break;
    case P::DualBlades:
        check(D::Up, requests({3, 6, 7, 8}));
        for (auto side : {D::Left, D::Right}) check(side, requests({1, 2, 8, 10}));
        break;
    case P::Hammer:
        check(D::Right, requests({1, 3, 6}));
        break;
    case P::HuntingHorn:
        // Up and left play note 3 with forward and neutral movement.
        // Keep the other motion playable when the game alternates attacks.
        check(D::Up, requests({4, 7, 13, 14}), requests({5}));
        check(D::Left, requests({5, 7, 13, 14}), requests({4}));
        check(D::Down, requests({2, 12}));
        check(D::Right, requests({3, 7, 11}));
        break;
    case P::Lance:
        check(D::Up, requests({4, 5, 6, 8}));
        check(D::Down, requests({2}));
        check(D::Right, requests({8, 12, 13}));
        break;
    case P::Gunlance:
        check(D::Up, requests({5, 6, 9, 14}));
        check(D::Right, requests({2, 12, 14}));
        // R can enter guard from the ready stance before Wyvern's Fire.
        check(D::Down, requests({9, 17}), requests({5, 7, 14}));
        break;
    case P::SwitchAxe:
        check(D::Up, requests({3, 4, 8, 19, 21, 32}));
        check(D::Down, requests({1, 3, 4, 6, 10, 13, 19, 31}));
        check(D::Right, requests({2, 11, 12, 13, 17, 18, 22, 24, 31}));
        break;
    case P::LightBowgun:
    case P::HeavyBowgun:
        // The native Select predicate explicitly excludes an open scope.
        if (!scoped) check(D::Up, requests({6}));
        if (profile == P::HeavyBowgun) check(D::Left, requests({9}));
        break;
    case P::Guard:
    case P::LanceGuard:
    case P::GunlanceGuard: {
        // Pressing a shield starts guard before the subsequent flick.
        // Until that table arrives the shield choices remain usable.
        const auto shield = profile == P::Guard ? requests({10, 16})
            : profile == P::LanceGuard          ? requests({7, 10, 14, 16})
                                                : requests({7});
        if (!window || ((window->open | window->conditional) && !((window->open | window->conditional) & shield)))
            return SwipeChoices{configured, configured};
        if (profile == P::Guard) {
            check(D::Left, requests({10}));
            check(D::Right, requests({10}));
            check(D::Down, requests({16}));
        } else {
            check(D::Left, requests({7}));
            if (profile == P::LanceGuard) {
                check(D::Up, requests({14}));
                check(D::Right, requests({10, 16}));
            }
        }
        break;
    }
    default:
        return std::nullopt;
    }
    return result;
}
}
Placement &AdaptiveLayout::at(E e) {
    return elements[index(e)];
}
const Placement &AdaptiveLayout::at(E e) const {
    return elements[index(e)];
}
const AdaptiveLayout &default_adaptive_layout(AdaptiveMode mode) {
    static const AdaptiveLayout value = [] {
        AdaptiveLayout l;
        const auto set = [&](E e, Anchor a, float x, float y, float r, std::uint16_t bits) {
            l.at(e) = {a, x, y, r, bits, true};
        };
        set(E::Stick, Anchor::Left, .22f, .78f, .115f, 0);
        set(E::Attack, Anchor::Right, .28f, .65f, .105f, 0x1000);
        set(E::Alternate, Anchor::Right, .38f, .39f, .050f, 0x2000);
        set(E::Special, Anchor::Right, .13f, .43f, .065f, 0x0200);
        set(E::Evade, Anchor::Right, .13f, .84f, .067f, 0x4000);
        set(E::Interact, Anchor::Right, .48f, .82f, .058f, 0x8000);
        set(E::ItemBar, Anchor::Centre, 0, .93f, .045f, 0);
        set(E::DPad, Anchor::Left, .20f, .47f, .090f, 0);
        set(E::DpadToggle, Anchor::Left, .055f, .34f, .030f, 0);
        set(E::R3, Anchor::Right, .055f, .955f, .029f, 0);
        set(E::Pause, Anchor::Right, .055f, .08f, .030f, 0);
        set(E::Start, Anchor::Right, .15f, .08f, .027f, 0x0008);
        set(E::Select, Anchor::Right, .24f, .08f, .023f, 0x0001);
        set(E::LeftShoulder, Anchor::Left, .15f, .15f, .050f, 0x0100);
        set(E::InterfaceToggle, Anchor::Left, .055f, .08f, .030f, 0);
        set(E::LeftFire, Anchor::Left, .15f, .22f, .055f, 0);
        set(E::Scope, Anchor::Right, .13f, .215f, .040f, 0);
        set(E::Reload, Anchor::Right, .315f, .215f, .045f, 0);
        set(E::YakumoMenu, Anchor::Right, .055f, .08f, .030f, 0);
        l.at(E::Scope).shown = false;
        l.at(E::YakumoMenu).shown = false;
        l.at(E::LeftShoulder).shown = false;
        l.at(E::Select).shown = false;
        return l;
    }();
    static const AdaptiveLayout hub = [&] {
        auto l = value;
        l.at(E::Attack).shown = l.at(E::Evade).shown = l.at(E::ItemBar).shown = l.at(E::R3).shown = false;
        l.at(E::Alternate) = {Anchor::Right, .28f, .65f, .085f, 0x2000, true};
        return l;
    }();
    static const AdaptiveLayout interface = [&] {
        auto l = value;
        l.at(E::Stick).shown = l.at(E::ItemBar).shown = l.at(E::R3).shown = l.at(E::DpadToggle).shown = false;
        l.at(E::Attack) = {Anchor::Right, .23f, .49f, .060f, 0x1000, true};
        l.at(E::Alternate) = {Anchor::Right, .10f, .65f, .060f, 0x2000, true};
        l.at(E::Evade) = {Anchor::Right, .23f, .81f, .060f, 0x4000, true};
        l.at(E::Interact) = {Anchor::Right, .36f, .65f, .060f, 0x8000, true};
        l.at(E::Special) = {Anchor::Right, .15f, .26f, .050f, 0x0200, true};
        l.at(E::LeftShoulder).shown = l.at(E::Select).shown = true;
        l.at(E::LeftShoulder).y = .26f;
        l.at(E::DPad) = {Anchor::Left, .22f, .66f, .115f, 0, true};
        return l;
    }();
    return mode == AdaptiveMode::Hub ? hub : uses_interface_layout(mode) ? interface : value;
}
const AdaptiveInfo &info(E e) {
    return kInfo[index(e)];
}
bool rebindable(E e) {
    return e == E::Attack || e == E::Alternate || e == E::Special || e == E::Evade || e == E::Interact ||
        e == E::Start || e == E::Select || e == E::LeftShoulder;
}
bool parse_adaptive_placement(E e, std::string_view text, Placement &out) {
    Placement p;
    if (!parse(text, p)) return false;
    if (!rebindable(e)) p.buttons = 0;
    if (e == E::Pause) p.shown = true;
    out = p;
    return true;
}
Placed place(const Placement &p, E e, const Area &a, float scale, AttackProfile profile) {
    auto sized = p;
    if (e == E::Special && p.buttons == 0x0200 &&
        (profile == AttackProfile::SwordAndShield || profile == AttackProfile::Lance ||
            profile == AttackProfile::Gunlance))
        sized.size *= 1.35f;
    return place(sized, a, scale, e == E::ItemBar ? kItemBarAspect : 1.0f);
}
float adaptive_hit_radius(const Placed &p, const Area &a) {
    // Extra forgiveness for small controls, bounded so custom layouts remain usable.
    return std::max(p.radius * 1.15f, std::min(p.radius * 1.3f, a.height * .04f));
}
Placement move_to(const Placement &p, E e, Point c, const Area &a) {
    return move_to(p, c, a, e == E::ItemBar);
}
void AdaptiveControls::set_bow_toggle(bool enabled) {
    if (bow_toggle_ == enabled) return;
    release_all();
    fire_phase_ = FirePhase::Idle;
    bow_toggle_ = enabled;
}
bool AdaptiveControls::bow_toggle_enabled() const {
    return bow_toggle_;
}
bool AdaptiveControls::bow_toggle_available() const {
    return bow_toggle_ && mode_ == AdaptiveMode::Quest && posture_ == WeaponPosture::Drawn &&
        profile_ == AttackProfile::Bow && layout_.at(E::Attack).buttons == 0x1000 &&
        layout_.at(E::Special).buttons == 0x200;
}
bool AdaptiveControls::bow_aiming() const {
    return aiming_ && bow_toggle_available();
}
bool AdaptiveControls::bowgun_toggle_available() const {
    return bow_toggle_ && posture_ == WeaponPosture::Drawn &&
        secondary_profile(attack_profile()) == AttackProfile::BowgunAim && layout_.at(E::Special).buttons == 0x0200 &&
        layout_.at(E::Special).shown;
}
bool AdaptiveControls::bowgun_aiming() const {
    return aiming_ && bowgun_toggle_available();
}
bool AdaptiveControls::bowgun_scoped() const {
    return scoped_ && posture_ == WeaponPosture::Drawn &&
        secondary_profile(attack_profile()) == AttackProfile::BowgunAim;
}
void AdaptiveControls::set_bowgun_scope(bool active) {
    if (scoped_ == active) return;
    scoped_ = active;
    camera_reset_ = false;
    // The title can also enter or leave the scope through a physical controller.
    if (special_.held() || (active && aiming_) || (!active && attack_element_ == E::LeftFire && attack_.held()))
        stop_bowgun_aim();
}
void AdaptiveControls::stop_bowgun_aim() {
    aiming_ = false;
    attack_.clear();
    special_.clear();
    for (auto &finger : fingers_)
        if (finger.role == Role::Attack || finger.role == Role::Special) finger.role = Role::None;
}
bool AdaptiveControls::weapon_tap_ready(std::uint64_t ms) const {
    // Triangle during a shot requests crouching fire. L + Triangle selects ammo.
    if (weapon_reads_ || item_owner_ || item_count_ || attack_.held() || attack_.output(ms).buttons) return false;
    const auto special = special_.output(ms).buttons;
    if (profile_ == AttackProfile::Gunlance && special == 0x0200u) return true; // Guarding.
    return !special_.held() && !special;
}
std::uint16_t AdaptiveControls::fire_buttons() const {
    // A tap ends with a released sample. Switching from held quick aim
    // also needs one released R sample before starting the scope press.
    if (guard_wait_) return 0x0200u;
    if (weapon_reads_) return weapon_reads_ > 1u && weapon_reads_ <= kWeaponTapReads + 1u ? weapon_tap_ : 0u;
    if (!bow_toggle_available()) return 0;
    if (fire_phase_ == FirePhase::Cancel) return 0x5200;
    const bool firing = fire_phase_ == FirePhase::Held || fire_phase_ == FirePhase::Tap;
    return static_cast<std::uint16_t>(
        (bow_aiming() ? 0x200 : 0) | (firing ? 0x1000 : 0) | (firing && fire_arc_ ? 0x2000 : 0));
}
std::uint16_t AdaptiveControls::sample_fire_buttons(bool advance, bool guard_ready) {
    // Gunlance checks for a fresh Circle press after entering guard. Give it
    // at least one R-only sample, then issue the chord once or abandon it.
    const auto bits = fire_buttons();
    if (advance && guard_wait_) {
        if (guard_ready)
            guard_wait_ = 0;
        else if (!--guard_wait_)
            weapon_reads_ = 0;
    } else if (advance && weapon_reads_) {
        --weapon_reads_;
    }
    if (advance && (fire_phase_ == FirePhase::Held || fire_phase_ == FirePhase::Tap)) {
        fire_sampled_ = true;
        if (fire_arc_) arc_sampled_ = true;
    }
    if (advance && (fire_phase_ == FirePhase::Tap || fire_phase_ == FirePhase::Cancel) && ++fire_reads_ >= 3)
        fire_phase_ = FirePhase::Idle;
    return bits;
}
void AdaptiveControls::cancel_fire(bool leave_aim) {
    if (fire_phase_ == FirePhase::Held || fire_phase_ == FirePhase::Tap) {
        fire_phase_ = fire_sampled_ ? FirePhase::Cancel : FirePhase::Idle;
        fire_reads_ = 0;
    }
    fire_arc_ = arc_sampled_ = false;
    for (auto &f : fingers_)
        if (f.role == Role::Fire) f.role = Role::None;
    if (leave_aim) aiming_ = false;
}
void AdaptiveControls::set_compact(bool enabled) {
    if (compact_ == enabled) return;
    release_all();
    compact_ = enabled;
}
bool AdaptiveControls::compact() const {
    return compact_;
}
bool AdaptiveControls::commands_open() const {
    return commands_;
}
AttackProfile AdaptiveControls::weapon_profile() const {
    return profile_;
}
void AdaptiveControls::place_commands() {
    if (!commands_) return;
    constexpr E entries[] = {E::YakumoMenu, E::Start, E::Select, E::LeftShoulder, E::InterfaceToggle};
    // Aim for a 44px target even when the collapsed menu symbol is small.
    // Tiny windows still fit the full panel and its labels inside the safe area.
    const float max_radius = std::min(area_.width / 10.f, area_.height / 7.f);
    const float r = std::max(1.f, std::min(std::max(22.f, placed_[index(E::Pause)].radius), max_radius));
    const float step = r * 3.3f;
    const float left = std::clamp(placed_[index(E::Pause)].centre.x - step, area_.left + r * 1.5f,
        std::max(area_.left + r * 1.5f, area_.left + area_.width - step * 2 - r * 1.5f));
    const float top = std::clamp(placed_[index(E::Pause)].centre.y + step, area_.top + r * 1.5f,
        std::max(area_.top + r * 1.5f, area_.top + area_.height - step - r * 2.f));
    for (unsigned i = 0; i < 5; ++i) placed_[index(entries[i])] = {{left + (i % 3) * step, top + (i / 3) * step}, r, r};
}
void AdaptiveControls::set_mode(AdaptiveMode mode) {
    if (mode_ == mode) return;
    release_all();
    mode_ = mode;
    hub_.reset();
    fire_phase_ = FirePhase::Idle;
    set_layout(layout_, area_, scale_);
}
AdaptiveMode AdaptiveControls::mode() const {
    return mode_;
}
void AdaptiveControls::set_hub_actions(std::optional<HubActions> actions) {
    if (mode_ != AdaptiveMode::Hub || hub_ == actions) return;
    hub_ = actions;
    // A held hand must not become a lobby selection as the player walks
    // into range. Keep movement, camera and user-defined bindings held.
    for (auto &f : fingers_) {
        if (f.role != Role::Button) continue;
        if ((f.element == E::Interact || f.element == E::Alternate || f.element == E::Evade) &&
            layout_.at(f.element).buttons == default_adaptive_layout(AdaptiveMode::Hub).at(f.element).buttons)
            f.role = Role::None;
    }
}
HubPrompt AdaptiveControls::hub_prompt() const {
    if (!hub_ || layout_.at(E::Interact).buttons != 0x8000 || !layout_.at(E::Interact).shown) return HubPrompt::None;
    if (hub_->prompt == HubPrompt::Hall && layout_.at(E::Evade).buttons != 0x4000) return HubPrompt::HallOffline;
    return hub_->prompt;
}
bool AdaptiveControls::hub_destination() const {
    return hub_ && hub_->destination && layout_.at(E::Evade).buttons == 0x4000;
}
bool AdaptiveControls::take_interface_toggle() {
    return std::exchange(interface_toggle_, false);
}
void AdaptiveControls::set_layout(const AdaptiveLayout &l, const Area &a, float scale) {
    auto next = l;
    if (mode_ == AdaptiveMode::Gestures) {
        // Keep the interface geometry. The spring's fixed gesture legend
        // needs all four face buttons, plus L to hide the list.
        for (auto e : {E::Attack, E::Alternate, E::Evade, E::Interact, E::LeftShoulder}) {
            next.at(e).shown = true;
            next.at(e).buttons = default_adaptive_layout(AdaptiveMode::Interface).at(e).buttons;
        }
        next.at(E::Special).shown = false;
    }
    // Visibility of the D-pad can change during a held movement/attack.
    next.at(E::DPad).shown = layout_.at(E::DPad).shown;
    if (next != layout_ || a.left != area_.left || a.top != area_.top || a.width != area_.width ||
        a.height != area_.height || scale != scale_)
        release_all();
    if (!l.at(E::DPad).shown && !uses_interface_layout(mode_))
        for (auto &f : fingers_)
            if (f.role == Role::DPad) f.role = Role::None;
    next.at(E::DPad).shown = l.at(E::DPad).shown;
    layout_ = next;
    area_ = a;
    scale_ = scale;
    for (std::size_t i = 0; i < kAdaptiveElements; ++i)
        placed_[i] = place(layout_.elements[i], static_cast<E>(i), area_, scale_, attack_profile());
    place_commands();
    if (item_area_) {
        const auto &a = *item_area_;
        placed_[index(E::ItemBar)] = {{a.left + a.width * .5f, a.top + a.height * .5f}, a.height * .5f, a.width * .5f};
    }
}
void AdaptiveControls::set_item_area(std::optional<Area> a) {
    if (a &&
        (!std::isfinite(a->left) || !std::isfinite(a->top) || !std::isfinite(a->width) || !std::isfinite(a->height) ||
            a->width <= 0 || a->height <= 0))
        a.reset();
    if (a.has_value() == item_area_.has_value() &&
        (!a ||
            (a->left == item_area_->left && a->top == item_area_->top && a->width == item_area_->width &&
                a->height == item_area_->height)))
        return;
    if (item_owner_) {
        if (const auto *f = find(*item_owner_); f && f->role == Role::Items) finger_up(*item_owner_, 0, true);
    }
    if (!ammo_busy()) clear_items();
    item_area_ = a;
    set_layout(layout_, area_, scale_);
}
bool AdaptiveControls::items_follow_hud() const {
    return item_area_.has_value();
}
void AdaptiveControls::set_weapon_posture(WeaponPosture posture) {
    if (posture_ == posture) return;
    posture_ = posture;
    attack_.set_swipes(std::nullopt);
    special_.set_swipes(std::nullopt);
    scoped_ = false;
    guard_wait_ = weapon_reads_ = 0;
    aiming_ = false;
    fire_phase_ = FirePhase::Idle;
    fire_arc_ = arc_sampled_ = false;
    set_layout(layout_, area_, scale_);
    if (mode_ != AdaptiveMode::Quest) return;
    if (ammo_busy()) {
        for (auto &f : fingers_)
            if (f.role == Role::Ammo) f.role = Role::None;
        item_owner_.reset();
        clear_items();
    }
    // A held sprint/draw must not become a spirit attack on the next frame.
    // Movement, camera, evade and item selection retain their finger ownership.
    attack_.clear();
    special_.clear();
    for (auto &finger : fingers_)
        if (finger.role == Role::Attack || finger.role == Role::Special || finger.role == Role::Fire ||
            finger.role == Role::AimToggle ||
            (finger.role == Role::Button &&
                (finger.element == E::Attack || finger.element == E::Alternate || finger.element == E::Special ||
                    finger.element == E::Interact || finger.element == E::Scope || finger.element == E::Reload)))
            finger.role = Role::None;
}
WeaponPosture AdaptiveControls::weapon_posture() const {
    return posture_;
}
void AdaptiveControls::set_attack_profile(AttackProfile profile) {
    if (profile_ == profile) return;
    release_all();
    profile_ = profile;
    fire_phase_ = FirePhase::Idle;
    set_layout(layout_, area_, scale_);
    set_available(std::nullopt);
}
AttackProfile AdaptiveControls::attack_profile() const {
    return posture_ != WeaponPosture::Sheathed && mode_ == AdaptiveMode::Quest && layout_.at(E::Attack).shown &&
            layout_.at(E::Attack).buttons == 0x1000
        ? profile_
        : AttackProfile::Off;
}
void AdaptiveControls::set_available(std::optional<std::uint8_t> mask) {
    available_ = mask;
    attack_.set_available(mask);
}
std::optional<std::uint8_t> AdaptiveControls::available() const {
    return attack_profile() == AttackProfile::LongSword ? available_ : std::nullopt;
}
void AdaptiveControls::set_combo_window(std::optional<game::weapon::ComboWindow> window) {
    const auto profile = attack_profile();
    attack_.set_swipes(combo_swipes(profile, window, bowgun_scoped()));
    special_.set_swipes(layout_.at(E::Special).buttons == 0x0200u
            ? combo_swipes(secondary_profile(profile), window, false)
            : std::nullopt);
}
std::optional<SwipeChoices> AdaptiveControls::swipes(E element) const {
    if (element == E::Special) return special_.swipes();
    if (element == E::Attack || element == E::LeftFire) return attack_.swipes();
    return std::nullopt;
}
const AdaptiveLayout &AdaptiveControls::layout() const {
    return layout_;
}
const Area &AdaptiveControls::area() const {
    return area_;
}
float AdaptiveControls::scale() const {
    return scale_;
}
const Placed &AdaptiveControls::placed(E e) const {
    return placed_[index(e)];
}
bool AdaptiveControls::visible(E e) const {
    if (e == E::Pause) return true;
    if (e == E::LeftFire)
        return (bow_aiming() || bowgun_aiming() || bowgun_scoped()) && !commands_ && layout_.at(e).shown;
    if (e == E::Scope || e == E::Reload) {
        if (commands_ || posture_ != WeaponPosture::Drawn || !layout_.at(e).shown) return false;
        const auto profile = attack_profile();
        return secondary_profile(profile) == AttackProfile::BowgunAim ||
            (e == E::Reload && profile == AttackProfile::Gunlance);
    }
    if (compact_) {
        const bool utility =
            e == E::YakumoMenu || e == E::Start || e == E::Select || e == E::InterfaceToggle || e == E::LeftShoulder;
        if (commands_) return utility;
        if (utility && !(uses_interface_layout(mode_) && e == E::LeftShoulder)) return false;
        // Keep a dedicated sheath action for every implemented weapon layout.
        const bool supported = input::touch::weapon_profile(profile_);
        const bool drawn_weapon = supported && posture_ == WeaponPosture::Drawn;
        // Hide only a duplicate: a disabled item surface must not remove Square.
        if (mode_ == AdaptiveMode::Quest && e == E::Interact && layout_.at(e).buttons == 0x8000 &&
            layout_.at(E::ItemBar).shown && !drawn_weapon)
            return false;
    } else if (e == E::InterfaceToggle)
        return true;
    if (e == E::YakumoMenu) return false;
    if (mode_ != AdaptiveMode::Quest && (e == E::ItemBar || e == E::R3)) return false;
    if (mode_ == AdaptiveMode::Hub) {
        // The village layout stores X as hidden. Borrow its position for
        // secondary door choices, even in existing saved layouts.
        if (e == E::Attack) return false;
        if (e == E::Evade && layout_.at(e).buttons == 0x4000)
            return hub_prompt() == HubPrompt::Hall || hub_destination();
        if (hub_ && e == E::Interact && layout_.at(e).buttons == 0x8000 && hub_->prompt == HubPrompt::None)
            return false;
        if (hub_ && e == E::Alternate && layout_.at(e).buttons == 0x2000 && !hub_->talk) return false;
    }
    if (uses_interface_layout(mode_)) {
        if (e == E::Stick || e == E::DpadToggle) return false;
        if (e == E::DPad) return true;
    }
    return layout_.at(e).shown &&
        (e != E::Alternate || attack_profile() == AttackProfile::Off || ranged_profile(attack_profile()));
}
AdaptiveControls::Finger *AdaptiveControls::find(std::uint64_t id) {
    for (auto &f : fingers_)
        if (f.used && f.id == id) return &f;
    return nullptr;
}
std::optional<E> AdaptiveControls::hit(Point at) const {
    std::optional<E> result;
    float best = 0;
    bool best_core = false;
    for (std::size_t i = 0; i < kAdaptiveElements; ++i) {
        const E e = static_cast<E>(i);
        if (e == E::Stick || e == E::ItemBar || !visible(e)) continue;
        const auto &p = placed_[i];
        const float x = std::abs(at.x - p.centre.x), y = std::abs(at.y - p.centre.y);
        const float distance = std::hypot(x, y);
        const bool inside = distance <= adaptive_hit_radius(p, area_);
        const bool core = distance <= p.radius;
        const float size = p.radius * p.half_width;
        // A neighbour's invisible padding must not steal a visible button press.
        if (inside && (!result || (core && !best_core) || (core == best_core && size < best))) {
            result = e;
            best = size;
            best_core = core;
        }
    }
    // Explicit buttons always win, even when the expanded item HUD overlaps them.
    if (!result && visible(E::ItemBar)) {
        const auto &p = placed(E::ItemBar);
        if (std::abs(at.x - p.centre.x) <= p.half_width && std::abs(at.y - p.centre.y) <= p.radius) result = E::ItemBar;
    }
    return result;
}
void AdaptiveControls::finger_down(std::uint64_t id, Point at, std::uint64_t ms) {
    if (find(id)) finger_up(id, ms, true);
    if (!finite(at) || at.x < area_.left || at.x > area_.left + area_.width || at.y < area_.top ||
        at.y > area_.top + area_.height)
        return;
    Finger *f = nullptr;
    for (auto &candidate : fingers_)
        if (!candidate.used) {
            f = &candidate;
            break;
        }
    if (!f) return;
    *f = Finger{};
    f->id = id;
    f->started = ms;
    f->used = true;
    f->at = f->start = at;
    if (const auto e = hit(at)) {
        // Only one finger can choose a destination. Sliding off and back
        // onto a button must not produce two competing travel requests.
        if ((hub_prompt() == HubPrompt::Hall || hub_destination()) && (*e == E::Interact || *e == E::Evade)) {
            for (const auto &other : fingers_)
                if (other.used && other.role == Role::Button &&
                    (other.element == E::Interact || other.element == E::Evade))
                    return;
            camera_reset_ = false;
        }
        if (profile_ == AttackProfile::Gunlance && weapon_reads_ && (*e == E::Evade || *e == E::Interact))
            guard_wait_ = weapon_reads_ = 0;
        // Keep a short R or Triangle tap separate from inventory and fire
        // chords. Movement, camera dragging and the command drawer stay live.
        if (weapon_reads_ &&
            (*e == E::Attack || *e == E::LeftFire || *e == E::Alternate || *e == E::Special || *e == E::ItemBar))
            return;
        if (*e == E::Scope || *e == E::Reload) {
            camera_reset_ = false;
            if (!weapon_tap_ready(ms) || held(E::Scope) || held(E::Reload)) return;
        }
        // A camera reset must never turn an item tap into L+Square selection.
        // On bowguns L also changes a reload or shot into an inventory chord.
        if (*e == E::ItemBar || (layout_.at(*e).buttons & 0xA000u) ||
            (bowgun_toggle_available() && (*e == E::Attack || *e == E::LeftFire || *e == E::Special)))
            camera_reset_ = false;
        f->element = *e;
        f->over = true;
        // Ammunition selection owns face-button chords until L is released.
        if (ammo_busy() &&
            (*e == E::Attack || *e == E::LeftFire || *e == E::Special || *e == E::Evade || *e == E::Interact ||
                *e == E::ItemBar))
            return;
        // The first contact owns the face buttons, including pending shots and short tap pulses.
        // After the queue drains, L can stay held until the swipe lifts and the game reads a release.
        if (ranged_profile(attack_profile())) {
            if (*e == E::ItemBar && (attack_.held() || attack_.output(ms).buttons || fire_phase_ != FirePhase::Idle))
                return;
            if ((*e == E::Attack || *e == E::LeftFire) && (item_owner_ || item_count_ || item_gap_ || item_lead_reads_))
                return;
        }
        if (bowgun_aiming() && (*e == E::Alternate || *e == E::ItemBar || *e == E::Evade || *e == E::Interact)) {
            if (*e == E::Alternate && (attack_.held() || attack_.output(ms).buttons)) return;
            stop_bowgun_aim();
        }
        if (bow_toggle_available() && !commands_) {
            if (*e == E::Special) {
                f->role = Role::AimToggle;
                ++haptics_;
                return;
            }
            if (bow_aiming() && (*e == E::Attack || *e == E::LeftFire)) {
                if (fire_phase_ == FirePhase::Idle && !item_owner_ && item_count_ == 0) {
                    f->role = Role::Fire;
                    fire_phase_ = FirePhase::Held;
                    fire_sampled_ = false;
                    fire_arc_ = arc_sampled_ = false;
                    fire_reads_ = 0;
                    ++haptics_;
                }
                return;
            }
            if (bow_aiming() && *e == E::Evade && layout_.at(*e).buttons == 0x4000) cancel_fire(false);
            if (bow_aiming() && *e == E::Interact) {
                const bool charging = fire_phase_ != FirePhase::Idle;
                cancel_fire(true);
                if (charging) return;
            }
            if (bow_aiming() && (*e == E::Alternate || *e == E::ItemBar)) {
                if (fire_phase_ != FirePhase::Idle) return;
                aiming_ = false; // Native item/coating chords must not inherit the latched R.
            }
        }
        if (*e == E::Alternate && ranged_profile(attack_profile()) && layout_.at(*e).buttons == 0x2000) {
            // Never interrupt a charge/shot to open ammunition selection.
            if (!item_owner_ && !attack_.held() && !special_.held() && (buttons(ms) & 0xF200u) == 0 &&
                (item_count_ == 0 || ammo_busy())) {
                item_owner_ = id;
                f->role = Role::Ammo;
                camera_reset_ = false;
                ++haptics_;
            }
            return;
        }
        if (*e == E::DPad)
            f->role = Role::DPad;
        else if (*e == E::ItemBar) {
            if (!item_owner_) {
                item_owner_ = id;
                f->role = Role::Items;
            }
        } else if ((*e == E::Attack && attack_profile() != AttackProfile::Off) ||
            (*e == E::LeftFire && (bowgun_aiming() || bowgun_scoped()))) {
            // Both triggers share one owner so a second finger cannot fire or reload twice.
            if (attack_.begin(id, at, placed(*e).radius, ms, attack_profile())) {
                f->role = Role::Attack;
                attack_element_ = *e;
            }
        } else if (*e == E::Special && layout_.at(*e).buttons == 0x0200 &&
            secondary_profile(attack_profile()) != AttackProfile::Off) {
            auto secondary = secondary_profile(attack_profile());
            if (secondary == AttackProfile::BowgunAim && !bowgun_toggle_available())
                secondary = AttackProfile::WeaponAction;
            if (special_.begin(id, at, placed(*e).radius, ms, secondary)) f->role = Role::Special;
        } else {
            f->role = Role::Button;
            if (*e == E::Pause) {
                if (compact_) {
                    const bool open = !commands_;
                    release_all();
                    commands_ = open;
                    set_layout(layout_, area_, scale_);
                    return;
                }
                menu_ = true;
            }
            if (*e == E::YakumoMenu && !commands_) menu_ = true;
            if (*e == E::InterfaceToggle && !commands_) interface_toggle_ = true;
            if (*e == E::DpadToggle) {
                dpad_toggle_ = !dpad_toggle_;
                auto &dpad = layout_.at(E::DPad);
                dpad.shown = !dpad.shown;
                if (!dpad.shown)
                    for (auto &other : fingers_)
                        if (other.role == Role::DPad) other.role = Role::None;
            }
        }
        ++haptics_;
        return;
    }
    if (commands_) {
        release_all();
        return;
    }
    const auto &home = placed(E::Stick);
    const bool movement = layout_.floating_stick
        ? at.x >= area_.left && at.x <= area_.left + area_.width * .42f && at.y >= area_.top + area_.height * .45f &&
            at.y <= area_.top + area_.height
        : std::hypot(at.x - home.centre.x, at.y - home.centre.y) <= home.radius * 1.5f;
    if (visible(E::Stick) && !mover_ && movement) {
        mover_ = id;
        f->role = Role::Move;
        f->element = E::Stick;
        origin_ = layout_.floating_stick ? at : home.centre;
        thumb_ = at;
    } else
        f->role = uses_interface_layout(mode_) || has_camera_owner() ? Role::None : Role::Camera;
}
bool AdaptiveControls::has_camera_owner() const {
    return (ranged_profile(attack_profile()) && !bowgun_toggle_available() && special_.held()) ||
        std::any_of(fingers_.begin(), fingers_.end(), [](const Finger &f) { return f.used && f.role == Role::Camera; });
}
bool AdaptiveControls::ammo_busy() const {
    for (const auto &f : fingers_)
        if (f.used && f.role == Role::Ammo) return true;
    for (std::size_t i = 0; i < item_count_; ++i) {
        const auto bits = item_queue_[(item_head_ + i) % item_queue_.size()];
        if (((bits & 0x0100u) && (bits & 0x5000u)) || (profile_ == AttackProfile::Bow && bits == 0x3000u)) return true;
    }
    return false;
}
bool AdaptiveControls::queue_item(std::uint16_t bits) {
    if (item_count_ == item_queue_.size()) return false;
    item_queue_[(item_head_ + item_count_) % item_queue_.size()] = bits;
    ++item_count_;
    return true;
}
void AdaptiveControls::clear_items() {
    item_head_ = item_count_ = 0;
    item_lead_reads_ = item_shown_reads_ = 0;
    item_gap_ = false;
}
std::uint16_t AdaptiveControls::sample_item_buttons(bool advance) {
    const auto request = item_count_ ? item_queue_[item_head_] : 0u;
    const bool selection = (request & kLeadButton) != 0;
    bool keep_open = false;
    for (const auto &finger : fingers_)
        keep_open =
            keep_open || (finger.used && (finger.role == Role::Items || finger.role == Role::Ammo) && finger.swiped);
    std::uint16_t out = selection || keep_open ? kLeadButton : 0u;
    if (!item_gap_ && request) {
        if (selection) {
            if (item_lead_reads_ >= kLeadReads) out = static_cast<std::uint16_t>(request);
        } else if (item_lead_reads_ == 0) {
            out = static_cast<std::uint16_t>(request);
        } else {
            // An item-use tap following a swipe needs an actual release of L.
            out = 0;
        }
    }
    if (advance) {
        item_lead_reads_ = (out & kLeadButton) ? std::min(item_lead_reads_ + 1u, kLeadReads) : 0u;
        if (item_gap_) {
            item_gap_ = false;
        } else if (request && out == request && ++item_shown_reads_ >= kMinReads) {
            item_head_ = (item_head_ + 1u) % item_queue_.size();
            --item_count_;
            item_shown_reads_ = 0;
            // Even two identical swipes need a released face-button sample.
            item_gap_ = true;
        }
    }
    return out;
}
void AdaptiveControls::finger_move(std::uint64_t id, Point at, std::uint64_t ms) {
    Finger *f = find(id);
    if (!f) return;
    if (!finite(at) || ms < f->started) {
        finger_up(id, ms, true);
        return;
    }
    const Point delta{at.x - f->at.x, at.y - f->at.y};
    switch (f->role) {
    case Role::Fire: {
        // One captured fire contact may add Circle; it never becomes camera input.
        const float x = at.x - f->start.x, y = at.y - f->start.y;
        const float threshold = std::max(6.f, placed(f->element).radius * .42f);
        if (!fire_arc_ && -y >= threshold && -y > std::abs(x)) {
            fire_arc_ = true;
            arc_sampled_ = false;
            ++haptics_;
        }
        break;
    }
    case Role::AimToggle: {
        const auto &p = placed(E::Special);
        f->over = std::hypot(at.x - p.centre.x, at.y - p.centre.y) <= p.radius * 1.55f;
        f->swiped = f->swiped || std::hypot(at.x - f->start.x, at.y - f->start.y) > p.radius * .35f;
        break;
    }
    case Role::Move:
        thumb_ = at;
        break;
    case Role::Attack: {
        const auto before = attack_.direction(ms);
        attack_.move(id, at, ms);
        if (before != attack_.direction(ms)) ++haptics_;
        break;
    }
    case Role::Special: {
        if (weapon_reads_) break;
        const auto before = special_.direction(ms);
        special_.move(id, at, ms);
        if (ranged_profile(attack_profile()) && !bowgun_toggle_available()) {
            camera_.x += delta.x;
            camera_.y += delta.y;
        }
        if (before != special_.direction(ms)) ++haptics_;
        break;
    }
    case Role::Button: {
        const auto &p = placed(f->element);
        f->over = std::hypot(at.x - p.centre.x, at.y - p.centre.y) <= p.radius * 1.55f;
        break;
    }
    case Role::DPad: {
        const auto &p = placed(E::DPad);
        if (dpad_buttons({at.x - p.centre.x, at.y - p.centre.y}, p.radius) !=
            dpad_buttons({f->at.x - p.centre.x, f->at.y - p.centre.y}, p.radius))
            ++haptics_;
        break;
    }
    case Role::Ammo:
    case Role::Items: {
        // A contact owns one selection, regardless of length or later reversal.
        // The finger must lift before another swipe can be recognized.
        if (f->swiped || !f->over) break;
        const float x = at.x - f->start.x, y = at.y - f->start.y;
        const float threshold = std::max(6.0f, area_.height * .045f);
        if (std::abs(x) >= threshold && std::abs(x) > std::abs(y) * 1.2f) {
            const auto request = f->role == Role::Ammo ? (x > 0 ? 0x4100u : 0x1100u) : (x > 0 ? 0x2100u : 0x8100u);
            if (queue_item(static_cast<std::uint16_t>(request))) ++haptics_;
            f->swiped = true;
        } else if (std::abs(y) >= threshold) {
            if (f->role == Role::Ammo) {
                // Cancel the press until lift. Only a selection swipe keeps L held.
                f->over = false;
                break;
            }
            const bool camera_taken = has_camera_owner();
            f->role = camera_taken ? Role::None : Role::Camera;
            f->swiped = true; // An item gesture can rotate the view, never tap-recenter it.
            item_owner_.reset();
            if (camera_taken) break;
            camera_.x += x;
            camera_.y += y;
        }
        break;
    }
    case Role::Camera:
        // The captured aiming surface is the sole touch-camera owner while held.
        if (ranged_profile(attack_profile()) && !bowgun_toggle_available() && special_.held()) {
            f->swiped = true;
            break;
        }
        // Remember excursions even when the finger returns to its starting point.
        f->swiped =
            f->swiped || std::hypot(at.x - f->start.x, at.y - f->start.y) >= std::max(6.f, area_.height * .015f);
        camera_.x += delta.x;
        camera_.y += delta.y;
        break;
    case Role::None:
        break;
    }
    f->at = at;
}
void AdaptiveControls::finger_up(std::uint64_t id, std::uint64_t ms, bool canceled) {
    Finger *f = find(id);
    if (!f) return;
    canceled = canceled || ms < f->started;
    if (f->role == Role::AimToggle && !canceled && f->over && !f->swiped && !attack_.held()) {
        if (bow_aiming())
            cancel_fire(true);
        else if (fire_phase_ == FirePhase::Idle && !item_owner_ && item_count_ == 0)
            aiming_ = true;
        camera_reset_ = false;
    }
    if (f->role == Role::Fire) {
        if (canceled)
            cancel_fire(false);
        else {
            const bool observed = fire_arc_ ? arc_sampled_ : fire_sampled_;
            fire_phase_ = observed ? FirePhase::Idle : FirePhase::Tap;
            fire_reads_ = 0;
        }
    }
    if (f->role == Role::Move) {
        mover_.reset();
        origin_ = thumb_ = {};
    }
    if (compact_ && !bow_aiming() && !bowgun_scoped() && !weapon_reads_ && f->role == Role::Camera && !f->swiped &&
        !canceled && ms - f->started < 200u && !item_owner_ && item_count_ == 0 && (buttons(ms) & 0xA000u) == 0 &&
        !(bowgun_toggle_available() && (aiming_ || attack_.held() || special_.held() || (buttons(ms) & 0x1200u)))) {
        camera_reset_ = true; // Native L camera reset; free-space drags remain camera motion.
        camera_released_ = ms;
    }
    if (f->role == Role::Button && (f->element == E::Scope || f->element == E::Reload) && !canceled && f->over &&
        weapon_tap_ready(ms)) {
        const bool scope = f->element == E::Scope;
        camera_reset_ = false;
        weapon_tap_ = scope ? 0x0200u : profile_ == AttackProfile::Gunlance ? 0x2200u : 0x1000u;
        weapon_reads_ = kWeaponTapReads + 1u + (scope && bowgun_aiming() ? 1u : 0u);
        if (profile_ == AttackProfile::Gunlance) guard_wait_ = kGuardWaitReads;
        if (scope) stop_bowgun_aim();
    }
    if (f->role == Role::Attack) attack_.end(id, ms, canceled);
    if (f->role == Role::Special) {
        if (bowgun_toggle_available()) {
            const auto direction = special_.direction(ms);
            const bool tap = direction == AttackDirection::Pending || direction == AttackDirection::Primary;
            special_.clear();
            if (!canceled && !item_owner_ && !item_count_) {
                if (tap && aiming_) {
                    stop_bowgun_aim();
                } else if (!aiming_ && (direction == AttackDirection::Up || (tap && bowgun_scoped()))) {
                    // The title owns the scope state. A short R requests a change without latching quick aim.
                    if (weapon_tap_ready(ms)) {
                        camera_reset_ = false;
                        weapon_tap_ = 0x0200u;
                        weapon_reads_ = kWeaponTapReads + 1u;
                    }
                } else if (tap && !attack_.held()) {
                    aiming_ = true;
                }
            }
        } else {
            special_.end(id, ms, canceled);
        }
    }
    if (commands_ && f->role == Role::Button) {
        const auto bits = layout_.at(f->element).buttons;
        const bool menu = f->element == E::YakumoMenu && f->over && !canceled;
        const bool toggle = f->element == E::InterfaceToggle && f->over && !canceled;
        const bool commit = f->over && !canceled;
        release_all();
        if (commit) {
            command_pulse_ = bits;
            command_released_ = ms;
            menu_ = menu;
            interface_toggle_ = toggle;
        }
        return;
    }
    if (item_owner_ == id) {
        if (canceled)
            clear_items();
        else if (f->role == Role::Ammo) {
            if (f->over && !f->swiped && ms - f->started <= 350u && profile_ == AttackProfile::Bow)
                static_cast<void>(queue_item(0x3000u)); // native attach/remove coating, never during charge
        } else if (!f->swiped && ms - f->started <= 350u) {
            const bool drawn_items = mode_ == AdaptiveMode::Quest && profile_ == AttackProfile::SwordAndShield &&
                posture_ == WeaponPosture::Drawn;
            static_cast<void>(queue_item(drawn_items ? 0x8200u : 0x8000u));
        }
        item_owner_.reset();
    }
    *f = Finger{};
}
void AdaptiveControls::release_all() {
    cancel_fire(true);
    attack_.set_swipes(std::nullopt);
    special_.set_swipes(std::nullopt);
    fingers_ = {};
    mover_.reset();
    item_owner_.reset();
    origin_ = thumb_ = camera_ = {};
    attack_.clear();
    special_.clear();
    commands_ = false;
    command_pulse_ = 0;
    guard_wait_ = weapon_reads_ = 0;
    scoped_ = false;
    camera_reset_ = false;
    menu_ = dpad_toggle_ = interface_toggle_ = false;
    haptics_ = 0;
    clear_items();
}
std::uint16_t AdaptiveControls::dpad_held() const {
    std::uint16_t bits = 0;
    if (!visible(E::DPad)) return bits;
    const auto &p = placed(E::DPad);
    for (const auto &f : fingers_)
        if (f.used && f.role == Role::DPad) bits |= dpad_buttons({f.at.x - p.centre.x, f.at.y - p.centre.y}, p.radius);
    return bits;
}
std::uint16_t AdaptiveControls::buttons(std::uint64_t ms) const {
    std::uint16_t bits = dpad_held() | attack_.output(ms).buttons | special_.output(ms).buttons | fire_buttons();
    if (bowgun_aiming()) bits |= 0x0200u;
    if (command_pulse_ && ms >= command_released_ && ms - command_released_ < AdaptiveAttack::kPulseMs)
        bits |= command_pulse_;
    for (const auto &f : fingers_)
        if (f.used) {
            // Drawer entries commit on release. Holding/canceling one must not
            // send Start, Select or L to the game underneath the panel.
            if (commands_ || f.role != Role::Button || !f.over) continue;
            // Keep online in the hand slot and offline in the secondary
            // slot. The game expects Cross for online and Square for offline.
            if (f.element == E::Interact && hub_prompt() == HubPrompt::Hall)
                bits |= 0x4000;
            else if (f.element == E::Evade && hub_prompt() == HubPrompt::Hall)
                bits |= 0x8000;
            else if (f.element == E::Evade && hub_destination())
                bits |= 0x1000;
            else
                bits |= layout_.at(f.element).buttons;
        }
    if (camera_reset_ && ms >= camera_released_ && ms - camera_released_ < AdaptiveAttack::kPulseMs) bits |= 0x0100u;
    if (ammo_busy()) bits &= static_cast<std::uint16_t>(~0xF200u);
    return bits;
}
Point AdaptiveControls::stick(std::uint64_t ms) const {
    const auto attack = attack_.output(ms);
    const auto special = special_.output(ms);
    if (attack.forward || special.forward) return {0, -1};
    if (attack.neutral_movement || special.neutral_movement) return {};
    const float lateral = attack.lateral;
    if (lateral != 0) return {lateral, 0};
    return mover_ ? stick_deflection({thumb_.x - origin_.x, thumb_.y - origin_.y}, placed(E::Stick).radius) : Point{};
}
Point AdaptiveControls::stick_origin() const {
    return mover_ ? origin_ : placed(E::Stick).centre;
}
Point AdaptiveControls::stick_thumb() const {
    return mover_ ? thumb_ : placed(E::Stick).centre;
}
bool AdaptiveControls::held(E e) const {
    if (e == E::Stick) return mover_.has_value();
    if (e == E::DPad) return dpad_held() != 0;
    if (e == attack_element_ && attack_.held()) return true;
    if (e == E::Special && special_.held()) return true;
    for (const auto &f : fingers_)
        if (f.used && f.element == e &&
            (f.role == Role::Button || f.role == Role::Items || f.role == Role::Ammo || f.role == Role::Fire ||
                f.role == Role::AimToggle) &&
            f.over)
            return true;
    return false;
}
AttackDirection AdaptiveControls::attack_direction(std::uint64_t ms, E element) const {
    if (bow_aiming() && (element == E::Attack || element == E::LeftFire)) {
        for (const auto &finger : fingers_)
            if (finger.used && finger.role == Role::Fire && finger.element == element)
                return fire_arc_ ? AttackDirection::Up : AttackDirection::Pending;
        return AttackDirection::None;
    }
    if (element == E::Special) return special_.direction(ms);
    return element == attack_element_ ? attack_.direction(ms) : AttackDirection::None;
}
Point AdaptiveControls::attack_thumb(std::uint64_t ms, E element) const {
    const auto &pad = placed(element);
    const Point centre = pad.centre;
    if (attack_profile() == AttackProfile::Off) return centre;
    const float reach = pad.radius * .28f;
    switch (attack_direction(ms, element)) {
    case AttackDirection::Left:
        return {centre.x - reach, centre.y};
    case AttackDirection::Right:
        return {centre.x + reach, centre.y};
    case AttackDirection::Up:
        return {centre.x, centre.y - reach};
    case AttackDirection::Down:
        return {centre.x, centre.y + reach};
    case AttackDirection::Pending:
        for (const auto &finger : fingers_) {
            if (!finger.used || finger.element != element ||
                finger.role !=
                    (element == E::Special ? Role::Special
                            : bow_aiming() ? Role::Fire
                                           : Role::Attack))
                continue;
            const double dx = static_cast<double>(finger.at.x) - finger.start.x;
            const double dy = static_cast<double>(finger.at.y) - finger.start.y;
            const double length = std::hypot(dx, dy);
            if (length > 0.0 && std::isfinite(length) && pad.radius > 0) {
                const double factor = std::min(length / pad.radius, 1.0) * reach / length;
                return {centre.x + static_cast<float>(dx * factor), centre.y + static_cast<float>(dy * factor)};
            }
        }
        return centre;
    default:
        return centre;
    }
}
Point AdaptiveControls::take_camera_drag() {
    return std::exchange(camera_, Point{});
}
bool AdaptiveControls::take_menu() {
    return std::exchange(menu_, false);
}
bool AdaptiveControls::take_dpad_toggle() {
    return std::exchange(dpad_toggle_, false);
}
int AdaptiveControls::take_haptics() {
    return std::exchange(haptics_, 0);
}
} // namespace mhp3rd::input::touch
