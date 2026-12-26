#include "ui/touch_overlay.hpp"
#include "ui/touch_icons_data.hpp"
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>

namespace mhp3rd::ui {
namespace {
using E = input::touch::AdaptiveElement;
using H = input::touch::HubPrompt;
using D = input::touch::AttackDirection;
using P = input::touch::AttackProfile;
using I = touch_icons::Icon;
ImU32 colour(unsigned rgb, float alpha) {
    return IM_COL32(
        (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, static_cast<int>(255 * std::clamp(alpha, 0.f, 1.f)));
}
unsigned note_colour(game::weapon::HornNote note) {
    using enum game::weapon::HornNote;
    switch (note) {
    case White:
        return 0xffffffu;
    case Purple:
        return 0xd393ffu;
    case Red:
        return 0xff6060u;
    case Blue:
        return 0x638dffu;
    case Green:
        return 0x75ee85u;
    case Yellow:
        return 0xffed57u;
    case Cyan:
        return 0x59efffu;
    case Orange:
        return 0xff9a42u;
    }
    return 0xf1edd8u;
}
void icon(ImDrawList *list, I id, ImVec2 centre, float size, float alpha, bool held, unsigned tint = 0) {
    const auto &glyph = touch_icons::glyphs[static_cast<unsigned>(id)];
    const auto ink = colour(tint ? tint : held && glyph.colour == 0xf1edd8u ? 0xffd38au : glyph.colour, alpha);
    const float scale = size / 64.f;
    for (unsigned i = glyph.first; i < glyph.first + glyph.count; ++i) {
        const auto &path = touch_icons::paths[i];
        // Fixed asset bounds: no per-frame heap allocations or runtime SVG parsing.
        std::array<ImVec2, 256> points;
        if (path.count > points.size()) continue;
        for (unsigned j = 0; j < path.count; ++j) {
            const auto &v = touch_icons::points[path.first + j];
            points[j] = {centre.x + (v.x - 32) * scale, centre.y + (v.y - 32) * scale};
        }
        if (path.filled && path.count >= 3)
            list->AddConcavePolyFilled(points.data(), static_cast<int>(path.count), ink);
        if (path.width > 0) {
            const float width = std::max(.7f, path.width * scale);
            list->AddPolyline(points.data(), static_cast<int>(path.count), ink,
                path.closed ? ImDrawFlags_Closed : ImDrawFlags_None, width);
            if (!path.closed) {
                list->AddCircleFilled(points.front(), width * .5f, ink);
                list->AddCircleFilled(points[path.count - 1], width * .5f, ink);
            }
        }
    }
}
void frame(ImDrawList *list, ImVec2 c, float r, float a, bool held) {
    list->AddCircleFilled(c, r, colour(held ? 0x293b3du : 0x142126u, a * .9f));
    list->AddCircle(c, r * .97f, colour(0x080e11u, a), 0, std::max(1.f, r * .065f));
    list->AddCircle(c, r * .90f, colour(held ? 0xf7d48au : 0x94b2aeu, a), 0, std::max(1.f, r * .04f));
    list->AddCircle(c, r * .80f, colour(0x9f773fu, a), 0, std::max(.8f, r * .03f));
}
void hub_signal(ImDrawList *list, ImVec2 c, float r, float a, bool held, bool offline) {
    const ImVec2 origin{c.x, c.y + r * .37f};
    const auto shadow = colour(0x080e11u, a);
    const float stroke = std::max(1.2f, r * .115f);
    const float outline = std::max(1.f, r * .065f);
    const auto signal = [&](ImU32 ink, float width) {
        constexpr float pi = std::numbers::pi_v<float>;
        for (const float size : {.32f, .58f, .84f}) {
            const float radius = r * size;
            list->PathArcTo(origin, radius, 1.25f * pi, 1.75f * pi, 12);
            list->PathStroke(ink, 0, width);
            const float offset = radius / std::numbers::sqrt2_v<float>;
            list->AddCircleFilled({origin.x - offset, origin.y - offset}, width * .5f, ink);
            list->AddCircleFilled({origin.x + offset, origin.y - offset}, width * .5f, ink);
        }
        list->AddCircleFilled(origin, width * .5f + r * .045f, ink);
    };
    signal(shadow, stroke + outline);
    signal(colour(held ? 0xffd38au : 0xf1edd8u, a), stroke);
    if (offline) {
        const float d = r * .38f;
        const auto cross = [&](ImU32 ink, float width) {
            list->AddLine({c.x - d, c.y - d}, {c.x + d, c.y + d}, ink, width);
            list->AddLine({c.x - d, c.y + d}, {c.x + d, c.y - d}, ink, width);
        };
        cross(shadow, stroke + outline);
        cross(colour(0xff5151u, std::max(.85f, a)), stroke);
    }
}
void hub_icon(ImDrawList *list, E element, H prompt, ImVec2 c, float r, float a, bool held) {
    if (prompt == H::Hall || prompt == H::HallOffline) {
        hub_signal(list, c, r, a, held, element == E::Evade || prompt == H::HallOffline);
        return;
    }
    // A small grid keeps strokes, gaps and the dark outline legible at phone sizes.
    const float unit = r / 17.f;
    const auto at = [&](float x, float y) { return ImVec2{c.x + x * unit, c.y + y * unit}; };
    const auto draw = [&](ImU32 ink, float width) {
        const auto path = [&](std::initializer_list<ImVec2> points, bool closed = false) {
            for (const auto p : points) list->PathLineTo(at(p.x, p.y));
            list->PathStroke(ink, closed ? ImDrawFlags_Closed : ImDrawFlags_None, width);
        };
        const auto dot = [&](float x, float y, float extra) {
            list->AddCircleFilled(at(x, y), width * .5f + extra * unit, ink);
        };
        if (element == E::Evade) {
            // Select Destination uses the secondary door action.
            path({{-10, -5}, {-3.5f, -8.5f}, {3.5f, -5}, {10, -8.5f}, {10, 5}, {3.5f, 8.5f}, {-3.5f, 5}, {-10, 8.5f}},
                true);
            path({{-3.5f, -8.5f}, {-3.5f, 5}});
            path({{3.5f, -5}, {3.5f, 8.5f}});
            return;
        }
        switch (prompt) {
        case H::Door:
            path({{-4, -5}, {-4, -9}, {8, -9}, {8, 9}, {-4, 9}, {-4, 5}});
            path({{-10, 0}, {3, 0}});
            path({{-1, -4}, {3, 0}, {-1, 4}});
            break;
        case H::Home:
            path({{-10, 0}, {0, -9}, {10, 0}});
            path({{-7, -2}, {-7, 8}, {-2, 8}, {-2, 2}, {2, 2}, {2, 8}, {7, 8}, {7, -2}});
            break;
        case H::Farm:
            path({{-7, 8}, {7, 8}});
            path({{0, 8}, {0, -1}});
            list->PathLineTo(at(0, 2));
            list->PathBezierQuadraticCurveTo(at(-8, 2), at(-9, -5));
            list->PathBezierQuadraticCurveTo(at(-1, -5), at(0, 2));
            list->PathStroke(ink, ImDrawFlags_Closed, width);
            list->PathLineTo(at(0, 0));
            list->PathBezierQuadraticCurveTo(at(8, 0), at(9, -8));
            list->PathBezierQuadraticCurveTo(at(1, -8), at(0, 0));
            list->PathStroke(ink, ImDrawFlags_Closed, width);
            break;
        case H::Departure:
            path({{-6, 9}, {-6, -9}, {9, -4}, {-6, 2}});
            break;
        case H::Training:
            list->AddCircle(c, 9 * unit, ink, 0, width);
            list->AddCircle(c, 5 * unit, ink, 0, width);
            dot(0, 0, .4f);
            break;
        case H::Save:
            path({{-8, -8}, {4, -8}, {8, -4}, {8, 8}, {-8, 8}}, true);
            path({{-4, -8}, {-4, -3}, {2, -3}, {2, -8}});
            path({{-4, 8}, {-4, 2}, {4, 2}, {4, 8}});
            break;
        case H::ItemBox:
            path({{-9, 7}, {-9, -3}, {-6, -7}, {6, -7}, {9, -3}, {9, 7}}, true);
            path({{-9, 0}, {9, 0}});
            path({{0, 0}, {0, 4}});
            break;
        case H::QuestBoard:
            path({{-8, -8}, {8, -8}, {8, 6}, {-8, 6}}, true);
            path({{-5, 6}, {-5, 10}});
            path({{5, 6}, {5, 10}});
            path({{0, -5}, {0, 0}});
            dot(0, 3, .2f);
            break;
        case H::Bookshelf:
            path({{-8, -7}, {-8, 7}});
            path({{-3, -9}, {-3, 7}});
            path({{1, -6}, {7, 7}});
            path({{-10, 7}, {10, 7}});
            break;
        case H::CompanionBoard:
            path({{-9, -8}, {-4, -4}, {4, -4}, {9, -8}, {9, 2}, {7, 6}, {3, 8}, {-3, 8}, {-7, 6}, {-9, 2}}, true);
            dot(-4, 0, .4f);
            dot(4, 0, .4f);
            path({{-2, 3}, {0, 4}, {2, 3}});
            break;
        case H::HotSpring:
            path({{-10, 2}, {-6, 8}, {6, 8}, {10, 2}}, true);
            for (float x : {-5.f, 0.f, 5.f}) path({{x, -9}, {x - 1, -6}, {x + 1, -2}});
            break;
        case H::Change:
            path({{-4, -8}, {-10, -4}, {-8, 1}, {-6, 0}, {-6, 8}, {6, 8}, {6, 0}, {8, 1}, {10, -4}, {4, -8}, {2, -5},
                     {-2, -5}},
                true);
            break;
        default:
            break;
        }
    };
    const float width = std::max(1.2f, 2 * unit);
    draw(colour(0x080e11u, a), width + std::max(1.f, unit));
    draw(colour(held ? 0xffd38au : 0xf1edd8u, a), width);
}
void centred(ImDrawList *list, ImVec2 c, float size, const char *text, ImU32 col) {
    auto *font = ImGui::GetFont();
    const auto extent = font->CalcTextSizeA(size, 1e9f, 0, text);
    list->AddText(font, size, {c.x - extent.x * .5f, c.y - extent.y * .5f}, col, text);
}
I weapon_icon(P profile, D direction) {
    switch (profile) {
    case P::GreatSword:
        return direction == D::Primary || direction == D::Up ? I::GreatSwordCharge
            : direction == D::Right                          ? I::GreatSwordSweep
                                                             : I::GreatSword;
    case P::HuntingHorn:
        return I::HuntingHorn;
    case P::Lance:
        return I::Lance;
    case P::Gunlance:
        return I::Gunlance;
    case P::SwitchAxe:
        return I::SwitchAxe;
    case P::LightBowgun:
        return I::LightBowgun;
    case P::HeavyBowgun:
        return I::HeavyBowgun;
    case P::Bow:
        return I::Bow;
    case P::SwordAndShield:
        return I::SwordAttack;
    case P::DualBlades:
        return direction == D::Left || direction == D::Right ? I::DualBladesSpin : I::DualBlades;
    case P::Hammer:
        // Circle is the ordinary side swing, not evidence of a charged spin.
        return I::Hammer;
    default:
        return I::LongSword;
    }
}
I special_icon(P profile, D direction) {
    switch (profile) {
    case P::GreatSword:
        return I::GreatSwordGuard;
    case P::SwordAndShield:
        return direction == D::Left || direction == D::Right || direction == D::Down ? I::GuardAttack : I::ShieldGuard;
    case P::DualBlades:
        return I::DemonMode;
    case P::Hammer:
        return I::HammerCharge;
    case P::HuntingHorn:
        return I::Recital;
    case P::Lance:
    case P::Gunlance:
        return I::Guard;
    case P::SwitchAxe:
        return I::Morph;
    case P::LightBowgun:
    case P::HeavyBowgun:
    case P::Bow:
        return I::Scope;
    default:
        return I::SpiritSlash;
    }
}
I element_icon(E e, input::touch::AdaptiveMode mode, bool sheathed, P profile, D direction) {
    if (mode == input::touch::AdaptiveMode::Interface) {
        if (e == E::Alternate) return I::Confirm;
        if (e == E::Evade) return I::Cancel;
    }
    switch (e) {
    case E::Attack:
        return sheathed ? I::DrawWeapon : weapon_icon(profile, direction);
    case E::Special:
        return mode == input::touch::AdaptiveMode::Hub || sheathed ? I::Sprint : special_icon(profile, direction);
    case E::Alternate:
        if (mode == input::touch::AdaptiveMode::Quest && !sheathed && input::touch::ranged_profile(profile))
            return profile == P::Bow ? I::Coating : I::Ammunition;
        return mode == input::touch::AdaptiveMode::Hub ? I::Talk : I::Interact;
    case E::Evade:
        return I::Evade;
    case E::Interact:
        if (mode == input::touch::AdaptiveMode::Hub) return I::Interact;
        return sheathed ? I::UseItem : I::Sheathe;
    case E::LeftFire:
        return profile == P::Bow ? I::BowShot : weapon_icon(profile, direction);
    case E::R3:
        return I::LockOn;
    case E::DpadToggle:
        return I::DPad;
    case E::Start:
        return I::Interface;
    case E::Select:
        return I::Select;
    case E::LeftShoulder:
        return I::CameraCenter;
    case E::InterfaceToggle:
        return I::Interface;
    default:
        return I::Menu;
    }
}
} // namespace
const char *adaptive_profile_name(P profile) {
    switch (profile) {
    case P::LongSword:
        return "Long Sword";
    case P::GreatSword:
        return "Great Sword";
    case P::SwordAndShield:
        return "Sword and Shield";
    case P::DualBlades:
        return "Dual Blades";
    case P::Hammer:
        return "Hammer";
    case P::HuntingHorn:
        return "Hunting Horn";
    case P::Lance:
        return "Lance";
    case P::Gunlance:
        return "Gunlance";
    case P::SwitchAxe:
        return "Switch Axe";
    case P::LightBowgun:
        return "Light Bowgun";
    case P::HeavyBowgun:
        return "Heavy Bowgun";
    case P::Bow:
        return "Bow";
    default:
        return "Ordinary Buttons";
    }
}
const char *adaptive_gesture_help(E element, P profile) {
    if (element == E::Scope)
        return "Tap to open or close the scope. Choose Bowgun Quick Aim Type 2 in the game to use both sights.";
    if (element == E::Reload)
        return profile == P::Gunlance
            ? "Tap once for a full reload. If guard is unavailable, the request expires. For a quick reload, flick right after shelling."
            : "Tap to reload with Triangle, including while aiming or looking through the scope.";
    if (element == E::Attack || (element == E::LeftFire && (profile == P::LightBowgun || profile == P::HeavyBowgun)))
        switch (profile) {
        case P::LongSword:
            return "Tap/hold: strike. Up: thrust. Down: fade slash. Left/right: side fade after an eligible attack.";
        case P::GreatSword:
            return "Tap: slash. Hold or up: charge; lift to release. Right: sweep. Down: rising slash. Left: kick.";
        case P::SwordAndShield:
            return "Tap: sword chain. Up: combined attack. Right: spin. Down: horizontal chain. Left: Circle with your movement.";
        case P::DualBlades:
            return "Tap for the primary chain. Flick up for a combined attack or left and right for side attacks without turning.";
        case P::Hammer:
            return "Tap: primary chain or follow-up. Right: side swing. Charge on the separate weapon button.";
        case P::HuntingHorn:
            return "Colors follow the equipped horn. Tap for note 1. Right or down (handle) plays note 2. Left (backward) or up (slam) plays note 3.";
        case P::Lance:
            return "Tap for a mid thrust. Flick up for a high thrust, right to sweep or down to charge.";
        case P::Gunlance:
            return "Tap to thrust. Flick up for a rising slash, right to shell or down for Wyvern's Fire. Flick right again after shelling to quick reload.";
        case P::SwitchAxe:
            return "Tap for the primary combo. Flick right for Circle, up for Select or down for the combined attack. In Sword Mode, flick down for Element Discharge.";
        case P::LightBowgun:
            return "Tap or hold to fire. Flick up for a melee attack. Use Reload to load ammunition. Both fire buttons work the same while aiming.";
        case P::HeavyBowgun:
            return "Tap or hold to fire. Flick up for a melee attack or left for crouching fire. Use Reload to load ammunition. Both fire buttons work the same while aiming.";
        case P::Bow:
            return "Hold: charge; lift to fire. Up: Circle; after charging it adds Circle without releasing Triangle for Arc Shot. Down is unassigned. In aim mode swipe either fire button up for Arc Shot.";
        default:
            return "Ordinary button input. A recognized weapon with the default binding enables its gestures.";
        }
    if (element == E::Special) switch (profile) {
        case P::LongSword:
            return "Hold R for Spirit attack. The game controls the Spirit chain and gauge.";
        case P::GreatSword:
            return "Hold to guard; lift to release. Main tap while guarding requests a kick.";
        case P::SwordAndShield:
            return "Hold to guard. Left/right: guarded attack. Down: R + Triangle. Up keeps guarding; evade is separate.";
        case P::DualBlades:
            return "Tap to request Demon Mode on/off. The game controls stamina and mode transitions.";
        case P::Hammer:
            return "Hold to charge; lift to release. Movement selects the native charge result. Evade cancels where the game permits.";
        case P::HuntingHorn:
            return "Tap to play a recital. Tap again during the follow-up window for an encore. Steer with the movement stick.";
        case P::Lance:
            return "Hold to guard. Flick left to thrust in place, up to advance while guarding or right to counter.";
        case P::Gunlance:
            return "Hold to guard. Flick left for a guarded thrust. Use Reload for R + Circle.";
        case P::SwitchAxe:
            return "Tap to morph, perform a morph attack or reload, depending on the current mode and gauge.";
        case P::LightBowgun:
        case P::HeavyBowgun:
            return "Tap to toggle quick aim. Drag on open screen space to aim. With quick aim off, flick up to open the scope. Tap or flick up again to close it.";
        case P::Bow:
            return "Tap to enter/leave aim. Drag free screen space to aim. In aim mode either fire button holds charge and shoots on release; swipe up adds Circle for Arc Shot. Outside aim, up sends Circle; down is unassigned; an upward flick also preserves a held charge.";
        default:
            return "Ordinary R button; sprint while the weapon is sheathed.";
        }
    if (element == E::Alternate) {
        if (input::touch::ranged_profile(profile))
            return profile == P::Bow
                ? "Swipe left/right: previous/next coating. Tap: attach/remove coating. Release charge/aim before selecting."
                : "Release fire, then swipe left or right to change ammunition one slot at a time. This also exits aim.";
        return "Fallback Circle button. Hidden during supported melee attack gestures; available for native interfaces.";
    }
    if (element == E::Interact)
        return "Separate Square action to sheathe. While sheathed it uses the item; in the village it interacts.";
    if (element == E::LeftFire)
        return "Appears on the left only while Bow aim is toggled on. Hold to charge; release to shoot while your right thumb aims. Swipe up for Arc Shot. It shares one charge with the main button.";
    if (element == E::DPad)
        return "Drag across the cross to change direction. Diagonals press two directions; the centre is neutral.";
    return "";
}
void draw_adaptive_element(ImDrawList *list, E e, const input::touch::Placed &p, const input::touch::Point &thumb,
    const ElementLook &look, D direction, input::touch::AdaptiveMode mode, input::touch::WeaponPosture posture,
    P profile) {
    const float a = std::clamp(look.opacity, .1f, 1.f) * (look.hidden ? .35f : 1.f);
    const bool sheathed = mode == input::touch::AdaptiveMode::Quest && posture == input::touch::WeaponPosture::Sheathed;
    const float r = p.radius;
    const ImVec2 c{p.centre.x, p.centre.y};
    const auto col = colour(0xf1edd8u, a), accent = colour(0xffd38au, std::max(a, .8f));
    if (e == E::ItemBar) {
        list->AddRectFilled(
            {c.x - p.half_width, c.y - r}, {c.x + p.half_width, c.y + r}, colour(0x142126u, a), r * .3f);
        list->AddRect({c.x - p.half_width, c.y - r}, {c.x + p.half_width, c.y + r}, col, r * .3f);
        const bool drawn = mode == input::touch::AdaptiveMode::Quest && posture == input::touch::WeaponPosture::Drawn;
        icon(list, drawn && profile != P::SwordAndShield ? I::Sheathe : I::UseItem, c, r * 1.6f, a, look.held);
        centred(list, {c.x - p.half_width + r, c.y}, r, "<", col);
        centred(list, {c.x + p.half_width - r, c.y}, r, ">", col);
    } else if (e == E::DPad) {
        // One continuous, bevelled cross. The centre remains the input dead zone.
        constexpr float w = .36f, b = .08f;
        constexpr ImVec2 shape[] = {{-w, -1 + b}, {-w + b, -1}, {w - b, -1}, {w, -1 + b}, {w, -w - b}, {w + b, -w},
            {1 - b, -w}, {1, -w + b}, {1, w - b}, {1 - b, w}, {w + b, w}, {w, w + b}, {w, 1 - b}, {w - b, 1},
            {-w + b, 1}, {-w, 1 - b}, {-w, w + b}, {-w - b, w}, {-1 + b, w}, {-1, w - b}, {-1, -w + b}, {-1 + b, -w},
            {-w - b, -w}, {-w, -w - b}};
        std::array<ImVec2, std::size(shape)> outline;
        const auto scaled = [&](float factor) {
            for (std::size_t i = 0; i < outline.size(); ++i)
                outline[i] = {c.x + shape[i].x * r * factor, c.y + shape[i].y * r * factor};
        };
        scaled(.96f);
        list->AddConcavePolyFilled(outline.data(), static_cast<int>(outline.size()), colour(0x142126u, a * .9f));
        list->AddPolyline(outline.data(), static_cast<int>(outline.size()), colour(0x080e11u, a), ImDrawFlags_Closed,
            std::max(2.f, r * .075f));
        list->AddPolyline(outline.data(), static_cast<int>(outline.size()), colour(0x94b2aeu, a), ImDrawFlags_Closed,
            std::max(1.f, r * .035f));
        scaled(.84f);
        list->AddPolyline(outline.data(), static_cast<int>(outline.size()), colour(0x9f773fu, a * .8f),
            ImDrawFlags_Closed, std::max(.8f, r * .02f));
        constexpr unsigned bits[] = {0x10, 0x20, 0x40, 0x80};
        constexpr float dx[] = {0, 1, 0, -1}, dy[] = {-1, 0, 1, 0};
        for (unsigned i = 0; i < 4; ++i) {
            const auto point = [&](float along, float across) {
                return ImVec2{c.x + r * (dx[i] * along - dy[i] * across), c.y + r * (dy[i] * along + dx[i] * across)};
            };
            const bool pressed = (look.directions & bits[i]) != 0;
            if (pressed) {
                const ImVec2 face[] = {point(.30f, -.25f), point(.74f, -.25f), point(.82f, -.17f), point(.82f, .17f),
                    point(.74f, .25f), point(.30f, .25f)};
                list->AddConvexPolyFilled(face, 6, colour(0xffd38au, a * .28f));
            }
            const ImVec2 arrow[] = {point(.57f, -.12f), point(.71f, 0), point(.57f, .12f)};
            list->AddPolyline(arrow, 3, pressed ? accent : col, 0, std::max(1.5f, r * .045f));
        }
        // A quiet centre mark joins the arms without suggesting a fifth button.
        const ImVec2 centre[] = {
            {c.x, c.y - r * .10f}, {c.x + r * .10f, c.y}, {c.x, c.y + r * .10f}, {c.x - r * .10f, c.y}};
        list->AddPolyline(centre, 4, colour(0x94b2aeu, a * .45f), ImDrawFlags_Closed, std::max(.8f, r * .02f));
    } else if (e == E::Scope || e == E::Reload) {
        frame(list, c, r, a, look.held);
        const auto ink = look.held ? accent : col;
        const float stroke = std::max(1.5f, r * .085f);
        const auto point = [&](float x, float y) { return ImVec2{c.x + x * r, c.y + y * r}; };
        if (e == E::Scope) {
            // A magnified reticle distinguishes the scope from quick aim.
            list->AddCircle(point(-.10f, -.10f), r * .36f, ink, 0, stroke);
            list->AddLine(point(.15f, .15f), point(.47f, .47f), ink, stroke * 1.65f);
            list->AddLine(point(-.31f, -.10f), point(.11f, -.10f), ink, stroke * .75f);
            list->AddLine(point(-.10f, -.31f), point(-.10f, .11f), ink, stroke * .75f);
        } else {
            // A clockwise arrow around one cartridge.
            list->PathArcTo(c, r * .48f, -.1f, 5.34f, 28);
            list->PathStroke(ink, 0, stroke);
            list->AddTriangleFilled(point(.45f, -.24f), point(.32f, -.65f), point(.06f, -.35f), ink);
            list->AddRectFilled(point(-.11f, -.12f), point(.11f, .18f), ink);
            list->AddTriangleFilled(point(-.11f, -.12f), point(0, -.32f), point(.11f, -.12f), ink);
            list->AddLine(point(-.14f, .27f), point(.14f, .27f), ink, stroke);
        }
    } else if (e == E::Stick) {
        frame(list, c, r, a * .7f, look.held);
        const float dx = thumb.x - c.x, dy = thumb.y - c.y, length = std::hypot(dx, dy);
        const float k = length > r ? r / length : 1.f;
        list->AddCircleFilled(look.held ? ImVec2{c.x + dx * k, c.y + dy * k} : c, r * .35f, col);
    } else {
        const bool quest_action = !sheathed && mode == input::touch::AdaptiveMode::Quest;
        const bool aiming = quest_action && look.bow_aiming && input::touch::ranged_profile(profile);
        const bool aimed_fire = aiming && (e == E::Attack || e == E::LeftFire);
        const bool held = look.held || (aiming && e == E::Special);
        frame(list, c, r, a, held);
        ImVec2 cap = c;
        // The editor and unfiltered layouts use the configured gesture legend.
        // A live window with zero choices is meaningful on either fire button.
        auto hints = look.available;
        if (!hints && (aimed_fire || (quest_action && profile != P::LongSword && (e == E::Attack || e == E::Special))))
            hints =
                input::touch::gesture_directions(e == E::Special ? input::touch::secondary_profile(profile) : profile);
        // A shield remains a stick even when all its flicks are closed.
        const bool shield =
            e == E::Special && (profile == P::SwordAndShield || profile == P::Lance || profile == P::Gunlance);
        const bool selector = quest_action &&
            (aimed_fire || (e == E::Attack && profile != P::Off) || shield ||
                (e == E::Special && hints.value_or(0) != 0));
        const auto *notes = quest_action && profile == P::HuntingHorn && e == E::Attack && look.horn_notes
            ? &*look.horn_notes
            : nullptr;
        if (selector) {
            ImVec2 axis{};
            if (direction == D::Up) axis.y = -1;
            if (direction == D::Down) axis.y = 1;
            if (direction == D::Left) axis.x = -1;
            if (direction == D::Right) axis.x = 1;
            if (direction != D::None) {
                const float dx = thumb.x - c.x, dy = thumb.y - c.y, length = std::hypot(dx, dy);
                if (std::isfinite(length) && length > 0) {
                    const float k = std::min(r * .22f / length, 1.f);
                    cap = {c.x + dx * k, c.y + dy * k};
                } else {
                    cap = {c.x + axis.x * r * .22f, c.y + axis.y * r * .22f};
                }
            }
            // A persistent inner cap identifies a gesture surface, including at rest.
            list->AddCircleFilled(cap, r * .58f, colour(held ? 0x293b3du : 0x1c2d31u, a));
            list->AddCircle(cap, r * .58f, colour(held ? 0xffd38au : 0x94b2aeu, a), 0, std::max(1.f, r * .025f));
            const auto arrow = [&](ImVec2 axis, D choice) {
                const bool selected = direction == choice;
                const bool uncertain = (look.uncertain & (1u << static_cast<unsigned>(choice))) != 0;
                // Outside the contact circle: these are direction hints, not extra buttons.
                const float reach = r * (selected ? 1.36f : 1.30f);
                const float base = r * 1.12f, wing = r * (selected ? .20f : .17f);
                const ImVec2 points[] = {{c.x + axis.x * base - axis.y * wing, c.y + axis.y * base + axis.x * wing},
                    {c.x + axis.x * reach, c.y + axis.y * reach},
                    {c.x + axis.x * base + axis.y * wing, c.y + axis.y * base - axis.x * wing}};
                const float width = std::max(1.5f, r * (selected ? .075f : .06f));
                const float alpha = std::max(a, .85f) * (uncertain && !selected ? .48f : 1.f);
                list->AddPolyline(points, 3, colour(0x080e11u, alpha), 0, width + std::max(2.f, r * .05f));
                // Keep the pitch color while selected. Reach, width and opacity signal a press.
                const auto rgb = notes
                    ? note_colour(choice == D::Up || choice == D::Left ? notes->third : notes->second)
                    : selected ? 0xffd38au
                               : 0xf1edd8u;
                list->AddPolyline(points, 3, colour(rgb, alpha), 0, width);
            };
            // Highlight the active sight without showing an entry arrow.
            if (e == E::Special && aiming) hints = 0;
            if (hints) {
                constexpr D choices[] = {D::Up, D::Down, D::Left, D::Right};
                constexpr ImVec2 axes[] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
                for (unsigned i = 0; i < 4; ++i) {
                    const auto bit = 1u << static_cast<unsigned>(choices[i]);
                    if (*hints & bit) arrow(axes[i], choices[i]);
                }
            } else if (axis.x != 0 || axis.y != 0) {
                arrow(axis, direction);
            }
        }
        const bool ordinary = input::touch::uses_interface_layout(mode) || (quest_action && profile == P::Off);
        if (quest_action && e == E::Alternate && input::touch::ranged_profile(profile) && !ordinary) {
            centred(list, {c.x - r * .72f, c.y}, r * .45f, "<", col);
            centred(list, {c.x + r * .72f, c.y}, r * .45f, ">", col);
        }
        const H prompt = mode == input::touch::AdaptiveMode::Hub ? look.hub_prompt : H::None;
        const bool secondary_door =
            e == E::Evade && mode == input::touch::AdaptiveMode::Hub && (prompt == H::Hall || look.hub_destination);
        if ((e == E::Interact && prompt != H::None) || secondary_door) {
            hub_icon(list, e, prompt, c, r, a, held);
        } else if (mode == input::touch::AdaptiveMode::Gestures &&
            (e == E::Attack || e == E::Alternate || e == E::Evade || e == E::Interact)) {
            using C = input::touch::Control;
            const auto symbol = e == E::Attack ? C::Triangle
                : e == E::Alternate            ? C::Circle
                : e == E::Evade                ? C::Cross
                                               : C::Square;
            draw_psp_symbol(list, symbol, c, r, held ? accent : col, std::max(1.5f, r * .08f));
        } else if (ordinary && (e == E::Attack || e == E::Interact)) {
            const float z = r * .37f;
            if (e == E::Attack)
                list->AddTriangle({c.x, c.y - z}, {c.x - z, c.y + z}, {c.x + z, c.y + z}, col, 2.f);
            else
                list->AddRect({c.x - z, c.y - z}, {c.x + z, c.y + z}, col, 0, 0, 2.f);
        } else if (ordinary && (e == E::Special || e == E::LeftShoulder)) {
            centred(list, c, r * .85f, e == E::Special ? "R" : "L", col);
        } else {
            const auto glyph =
                aimed_fire && profile == P::Bow ? I::BowShot : element_icon(e, mode, sheathed, profile, direction);
            icon(list, glyph, cap, r * (selector ? 1.10f : 1.35f),
                (e == E::Attack || aimed_fire) &&
                        (direction == D::Blocked || (profile == P::LongSword && look.available && !*look.available))
                    ? a * .4f
                    : a,
                held, notes ? note_colour(notes->first) : 0u);
        }
    }
    if (look.hidden) list->AddLine({c.x - r * .7f, c.y + r * .7f}, {c.x + r * .7f, c.y - r * .7f}, col, 2.f);
    if (look.selected && e != E::ItemBar) list->AddCircle(c, r + 4, accent, 0, 2.f);
}
void draw_adaptive_controls(const input::touch::AdaptiveControls &controls, float opacity, std::uint64_t ms) {
    auto *list = ImGui::GetBackgroundDrawList();
    if (controls.commands_open()) {
        const auto &a = controls.placed(E::YakumoMenu);
        const auto &b = controls.placed(E::InterfaceToggle);
        const float step = a.radius * 3.3f;
        list->AddRectFilled({a.centre.x - a.radius * 1.4f, a.centre.y - a.radius * 1.4f},
            {a.centre.x + 2 * step + a.radius * 1.4f, b.centre.y + a.radius * 2.f}, colour(0x101b20u, .96f),
            a.radius * .4f);
    }
    const auto profile = controls.weapon_profile();
    const auto prompt = controls.hub_prompt();
    const bool destination = controls.hub_destination();
    const bool scoped = controls.bowgun_scoped();
    const bool aiming = controls.bow_aiming() || controls.bowgun_aiming() || scoped;
    for (std::size_t i = 0; i < input::touch::kAdaptiveElements; ++i) {
        const auto e = static_cast<E>(i);
        if (!controls.visible(e)) continue;
        if (e == E::ItemBar && controls.items_follow_hud()) continue;
        if (e == E::Stick && controls.layout().floating_stick && !controls.held(e)) continue;
        auto p = controls.placed(e);
        if (e == E::Stick) p.centre = controls.stick_origin();
        ElementLook look;
        look.bow_aiming = aiming;
        look.hub_prompt = prompt;
        look.hub_destination = destination;
        look.opacity = opacity;
        look.held = controls.held(e) || (e == E::Scope && scoped);
        if (e == E::Attack) {
            look.available = controls.available();
            if (profile == P::HuntingHorn) look.horn_notes = game::weapon::current_horn_notes();
        }
        if (const auto swipes = controls.swipes(e)) {
            look.available = swipes->enabled;
            look.uncertain = swipes->uncertain;
        }
        if (e == E::Special && !controls.bow_toggle_enabled() && input::touch::ranged_profile(profile))
            look.available = 0;
        if (e == E::DPad) look.directions = controls.dpad_held();
        const auto direction = controls.attack_direction(ms, e);
        const auto thumb = e == E::Attack || e == E::LeftFire || e == E::Special ? controls.attack_thumb(ms, e)
                                                                                 : controls.stick_thumb();
        draw_adaptive_element(list, e, p, thumb, look, direction, controls.mode(), controls.weapon_posture(), profile);
        if (controls.commands_open() && e != E::Pause) {
            const char *label = e == E::YakumoMenu ? "Yakumo"
                : e == E::Start                    ? "Game Menu"
                : e == E::Select                   ? "Select"
                : e == E::LeftShoulder
                ? (controls.mode() == input::touch::AdaptiveMode::Gestures           ? "Toggle List"
                          : controls.mode() == input::touch::AdaptiveMode::Interface ? "Previous Page"
                                                                                     : "Camera")
                : "Interface / Auto";
            centred(list, {p.centre.x, p.centre.y + p.radius * 1.55f}, std::max(9.f, p.radius * .55f), label,
                colour(0xf1edd8u, 1));
        }
    }
}
} // namespace mhp3rd::ui
