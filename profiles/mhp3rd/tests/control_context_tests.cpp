#include "game/control_context.hpp"
#include "game/guest_ram.hpp"
#include <iostream>
#include <iterator>
#include <string_view>
using namespace mhp3rd::game;
using namespace mhp3rd::game::control_context;
namespace {
int failures{};
void check(bool ok, const char *why) {
    if (!ok) {
        ++failures;
        std::cerr << why << '\n';
    }
}
void task(BufferRam &ram, std::string_view name, std::uint32_t at = 0x0A05E600u) {
    ram.store32(at, 0x336F574Du);
    ram.store32(at + 8, at);
    for (unsigned i = 0; i < 32 && ram.contains(at + 32 + i, 1u); ++i)
        ram.store8(at + 32 + i, i < name.size() ? name[i] : 0);
}
void walking_actions(BufferRam &ram) {
    constexpr auto state = 0x0A25DD2Cu, character = 0x09000000u, actors = 0x09002000u, actor = 0x09004000u;
    constexpr auto target = 0x09006000u, npc = 0x09008000u, rooms = 0x0A18411Cu;
    using H = HubPrompt;
    ram.store32(0x08AB3640u, character);
    ram.store32(0x09FBE794u, actors);
    ram.store8(character + 0x26u, 5);
    ram.store32(actors + 8u + 5u * 4u, actor);
    ram.store32(actor, 0x0896FBC8u);
    ram.store16(actor + 0x60u, 5);
    ram.store32(actor + 4u, 1);
    ram.store8(actor + 0x1422u, 1);
    check(read(ram).hub == HubActions{}, "a valid walking scene can have no actions");
    ram.store16(actor + 0x1452u, 1);
    check(!read(ram).hub, "an incomplete contact list keeps generic controls");
    ram.store32(actor + 0x17Cu, npc);
    check(read(ram).hub == HubActions{H::None, true}, "NPC without a text prompt");
    ram.store32(actor + 0x518u, target);
    constexpr H objects[] = {H::Training, H::Save, H::ItemBox, H::ItemBox, H::QuestBoard, H::Bookshelf,
        H::CompanionBoard, H::CompanionBoard, H::None, H::HotSpring, H::None, H::Change};
    for (unsigned i = 0; i < std::size(objects); ++i) {
        ram.store16(target + 2u, static_cast<std::uint16_t>(i + 3));
        if (objects[i] == H::None)
            check(!read(ram).hub, "unknown interactions keep generic buttons");
        else
            check(read(ram).hub == HubActions{objects[i], true}, "talk remains independent of object actions");
    }
    ram.store16(target + 2u, 16);
    check(read(ram).hub == HubActions{H::HotSpring, true}, "a nearby contact can be addressed before soaking");
    ram.store8(npc + 0x3A2u, 1);
    check(read(ram).hub == HubActions{H::HotSpring}, "an unavailable contact does not block soaking");
    ram.store32(actor + 0x17Cu, 0);
    ram.store16(actor + 0x1452u, 0);
    check(read(ram).hub == HubActions{H::HotSpring}, "standing alone in the water offers only soaking");
    ram.store8(actor + 0x18Cu, 14);
    ram.store8(actor + 0x18Du, 20);
    ram.store16(actor + 0x1452u, 1);
    check(read(ram).hub == HubActions{}, "sitting down suppresses generic buttons even while contacts change");
    ram.store8(actor + 0x18Du, 21);
    ram.store32(actor + 0x518u, 0);
    check(read(ram).hub == HubActions{H::Soaking}, "seated actions need no standing target");
    ram.store32(actor + 0x518u, target);
    ram.store32(actor + 0x17Cu, npc);
    ram.store8(npc + 0x3A2u, 0);
    check(read(ram).hub == HubActions{H::Soaking}, "seated actions override stale contacts and prompts");
    ram.store8(actor + 0x18Du, 22);
    check(read(ram).hub == HubActions{H::None, true}, "other action phases do not offer soaking or standing up");
    ram.store8(actor + 0x18Cu, 0);
    ram.store8(actor + 0x18Du, 21);
    check(read(ram).hub == HubActions{H::HotSpring, true}, "walking ignores a stale seated phase");
    ram.store8(actor + 0x18Du, 0);
    ram.store8(npc + 0x3A2u, 1);
    ram.store16(target + 2u, 1);
    for (auto index : {0u, 4u}) {
        const auto room = rooms + index * 20u;
        ram.store16(target + 0x16u, static_cast<std::uint16_t>(index));
        ram.store16(room, 1);
        ram.store8(room + 2u, 3);
        ram.store8(room + 3u, 255);
        ram.store16(character + 0x984u, 0);
        check(read(ram).hub == HubActions{H::HallOffline}, "no online invitation before unlock");
        ram.store16(character + 0x984u, 1);
        check(read(ram).hub == HubActions{H::Hall}, "home and village doors share both choices");
        ram.store32(state, 25u);
        check(read(ram) == Context{Scene::Hub, true}, "open interfaces ignore stale travel choices");
        ram.store32(state, 0);
    }
    ram.store16(target + 0x16u, 12);
    check(!read(ram).hub, "out-of-range travel row");
    ram.store16(target + 0x16u, 3);
    const auto door = rooms + 3u * 20u;
    ram.store16(door, 3);
    check(read(ram).hub == HubActions{}, "locked house");
    ram.store16(character + 0x984u, 0x80);
    ram.store8(door + 3u, 255);
    check(read(ram).hub == HubActions{H::Home}, "enter the house");
    ram.store16(door, 2);
    check(read(ram).hub == HubActions{}, "locked farm");
    ram.store16(character + 0x98Eu, 0x800);
    check(read(ram).hub == HubActions{H::Farm}, "visit the farm");
    ram.store16(door, 0);
    ram.store8(door + 3u, 0);
    check(read(ram).hub == HubActions{H::Door, false, true}, "home exit offers a destination");
    ram.store8(actor + 0x1469u, 1);
    check(read(ram).hub == HubActions{H::Door}, "destination can be suppressed");
    ram.store16(target + 2u, 2);
    check(!read(ram).hub, "missing session data");
    ram.store32(0x09FC8BE8u, 0x08810000u);
    check(read(ram).hub == HubActions{}, "village exit without a quest");
    ram.store8(state + 0x14Du, 1);
    check(read(ram).hub == HubActions{H::Departure}, "village exit with an accepted quest");
    ram.store8(0x08810000u + 0x014FA824u, 1);
    check(!read(ram).hub, "missing party data");
    ram.store32(0x08ABAE00u, 0x0900A000u);
    for (std::uint8_t phase = 2; phase <= 6; ++phase) {
        ram.store8(0x0900A000u + 0x1BCDu, phase);
        check(read(ram).hub == HubActions{phase >= 3 && phase <= 5 ? H::Departure : H::None},
            "party phase determines online departure");
    }
    ram.store32(actor + 0x518u, 0x0BFFFFFCu);
    check(!read(ram).hub, "truncated object descriptor");
    ram.store32(actor + 0x17Cu, 1);
    check(!read(ram).hub, "unaligned NPC");
    ram.store8(actor + 0x18Cu, 2);
    check(!read(ram).hub, "unrecognized actor state");
    ram.store8(character + 0x26u, 6);
    check(!read(ram).hub, "invalid actor slot");
    ram.store32(0x08AB3640u, 0);
}
}
int main() {
    BufferRam ram(0x08800000u, 0x03800000u);
    check(read(ram) == Context{}, "empty/title state uses interface controls");
    task(ram, "lobby_task.ovl");
    check(read(ram) == Context{Scene::Hub, true}, "missing lobby state is not free movement");
    ram.store32(0x0A25DD28u, 0x0A25DD2Cu);
    check(read(ram) == Context{Scene::Hub, false}, "lobby walking");
    walking_actions(ram);
    for (auto state : {12u, 25u, 2u, 11u, 30u}) {
        ram.store32(0x0A25DD2Cu, state);
        check(read(ram).interface_open, "lobby menu, NPC, chest, Smithy and departure");
    }
    ram.store32(0x0A25DD2Cu, 0);
    check(!read(ram).interface_open, "lobby menu closes");
    task(ram, "game_task.ovl");
    check(read(ram) == Context{Scene::Quest, true}, "missing quest menu manager is safe");
    constexpr auto manager = 0x09FF53B4u;
    ram.store32(0x09FF53B0u, manager);
    check(read(ram) == Context{Scene::Quest, false}, "quest walking");
    constexpr auto result = 0x0A1BB000u;
    task(ram, "result.ovl", result);
    check(
        read(ram) == Context{Scene::Quest, true}, "quest rewards and post-abandon save prompts use interface controls");
    for (const auto bad_name : {"result.ovl.extra", "em003m0.ovl", ""}) {
        task(ram, bad_name, result);
        check(read(ram) == Context{Scene::Quest, false},
            "an unrelated or partial result name does not block quest input");
    }
    task(ram, "result.ovl", result);
    ram.store32(result + 8u, 0u);
    check(!read(ram).interface_open, "a stale result load address is rejected");
    task(ram, "result.ovl", result);
    ram.store32(result, 0u);
    check(!read(ram).interface_open, "an invalid result header is not an interface");
    task(ram, "result.ovl", result);
    task(ram, "lobby_task.ovl");
    check(read(ram) == Context{Scene::Hub, false}, "result memory cannot override village walking");
    task(ram, "game_task.ovl");
    task(ram, "", result);
    check(read(ram) == Context{Scene::Quest, false}, "the next quest releases the result interface");
    for (auto offset : {4u, 0x18u, 0xB95u}) {
        ram.store8(manager + offset, 1);
        check(read(ram).interface_open, "each active interface state takes priority");
        ram.store8(manager + offset, 0);
        check(!read(ram).interface_open, "closing each interface restores quest controls");
    }
    for (auto bad : {1u, manager + 1u, 0xFFFFFFFCu, 0x0BFFFFFCu}) {
        ram.store32(0x09FF53B0u, bad);
        check(read(ram).interface_open, "unmapped, unaligned and wrapping pointers are rejected");
    }
    ram.store32(0x09FF53B0u, manager);
    check(refresh(ram), "refresh records changed scene");
    check(current() == Context{Scene::Quest, false}, "current snapshot");
    check(!refresh(ram), "unchanged frame");
    task(ram, "title_task.ovl");
    check(refresh(ram) && current() == Context{}, "title clears previous quest");
    task(ram, "game_task.ovl.extra");
    check(read(ram) == Context{}, "name must match exactly");
    task(ram, "game_task.ovl");
    ram.store32(0x0A05E608u, 0);
    check(read(ram) == Context{}, "wrong load address rejected");
    ram.store32(0x0A05E608u, 0x0A05E600u);
    ram.store32(0x0A05E600u, 0);
    check(read(ram) == Context{}, "wrong overlay magic rejected");
    BufferRam partial(0x08800000u, result - 0x08800000u + 63u);
    task(partial, "game_task.ovl");
    partial.store32(0x09FF53B0u, manager);
    task(partial, "result.ovl", result);
    check(partial.contains(result, 63u) && !partial.contains(result, 64u),
        "fixture retains the incomplete result header");
    check(read(partial) == Context{Scene::Quest, false}, "truncated result header is not inspected past mapped RAM");
    BufferRam tiny(0x08800000u, 32);
    check(read(tiny) == Context{}, "unmapped overlay header");
    return failures ? 1 : 0;
}
