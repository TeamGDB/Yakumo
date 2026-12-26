#include "game/control_context.hpp"
#include "game/guest_ram.hpp"
#include <string_view>

namespace mhp3rd::game::control_context {
namespace {
constexpr std::uint32_t kTask = 0x0A05E600u;
constexpr std::uint32_t kResult = 0x0A1BB000u;
constexpr std::uint32_t kHubState = 0x0A25DD28u;
constexpr std::uint32_t kMenu = 0x09FF53B0u;
Context snapshot;
bool named(const Ram &ram, std::uint32_t at, std::string_view name) {
    if (!ram.contains(at, 64u) || ram.load32(at) != 0x336F574Du || ram.load32(at + 8u) != at) return false;
    for (std::size_t i = 0; i < name.size(); ++i)
        if (ram.load8(at + 32u + static_cast<std::uint32_t>(i)) != name[i]) return false;
    return ram.load8(at + 32u + static_cast<std::uint32_t>(name.size())) == 0u;
}
bool object(const Ram &ram, std::uint32_t slot, std::size_t size, std::uint32_t &out) {
    if (!ram.contains(slot, 4u)) return false;
    out = ram.load32(slot);
    return out >= 0x08800000u && out < 0x0C000000u && !(out & 3u) &&
        size <= 0x0C000000u - out && ram.contains(out, size);
}

// NPJB-40001 lobby dispatcher. Use the same selected contact and map
// interaction as the game. The text at the top left can time out, and
// talking to an NPC may have no text prompt at all.
std::optional<HubActions> hub_actions(const Ram &ram, std::uint32_t state) {
    std::uint32_t character{}, actors{}, actor{};
    if (!ram.contains(state, 0x14Eu) || ram.load16(state + 0x1Au) ||
        !object(ram, 0x08AB3640u, 0x990u, character) || !object(ram, 0x09FBE794u, 8u + 6u * 4u, actors))
        return std::nullopt;
    const auto slot = ram.load8(character + 0x26u);
    if (slot >= 6u || !object(ram, actors + 8u + 4u * slot, 0x146Au, actor) ||
        ram.load32(actor) != 0x0896FBC8u || ram.load16(actor + 0x60u) != slot ||
        !(ram.load32(actor + 4u) & 1u) || !ram.load8(actor + 0x1422u) || ram.load8(actor + 0x52Du))
        return std::nullopt;
    const auto action = ram.load8(actor + 0x18Cu);
    if (action != 0 && action != 14) return std::nullopt;
    if (action == 14u) {
        // The lobby switches to Stand Up and Gestures once the hunter sits.
        // Contacts and the standing prompt may still linger during the transition.
        const auto phase = ram.load8(actor + 0x18Du);
        if (phase == 20u) return HubActions{};
        if (phase == 21u) return HubActions{HubPrompt::Soaking};
    }

    HubActions result;
    std::uint32_t npc{}, target{};
    if (ram.load32(actor + 0x17Cu)) {
        if (!object(ram, actor + 0x17Cu, 0x3A3u, npc)) return std::nullopt;
        result.talk = ram.load8(npc + 0x3A2u) != 1u;
    } else if (ram.load16(actor + 0x1452u)) {
        // A contact list is still being populated. Keep manual controls.
        return std::nullopt;
    }
    if (!ram.load32(actor + 0x518u)) return result;
    if (!object(ram, actor + 0x518u, 24u, target)) return std::nullopt;
    switch (ram.load16(target + 2u)) {
    case 1: {
        // Village and home reference different rows of the same travel
        // table. Only destination 1 with the online flag offers both modes.
        const auto row = ram.load16(target + 0x16u);
        const auto room = 0x0A18411Cu + 20u * row;
        if (row >= 12u || !ram.contains(room, 4u)) return std::nullopt;
        const auto destination = ram.load16(room);
        const auto unlocks = ram.load16(character + 0x984u);
        if (destination == 1u && (ram.load8(room + 2u) & 1u)) {
            result.prompt = (unlocks & 1u) ? HubPrompt::Hall : HubPrompt::HallOffline;
            break;
        }
        if (destination == 3u && !(unlocks & 0x80u)) break;
        if (destination == 2u && !(ram.load16(character + 0x98Eu) & 0x800u)) break;
        result.prompt = destination == 3u ? HubPrompt::Home : destination == 2u ? HubPrompt::Farm : HubPrompt::Door;
        result.destination = ram.load8(room + 3u) < 4u && (unlocks & 0x80u) && !ram.load8(actor + 0x1469u);
        break;
    }
    case 2: {
        // Both village exits use the accepted quest flag. Online departure
        // instead depends on the gathering party's state.
        constexpr auto online = 0x014FA824u;
        std::uint32_t session{}, party{};
        if (!object(ram, 0x09FC8BE8u, online + 1u, session)) return std::nullopt;
        bool ready = ram.load8(state + 0x14Du) != 0;
        if (ram.load8(session + online) & 1u) {
            if (!object(ram, 0x08ABAE00u, 0x1BCEu, party)) return std::nullopt;
            const auto phase = ram.load8(party + 0x1BCDu);
            ready = phase >= 3u && phase <= 5u;
        }
        if (ready) result.prompt = HubPrompt::Departure;
        break;
    }
    case 3: result.prompt = HubPrompt::Training; break;
    case 4: result.prompt = HubPrompt::Save; break;
    case 5:
    case 6: result.prompt = HubPrompt::ItemBox; break;
    case 7: result.prompt = HubPrompt::QuestBoard; break;
    case 8: result.prompt = HubPrompt::Bookshelf; break;
    case 9:
    case 10: result.prompt = HubPrompt::CompanionBoard; break;
    case 12: result.prompt = HubPrompt::HotSpring; break;
    case 14: result.prompt = HubPrompt::Change; break;
    case 16:
        if (action == 0u) result.prompt = HubPrompt::HotSpring;
        break;
    default: return std::nullopt;
    }
    return result;
}
}
Context read(const Ram &ram) {
    std::uint32_t p{};
    if (named(ram, kTask, "lobby_task.ovl")) {
        // The lobby dispatcher: zero while walking, nonzero for conversations,
        // menus and departure. See the traced quest-start facts in DEBUG_MENU.
        if (!object(ram, kHubState, 4u, p) || ram.load32(p) != 0u) return {Scene::Hub, true};
        return {Scene::Hub, false, hub_actions(ram, p)};
    }
    if (named(ram, kTask, "game_task.ovl")) {
        // Rewards and the post-quest save prompt use a separate overlay while
        // the ordinary menu flags remain clear, including after Abandon.
        if (named(ram, kResult, "result.ovl")) return {Scene::Quest, true};
        // NPJB-40001 menu manager: +4 is Start's active state; +0x18
        // suppresses it while an interaction UI (such as supplies) owns input.
        // +0xB95 is an additional activation byte used by its active-state query. Observed
        // independently with Start, supplies and the return to walking.
        if (!object(ram, kMenu, 0xB96u, p)) return {Scene::Quest, true};
        return {Scene::Quest, ram.load8(p + 4u) != 0u || ram.load8(p + 0x18u) != 0u || ram.load8(p + 0xB95u) != 0u};
    }
    return {};
}
bool refresh(const Ram &ram) {
    const auto next = read(ram);
    const bool changed = next != snapshot;
    snapshot = next;
    return changed;
}
Context current() { return snapshot; }
} // namespace mhp3rd::game::control_context
