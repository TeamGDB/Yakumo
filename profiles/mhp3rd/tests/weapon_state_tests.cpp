// Synthetic loaded-character records only; no game files or player saves.
#include "game/weapon_state.hpp"
#include "game/equipment_models.hpp"
#include "game/game_data.hpp"
#include "game/guest_ram.hpp"

#include <array>
#include <bit>
#include <limits>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {
using namespace mhp3rd::game;
namespace weapon = mhp3rd::game::weapon;
int failures{};
constexpr auto kRecord = kCharacter + kCharacterWeapon;
constexpr auto kSize = kCharacterWeapon + kEquipmentRecord;

void check(bool condition, const char *message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void equip(Ram &ram, std::uint8_t kind, std::uint16_t id) {
    ram.store16(kCharacter, 0xFF34u); // Synthetic fullwidth T.
    ram.store8(kRecord, 1u);
    ram.store8(kRecord + 1u, kind);
    ram.store16(kRecord + 2u, id);
}

void test_types() {
    BufferRam ram(kCharacter, kSize);
    using enum weapon::Type;
    const std::array<std::pair<std::uint8_t, weapon::Type>, 12> types{{
        {5, GreatSword},
        {12, LongSword},
        {6, SwordAndShield},
        {16, DualBlades},
        {7, Hammer},
        {17, HuntingHorn},
        {8, Lance},
        {14, Gunlance},
        {13, SwitchAxe},
        {11, LightBowgun},
        {9, HeavyBowgun},
        {15, Bow},
    }};
    for (const auto &[kind, type] : types) {
        equip(ram, kind, 123u);
        check(weapon::read(ram) == weapon::Equipped{type, 123u}, "each equipped class has the correct storage kind");
    }
    for (unsigned kind = 0; kind < 256u; ++kind) {
        bool known = false;
        for (const auto &entry : types) known |= entry.first == kind;
        if (known) continue;
        equip(ram, static_cast<std::uint8_t>(kind), 123u);
        check(!weapon::read(ram), "armor, unused and unknown kinds have no weapon identity");
    }
    equip(ram, 5u, 65535u);
    check(weapon::read(ram) == weapon::Equipped{GreatSword, 65535u},
        "identity preserves the full record ID without indexing a name/model table");
    equip(ram, 5u, 0u);
    check(!weapon::read(ram), "no-equipment ID is unavailable even in a marked-used record");
    equip(ram, 5u, 1u);
    ram.store8(kRecord, 0u);
    check(!weapon::read(ram), "an unused record does not expose stale weapon fields");
}

void test_ranges_and_character() {
    BufferRam empty(0u, 0u);
    check(!character_loaded(empty) && !weapon::read(empty), "unmapped character is unavailable");
    BufferRam short_name(kCharacter, kHunterNameUnits * 2u - 1u);
    short_name.store16(kCharacter, 0xFF34u);
    check(!character_loaded(short_name) && !weapon::read(short_name), "truncated name range stays unavailable");
    BufferRam short_record(kCharacter, kSize - 1u);
    equip(short_record, 5u, 1u);
    check(character_loaded(short_record) && !weapon::read(short_record), "truncated equipped record is rejected");
    BufferRam ram(kCharacter, kSize);
    equip(ram, 5u, 1u);
    check(weapon::read(ram).has_value(), "an exactly mapped record is accepted");
    ram.store16(kCharacter, 0u);
    ram.store16(kCharacter + 2u, 0xFF34u);
    check(!character_loaded(ram) && !weapon::read(ram), "empty name invalidates leftover equipment bytes");
    ram.store16(kCharacter, 0x4E00u);
    check(
        character_loaded(ram) && weapon::read(ram).has_value(), "non-ASCII hunter names also mark a loaded character");
}

void test_polling() {
    BufferRam ram(kCharacter, kSize);
    check(!weapon::current(), "snapshot is empty before any poll");
    check(!weapon::refresh(ram) && !weapon::current(), "empty polls do not invent a default weapon");
    equip(ram, 5u, 1u);
    check(weapon::refresh(ram), "loading equipment changes availability");
    const weapon::Equipped first{weapon::Type::GreatSword, 1u};
    check(weapon::current() == first, "consumers receive actual equipped type and ID");
    check(!weapon::refresh(ram), "unchanged equipment does not signal a change");
    const auto retained = weapon::current();
    equip(ram, 5u, 2u);
    check(weapon::current() == first, "memory changes become visible only at the next poll");
    check(weapon::refresh(ram) && weapon::current() == weapon::Equipped{weapon::Type::GreatSword, 2u},
        "a different weapon in the same class changes identity");
    check(retained == first, "consumer snapshots are values, not mutable aliases");
    equip(ram, 12u, 2u);
    check(weapon::refresh(ram) && weapon::current() == weapon::Equipped{weapon::Type::LongSword, 2u},
        "class changes are detected even if the numeric ID stays the same");
    // Decoration/upgrade data, hunter appearance and worn armor are not a
    // replacement for the actual weapon identity.
    ram.store32(kRecord + 4u, 0x12345678u);
    ram.store32(kRecord + 8u, 0xABCDEF12u);
    ram.store8(kCharacter + kCharacterSex, 1u);
    check(!weapon::refresh(ram), "unrelated appearance and decoration fields do not change identity");
    ram.store8(kRecord + 1u, 10u);
    check(weapon::refresh(ram) && !weapon::current(), "invalid equipment clears the previous identity");
    check(!weapon::refresh(ram), "repeated unavailable polls stay unchanged");
    equip(ram, 15u, 3u);
    check(weapon::refresh(ram), "valid equipment is reacquired after unavailable state");
    ram.store16(kCharacter, 0u);
    check(weapon::refresh(ram) && !weapon::current(), "character unload clears cached weapon");
    equip(ram, 9u, 4u);
    check(weapon::refresh(ram), "another loaded character supplies a new identity");
    BufferRam other(kCharacter, kSize);
    check(weapon::refresh(other) && !weapon::current(), "a fresh empty memory instance cannot inherit a cached weapon");
}

void test_read_only() {
    BufferRam ram(kCharacter, kSize);
    equip(ram, 14u, 19u);
    std::vector<std::uint8_t> before;
    for (std::uint32_t i = 0; i < kSize; ++i) before.push_back(ram.load8(kCharacter + i));
    for (unsigned i = 0; i < 1000u; ++i) {
        check(weapon::read(ram) == weapon::Equipped{weapon::Type::Gunlance, 19u}, "stable read across repeated polls");
        weapon::refresh(ram);
    }
    for (std::uint32_t i = 0; i < kSize; ++i)
        check(before[i] == ram.load8(kCharacter + i), "reading and polling never alter guest memory");
    BufferRam empty(kCharacter, kSize);
    weapon::refresh(empty);
}
void test_posture() {
    using P = weapon::Posture;
    BufferRam ram(0x08800000u, 0x03800000u);
    constexpr auto table = 0x09000000u, actor = 0x09100000u, other = 0x09200000u, vt = 0x09300000u;
    equip(ram, 12u, 1u);
    ram.store32(0x0A05E600u, 0x336F574Du);
    ram.store32(0x0A05E608u, 0x0A05E600u);
    const char name[] = "game_task.ovl";
    for (unsigned i = 0; i < sizeof(name); ++i) ram.store8(0x0A05E620u + i, name[i]);
    ram.store32(0x088B6B68u, 0x8C420008u);
    ram.store32(0x088E49C8u, 0x30420008u);
    ram.store32(0x09FBE794u, table);
    ram.store32(table + 8u, actor);
    ram.store32(actor, vt);
    ram.store32(vt + 0xA8u, 0x088A58DCu);
    ram.store32(actor + 0x27Cu, 1u);
    // The local quest actor has its own weapon even if the character slot
    // cannot be read. Its first byte is not the equipment box's used flag.
    ram.store32(0x088A6DD0u, 0xAE020488u);
    ram.store32(0x088A6DE0u, 0xA2020062u);
    ram.store32(0x09FF53B0u, 0x09500000u);
    ram.store16(kCharacter, 0u);
    ram.store16(actor + 0x48Au, 7u);
    for (unsigned kind = 5; kind <= 17; ++kind) {
        ram.store8(actor + 0x489u, static_cast<std::uint8_t>(kind));
        ram.store8(actor + 0x62u, static_cast<std::uint8_t>(kind - 5u));
        weapon::refresh(ram);
        if (kind == 10u) {
            check(!weapon::current(), "unused weapon class is rejected on the actor too");
        } else {
            check(weapon::current() == weapon::Equipped{static_cast<weapon::Type>(kind), 7u} &&
                    weapon::current_posture() == P::Sheathed,
                "a verified local actor supplies the weapon and posture without character data");
        }
    }
    ram.store8(actor + 0x62u, 7u);
    check(!weapon::read(ram), "mismatched animation and weapon classes are not a valid fallback");
    ram.store8(actor + 0x489u, 12u);
    ram.store16(actor + 0x48Au, 0u);
    check(!weapon::read(ram), "empty actor weapon cannot enable gestures");
    ram.store16(actor + 0x48Au, 7u);
    ram.store16(actor + 0x60u, 1u);
    check(!weapon::read(ram), "a remote hunter never supplies the fallback weapon");
    ram.store16(actor + 0x60u, 0u);
    ram.store32(0x088A6DE0u, 0u);
    check(!weapon::read(ram), "unexpected actor initialization code prevents fallback");
    ram.store32(0x088A6DE0u, 0xA2020062u);
    ram.store8(0x09500004u, 1u);
    check(!weapon::read(ram), "an open quest interface does not adopt a stale actor");
    ram.store8(0x09500004u, 0u);
    ram.store32(0x0A05E600u, 0u);
    weapon::refresh(ram);
    check(!weapon::current() && weapon::current_posture() == P::Unknown, "leaving the quest drops the fallback");
    ram.store32(0x0A05E600u, 0x336F574Du);
    equip(ram, 5u, 3u);
    check(weapon::read(ram) == weapon::Equipped{weapon::Type::GreatSword, 3u},
        "the regular equipped record takes precedence");
    equip(ram, 12u, 1u);
    check(weapon::read_posture(ram) == P::Sheathed, "local quest hunter starts sheathed");
    ram.store32(actor + 0x27Cu, 9u);
    check(weapon::read_posture(ram) == P::Drawn, "draw flag is read independently of animation counters");
    ram.store32(actor + 0x27Cu, 0xFFFFFFF7u);
    check(weapon::read_posture(ram) == P::Sheathed, "unrelated actor flags do not imply drawn weapon");
    weapon::refresh(ram);
    check(weapon::current_posture() == P::Sheathed, "posture is published at a flip");
    ram.store16(actor + 0x60u, 1u);
    check(weapon::read_posture(ram) == P::Unknown, "remote hunter is not the local posture");
    ram.store16(actor + 0x60u, 0u);
    ram.store32(table + 12u, other);
    ram.store32(other, vt);
    check(weapon::read_posture(ram) == P::Unknown, "ambiguous local actors fail closed");
    ram.store16(other + 0x60u, 1u);
    check(weapon::read_posture(ram) == P::Sheathed, "other players do not hide the local actor");
    ram.store32(table + 8u, 0u);
    ram.store32(table + 28u, actor);
    check(weapon::read_posture(ram) == P::Sheathed, "local hunter may occupy the last actor slot");
    ram.store32(vt + 0xA8u, 0u);
    check(weapon::read_posture(ram) == P::Unknown, "preview or stale vtable is rejected");
    ram.store32(vt + 0xA8u, 0x088A58DCu);
    for (auto bad : {0u, 0xFFFFFFFFu, actor + 1u, 0x0BFFFFFCu}) {
        ram.store32(table + 28u, bad);
        check(weapon::read_posture(ram) == P::Unknown, "invalid actor cannot be dereferenced");
        ram.store32(table + 28u, actor);
        ram.store32(actor, bad);
        check(weapon::read_posture(ram) == P::Unknown, "invalid vtable cannot wrap into memory");
        ram.store32(actor, vt);
        ram.store32(0x09FBE794u, bad);
        check(weapon::read_posture(ram) == P::Unknown, "invalid actor table is rejected");
        ram.store32(0x09FBE794u, table);
    }
    ram.store32(0x088E49C8u, 0u);
    check(weapon::read_posture(ram) == P::Unknown, "unexpected executable has no posture");
    ram.store32(0x088E49C8u, 0x30420008u);
    ram.store32(0x0A05E600u, 0u);
    weapon::refresh(ram);
    check(weapon::current_posture() == P::Unknown, "scene unload clears old posture despite retained actor memory");
    BufferRam empty(0u, 0u);
    check(weapon::read_posture(empty) == P::Unknown, "unmapped memory has unknown posture");
    weapon::refresh(empty);
}

void test_scope() {
    BufferRam ram(0x08800000u, 0x03800000u);
    constexpr auto table = 0x09000000u, actor = 0x0C000000u - 0x1458u, vt = 0x09300000u;
    ram.store32(0x0A05E600u, 0x336F574Du);
    ram.store32(0x0A05E608u, 0x0A05E600u);
    const char name[] = "game_task.ovl";
    for (unsigned i = 0; i < sizeof(name); ++i) ram.store8(0x0A05E620u + i, name[i]);
    ram.store32(0x088B6B68u, 0x8C420008u);
    ram.store32(0x088E49C8u, 0x30420008u);
    ram.store32(0x09FBE794u, table);
    ram.store32(vt + 0xA8u, 0x088A58DCu);
    const auto arm = [&](std::uint32_t at, std::uint8_t kind) {
        equip(ram, kind, 1u);
        ram.store32(table + 8u, at);
        ram.store32(at, vt);
        ram.store16(at + 0x60u, 0u);
        ram.store8(at + 0x62u, static_cast<std::uint8_t>(kind - 5u));
        ram.store32(at + 0x27Cu, 8u);
        ram.store32(at + 0xBB0u, 0x1001u);
    };
    for (auto type : {weapon::Type::LightBowgun, weapon::Type::HeavyBowgun}) {
        arm(actor, static_cast<std::uint8_t>(type));
        weapon::refresh(ram);
        check(weapon::scope_active(), "a drawn bowgun can scope with exactly the camera's hunter extent");
        ram.store32(actor + 0xBB0u, 0xFFFFEFFFu);
        check(weapon::scope_active(), "scope is a flip snapshot");
        check(!weapon::refresh(ram) && !weapon::scope_active(), "leaving scope does not change weapon identity");
        ram.store32(actor + 0xBB0u, 0x1000u);
        ram.store32(actor + 0x27Cu, 0u);
        weapon::refresh(ram);
        check(!weapon::scope_active(), "a sheathed bowgun ignores stale scope flags");
    }
    arm(actor, 15u);
    weapon::refresh(ram);
    check(!weapon::scope_active(), "Bow aim cannot activate a bowgun scope");
    equip(ram, 9u, 1u);
    weapon::refresh(ram);
    check(!weapon::scope_active(), "the local actor must agree with the equipped bowgun class");
    arm(actor, 9u);
    weapon::refresh(ram);
    check(weapon::scope_active(), "the scope can reopen after a weapon change");
    ram.store16(actor + 0x60u, 1u);
    weapon::refresh(ram);
    check(!weapon::scope_active(), "losing the local hunter clears scope even with a scoped remote actor");
    arm(actor + 4u, 9u);
    weapon::refresh(ram);
    check(!weapon::scope_active(), "a truncated hunter cannot activate scope");
}

void prepare_actions(BufferRam &ram, unsigned actor, unsigned vt, unsigned table) {
    constexpr auto manager = 0x09000000u;
    equip(ram, 12u, 1u);
    ram.store32(0x0A05E600u, 0x336F574Du);
    ram.store32(0x0A05E608u, 0x0A05E600u);
    const char name[] = "game_task.ovl";
    for (unsigned i = 0; i < sizeof(name); ++i) ram.store8(0x0A05E620u + i, name[i]);
    ram.store32(0x088B6B68u, 0x8C420008u);
    ram.store32(0x088E49C8u, 0x30420008u);
    ram.store32(0x09FBE794u, manager);
    ram.store32(0x09FF53B0u, 0x09500000u);
    ram.store32(manager + 8u, actor);
    ram.store32(actor, vt);
    ram.store32(vt + 0xA8u, 0x088A58DCu);
    ram.store32(vt + 0x44u, 0x088A687Cu);
    ram.store32(actor + 0x27Cu, 9u);
    ram.store8(actor + 0x62u, 7u);
    ram.store32(0x0A10A3CCu, 0x8C8214A8u);
    ram.store32(0x0A10790Cu, 0x8C620304u);
    ram.store32(0x088A687Cu, 0x24820F80u);
    ram.store32(actor + 0xF8Cu, std::bit_cast<std::uint32_t>(2.f));
    ram.store32(actor + 0xF94u, std::bit_cast<std::uint32_t>(100.f));
    ram.store32(actor + 0x14A8u, table);
}

void test_actions() {
    BufferRam ram(0x08800000u, 0x03800000u);
    constexpr auto actor = 0x09100000u, vt = 0x09300000u, table = 0x09400000u;
    prepare_actions(ram, actor, vt, table);
    const auto real = [&](unsigned offset, float value) {
        ram.store32(actor + offset, std::bit_cast<std::uint32_t>(value));
    };
    const auto row = [&](unsigned index, unsigned request, int first = 0, int last = 0, int buffer = 0) {
        const auto address = table + index * 22u;
        ram.store16(address, 4u);
        ram.store16(address + 2u, 0x71u); // Arbitrary synthetic destination, not a copied game table.
        ram.store16(address + 6u, 25u);
        ram.store16(address + 8u, static_cast<std::uint16_t>(request));
        ram.store16(address + 16u, static_cast<std::uint16_t>(first));
        ram.store16(address + 18u, static_cast<std::uint16_t>(last));
        ram.store16(address + 20u, static_cast<std::uint16_t>(buffer));
        ram.store16(address + 22u, 0xFFu);
    };
    using A = weapon::LongSwordActions;
    row(0, 0);
    ram.store8(actor + 0x220u, 8u);
    check(weapon::read_actions(ram) == A{}, "evade/draw transitions suppress stale idle-table arrows");
    ram.store8(actor + 0x220u, 0x42u);
    check(!weapon::read_actions(ram), "unobserved actor action class is unknown");
    ram.store8(actor + 0x220u, 9u);
    check(weapon::read_actions(ram)->strike, "observed attacking class can expose its transition table");
    ram.store8(actor + 0x220u, 0u);
    row(1, 2);
    row(2, 1);
    check(weapon::read_actions(ram) == A{true, true, true, false, false}, "idle routes omit side fades");
    ram.store32(actor + 0x220u, 0x1008u);
    check(weapon::read_actions(ram) == A{}, "the movement flag alone cannot reopen stale routes");
    ram.store8(actor + 0x18Cu, 1u);
    weapon::refresh(ram);
    check(weapon::current_actions() == A{true, true, true, false, false},
        "running with a drawn Long Sword preserves strike, thrust and backward fade");
    ram.store8(actor + 0x1475u, 1u);
    check(weapon::read_actions(ram) == A{}, "running still respects a suspended transition table");
    ram.store8(actor + 0x1475u, 0u);
    ram.store8(actor + 0x18Du, 1u);
    check(weapon::read_actions(ram) == A{}, "another movement subaction cannot reuse the idle routes");
    ram.store8(actor + 0x18Du, 0u);
    ram.store32(actor + 0x220u, 8u);
    check(weapon::read_actions(ram) == A{}, "the action pair alone cannot reopen stale routes");
    ram.store8(actor + 0x18Cu, 0u);
    ram.store32(actor + 0x220u, 0u);
    row(3, 17, 40, 70, 10);
    row(4, 18, 40, 70, 10);
    real(0xF84u, 27.f);
    check(
        weapon::read_actions(ram) == A{true, true, true, false, false}, "side routes stay closed before buffer window");
    real(0xF84u, 28.f);
    check(weapon::read_actions(ram) == A{true, true, true, true, true},
        "predicted pad frame reaches inclusive buffer start");
    real(0xF84u, 68.f);
    check(weapon::read_actions(ram)->left, "inclusive window end accepts one more pad sample");
    real(0xF84u, 69.f);
    check(!weapon::read_actions(ram)->left, "next pad sample past window end is unavailable");
    ram.store16(actor + 0xFD0u, 2u);
    check(weapon::read_actions(ram)->left, "stopped animation is tested at its current frame");
    ram.store16(actor + 0xFD0u, 0u);
    ram.store16(actor + 0x14ACu, 60u);
    ram.store16(actor + 0x14B0u, 90u);
    ram.store16(actor + 0x14AEu, 4u);
    real(0xF84u, 53.f);
    check(!weapon::read_actions(ram)->left, "actor timing overrides replace table timing");
    real(0xF84u, 54.f);
    check(weapon::read_actions(ram)->left, "actor buffer override applies at the exact boundary");
    for (auto offset : {0x14ACu, 0x14B0u, 0x14AEu}) ram.store16(actor + offset, 0u);
    row(3, 17, -20, -2, 0);
    row(4, 18, -20, -2, 0);
    real(0xF84u, 78.f);
    check(weapon::read_actions(ram)->left, "negative timing is relative to animation duration");
    real(0xF84u, 97.f);
    check(!weapon::read_actions(ram)->left, "relative animation end closes the window");
    row(0, 3);
    row(1, 5);
    row(2, 4);
    row(3, 17);
    row(4, 18);
    check(
        weapon::read_actions(ram) == A{true, true, true, true, true}, "combo variants map to the same logical choices");
    row(0, 14);
    ram.store16(table + 22u, 0xFFu);
    check(weapon::read_actions(ram) == A{false, true, false, false, false},
        "side-fade recovery can offer only a Circle follow-up");
    for (auto unrelated : {7u, 12u, 16u, 31u, 32u, 65535u}) {
        row(0, unrelated);
        check(weapon::read_actions(ram) == A{}, "shared/utility/invalid requests do not advertise attacks");
    }
    row(0, 0);
    ram.store16(table + 6u, 29u);
    check(weapon::read_actions(ram) == A{}, "conditional Spirit routes do not replace primary attack availability");
    row(0, 0);
    ram.store16(table + 10u, 1u);
    check(!weapon::read_actions(ram), "unverified extra route condition uses unknown fallback");
    ram.store16(table + 10u, 0u);
    row(0, 0, 999);
    check(!weapon::read_actions(ram), "unsupported timing sentinel is unknown rather than blocked");
    row(0, 0, 20, 10);
    check(!weapon::read_actions(ram), "inverted window is rejected");
    row(0, 0);
    for (float bad : {-1.f, 101.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        real(0xF84u, bad);
        check(!weapon::read_actions(ram), "invalid animation progress is rejected");
    }
    real(0xF84u, 0.f);
    real(0xF8Cu, -1.f);
    check(!weapon::read_actions(ram), "backwards animation speed is unknown");
    real(0xF8Cu, 2.f);
    real(0xF94u, 0.f);
    check(!weapon::read_actions(ram), "missing animation duration is unknown");
    real(0xF94u, 100.f);
    for (auto bad : {table + 1u, 0x0BFFFFFEu, 0xFFFFFFFEu}) {
        ram.store32(actor + 0x14A8u, bad);
        check(!weapon::read_actions(ram), "malformed/truncated transition pointer is unknown");
    }
    ram.store32(actor + 0x14A8u, 0u);
    check(weapon::read_actions(ram) == A{}, "valid actor with no transition table is busy");
    ram.store32(actor + 0x14A8u, table);
    ram.store8(actor + 0x1475u, 1u);
    check(weapon::read_actions(ram) == A{}, "suspended table has no usable main action");
    ram.store8(actor + 0x1475u, 0u);
    for (unsigned i = 0; i < 48; ++i) row(i, 0);
    check(!weapon::read_actions(ram), "unterminated table cannot partially disable controls");
    row(0, 0);
    weapon::refresh(ram);
    check(weapon::current_actions() == A{true, false, false, false, false},
        "availability snapshot is published each flip");
    ram.store32(actor + 0x27Cu, 1u);
    weapon::refresh(ram);
    check(!weapon::current_actions(), "sheathing clears previous combo availability");
    ram.store32(actor + 0x27Cu, 9u);
    ram.store8(actor + 0x62u, 0u);
    check(!weapon::read_actions(ram), "actor class must agree with equipped Long Sword");
    ram.store8(actor + 0x62u, 7u);
    ram.store32(vt + 0x44u, 0u);
    check(!weapon::read_actions(ram), "unknown animation accessor cannot be interpreted as the traced layout");
    ram.store32(vt + 0x44u, 0x088A687Cu);
    ram.store32(0x0A10790Cu, 0u);
    check(!weapon::read_actions(ram), "unmatched game code cannot supply availability");
    ram.store32(0x0A10790Cu, 0x8C620304u);
    equip(ram, 5u, 1u);
    check(!weapon::read_actions(ram), "unsupported weapon keeps its ordinary gesture behavior");
    ram.store32(0x09FF53B0u, 0u);
    check(!weapon::read_actions(ram), "unavailable menu state cannot certify gameplay input");
    BufferRam empty(0u, 0u);
    weapon::refresh(empty);
    check(!weapon::current_actions(), "unload removes the cached action snapshot");
}

void test_horn_notes() {
    using enum weapon::HornNote;
    using Notes = weapon::HornNotes;
    BufferRam ram(0x08800000u, 0x03800000u);
    constexpr auto actor = 0x09100000u, at = 0x089E8398u;
    prepare_actions(ram, actor, 0x09300000u, 0x09400000u);
    equip(ram, 17u, 5u);
    ram.store8(actor + 0x62u, 12u);
    ram.store8(actor + 0x489u, 17u);
    ram.store16(actor + 0x48Au, 5u);
    const auto read_set = [&](unsigned set, unsigned first, unsigned second, unsigned third) {
        ram.store8(actor + 0x5BBu, static_cast<std::uint8_t>(set));
        ram.store8(at + set * 3u, static_cast<std::uint8_t>(first));
        ram.store8(at + set * 3u + 1u, static_cast<std::uint8_t>(second));
        ram.store8(at + set * 3u + 2u, static_cast<std::uint8_t>(third));
        weapon::refresh(ram);
        return weapon::current_horn_notes();
    };
    check(read_set(0, 1, 4, 3) == Notes{White, Blue, Red}, "zero is a valid horn set");
    check(read_set(49, 2, 8, 7) == Notes{Purple, Orange, Cyan}, "the last note set retains native slot order");
    check(read_set(5, 2, 6, 5) == Notes{Purple, Yellow, Green}, "changing a set updates the cached notes");
    check(!read_set(50, 1, 3, 5) && !read_set(255, 1, 3, 5), "unmapped horn sets do not read adjacent tables");
    check(!read_set(4, 0, 3, 7) && !read_set(4, 3, 4, 7) && !read_set(4, 1, 2, 5) && !read_set(4, 1, 9, 5) &&
            !read_set(4, 2, 7, 0) && !read_set(4, 2, 7, 9) && !read_set(4, 1, 3, 3),
        "invalid or repeated note IDs clear the palette");
    ram.store16(actor + 0x48Au, 6u);
    check(!read_set(0, 1, 4, 3), "an old actor record cannot supply the new horn's colors");
    ram.store16(actor + 0x48Au, 5u);
    ram.store8(actor + 0x62u, 7u);
    check(!read_set(0, 1, 4, 3), "an unrelated actor class cannot supply notes");
    ram.store8(actor + 0x62u, 12u);
    ram.store32(actor + 0x27Cu, 1u);
    check(!read_set(0, 1, 4, 3), "sheathing clears the horn palette");
    ram.store32(actor + 0x27Cu, 9u);
    check(read_set(0, 1, 3, 4) == Notes{White, Red, Blue}, "swapping note order is reflected on the next flip");
    equip(ram, 5u, 5u);
    weapon::refresh(ram);
    check(!weapon::current_horn_notes(), "other weapons never inherit a horn palette");
}

void test_combo_window() {
    using enum weapon::Type;
    using Window = weapon::ComboWindow;
    BufferRam ram(0x08800000u, 0x03800000u);
    constexpr auto actor = 0x09100000u, vt = 0x09300000u, table = 0x09400000u;
    prepare_actions(ram, actor, vt, table);
    const auto arm = [&](weapon::Type type) {
        const auto kind = static_cast<std::uint8_t>(type);
        equip(ram, kind, 1u);
        ram.store8(actor + 0x62u, static_cast<std::uint8_t>(kind - 5u));
    };
    const auto row = [&](unsigned index, unsigned request, unsigned selector = 25u, unsigned condition = 0u) {
        const auto at = table + 22u * index;
        ram.store16(at, 4u);
        ram.store16(at + 6u, static_cast<std::uint16_t>(selector));
        ram.store16(at + 8u, static_cast<std::uint16_t>(request));
        ram.store16(at + 12u, (selector & 0x3FFFu) == 26u ? 0x400u : 0u);
        ram.store16(at + 14u, static_cast<std::uint16_t>(condition));
        ram.store16(at + 22u, 0xFFu);
    };
    const auto poll = [&] {
        weapon::refresh(ram);
        return weapon::current_combo_window();
    };
    const auto bit = [](unsigned n) { return std::uint64_t{1} << n; };
    for (auto type : {GreatSword, SwordAndShield, Hammer, Lance, HeavyBowgun, LightBowgun, SwitchAxe, Gunlance,
             DualBlades, HuntingHorn}) {
        arm(type);
        const auto idle = type == LightBowgun || type == HeavyBowgun ? 6u : type == HuntingHorn ? 1u : 0u;
        row(0, idle);
        check(poll() == Window{bit(idle), 0u}, "ready requests are specific to the equipped weapon");
        check(!weapon::current_actions(), "generic requests are separate from Long Sword");
    }
    arm(HuntingHorn);
    row(0, 0, 29u);
    check(poll() == Window{0u, bit(0)}, "Hunting Horn can start its first note with directional input");
    row(1, 1);
    check(poll() == Window{bit(1), bit(0)}, "the stationary note remains open alongside the moving note");
    for (auto type : {LongSword, Bow}) {
        arm(type);
        check(!poll(), "the two established layouts bypass generic combo gating");
    }
    arm(GreatSword);
    row(0, 0);
    row(1, 8, 26);
    row(2, 9, 29);
    row(3, 8);
    ram.store32(actor + 0x220u, 0x1008u);
    check(!poll(), "movement flag alone cannot validate a stale table");
    ram.store8(actor + 0x18Cu, 1u);
    const Window moving{bit(0) | bit(8), bit(9)};
    check(poll() == moving, "unconditional routes win over duplicate directional routes during movement");
    // Change only the first request. Rebuilding row zero would insert
    // a terminator before the other three continuations.
    ram.store16(table + 8u, 1u);
    check(weapon::current_combo_window() == moving, "input reads the cached flip without rereading the table");
    check(!poll(), "a previous continuation list cannot suppress ordinary movement input");
    ram.store32(actor + 0x220u, 9u);
    check(poll() == Window{bit(1) | bit(8), bit(9)}, "attacking can expose continuation-only commands");
    row(0, 8, 26);
    ram.store16(table + 16u, 8u);
    ram.store16(table + 18u, 12u);
    ram.store16(table + 20u, 5u);
    check(poll() == Window{}, "a validated attack has no continuation before its input buffer");
    ram.store32(actor + 0xF84u, std::bit_cast<std::uint32_t>(1.f));
    check(poll() == Window{0u, bit(8)}, "next pad sample at the inclusive start still requires direction");
    ram.store32(actor + 0xF84u, std::bit_cast<std::uint32_t>(10.f));
    check(poll() == Window{0u, bit(8)}, "last pad sample is inclusive");
    ram.store32(actor + 0xF84u, std::bit_cast<std::uint32_t>(11.f));
    check(poll() == Window{}, "the continuation closes on the next sample");
    ram.store16(table + 16u, 999u);
    check(!poll(), "unknown timing cannot close a valid gesture");
    for (auto offset : {16u, 18u, 20u}) ram.store16(table + offset, 0u);

    arm(DualBlades);
    row(0, 7, 0x8019, 62);
    row(1, 0, 0x8019, 63);
    check(poll() == Window{}, "neither Dual Blades mode is active");
    ram.store32(actor + 0x27Cu, 0x18u);
    check(poll() == Window{bit(7), 0u}, "Demon mode opens only its request");
    ram.store32(actor + 0x27Cu, 0x208u);
    check(poll() == Window{bit(0), 0u}, "Archdemon mode opens the other request");
    arm(SwitchAxe);
    row(0, 32, 0x8019, 45);
    row(1, 0, 0x8019, 53);
    check(poll() == Window{bit(0), 0u}, "empty Switch Gauge excludes the powered route");
    ram.store16(actor + 0x153Cu, 41u);
    check(poll() == Window{bit(0) | bit(32), 0u}, "request 32 survives the low-gauge overlap");
    ram.store16(actor + 0x153Cu, 42u);
    check(poll() == Window{bit(32), 0u}, "the low-gauge route closes at the threshold");
    arm(HuntingHorn);
    row(0, 8, 0x801A, 64);
    check(poll() == Window{0u, bit(8)}, "a recital still needs its note check");
    arm(Gunlance);
    row(0, 2, 0x8019, 58);
    check(poll() == Window{0u, bit(2)}, "shell checks remain conditional");
    check(!weapon::gunlance_guard_ready(), "a shell is not a guard reload");
    row(0, 12, 0x8019, 16);
    ram.store16(table + 2u, 22u);
    ram.store16(table + 16u, 10u);
    check(poll() == Window{0u, bit(12)} && !weapon::gunlance_guard_ready(),
        "request 12 on a timed follow-up is not a guard stance");
    ram.store16(table + 2u, 21u);
    row(1, 7);
    row(2, 17);
    poll();
    check(!weapon::gunlance_guard_ready(), "a timed request cannot identify either guard table");
    ram.store16(table + 16u, 0u);
    row(1, 7);
    poll();
    check(!weapon::gunlance_guard_ready(), "a partial set of guard routes is inconclusive");
    row(2, 17);
    poll();
    check(weapon::gunlance_guard_ready(), "the full reload and both guard attacks identify Gunlance guard");
    ram.store16(table + 2u, 22u);
    check(weapon::gunlance_guard_ready(), "the guard signal is cached between flips");
    poll();
    check(!weapon::gunlance_guard_ready(), "a different action with the same button cannot trigger full reload");
    ram.store16(table + 2u, 21u);
    ram.store32(actor + 0x220u, 8u);
    check(!poll() && weapon::gunlance_guard_ready(), "guard does not require an attack or an idle combo window");
    ram.store8(actor + 0x1475u, 1u);
    poll();
    check(!weapon::gunlance_guard_ready(), "a suspended guard table cannot trigger reload");
    ram.store8(actor + 0x1475u, 0u);
    row(3, 17, 27);
    poll();
    check(!weapon::gunlance_guard_ready(), "unknown rows invalidate the whole guard snapshot");
    row(2, 17);
    poll();
    check(weapon::gunlance_guard_ready(), "valid guard state recovers after unavailable data");
    BufferRam empty(0u, 0u);
    weapon::refresh(empty);
    check(!weapon::gunlance_guard_ready(), "unloading clears the guard snapshot");
    poll();
    check(weapon::gunlance_guard_ready(), "reloading restores the guard snapshot");
    ram.store32(actor + 0x220u, 9u);
    arm(HeavyBowgun);
    row(0, 4, 0x8019, 14);
    ram.store16(table, 0x84u);
    check(poll() == Window{0u, bit(4)}, "an alternate ammunition route remains conditional");
    check(!weapon::gunlance_guard_ready(), "weapon changes clear the guard snapshot");
    arm(Lance);
    check(!poll(), "a stale bowgun table cannot supply Lance continuations");
    row(0, 0);
    row(1, 2, 0x8019, 62);
    check(!poll(), "foreign conditions invalidate even a partially understood list");
    row(0, 0, 22);
    check(!poll(), "utility-only lists cannot close all attacks");
    row(0, 0, 27);
    check(!poll(), "unverified input predicates keep manual control available");
    row(0, 64);
    check(!poll(), "out-of-range requests never shift past the mask");
    for (unsigned i = 0; i < 48u; ++i) row(i, 0);
    check(!poll(), "a missing terminator cannot yield partial results");
    row(0, 0);
    ram.store32(actor + 0x14A8u, 0x0BFFFFFEu);
    check(!poll(), "a truncated record is unknown");
    ram.store32(actor + 0x14A8u, table);
    ram.store8(actor + 0x1475u, 1u);
    check(!poll(), "suspended tables cannot supply stale routes");
    ram.store8(actor + 0x1475u, 0u);
    ram.store8(actor + 0x489u, 8u);
    ram.store16(actor + 0x48Au, 2u);
    check(!poll(), "even same-class stale equipment IDs are rejected");
    ram.store16(actor + 0x48Au, 1u);
    check(poll() == Window{bit(0), 0u}, "matching equipment restores the current window");
    ram.store32(actor + 0x27Cu, 0u);
    check(!poll(), "sheathing clears the cached window");
    ram.store32(actor + 0x27Cu, 8u);
    ram.store32(actor + 0xF8Cu, std::bit_cast<std::uint32_t>(-1.f));
    check(!poll(), "unusable animations cannot suppress a gesture");
    ram.store32(actor + 0xF8Cu, 0u);
    ram.store32(0x09FF53B0u, 0u);
    check(!poll(), "unknown quest UI state disables timing hints");
    ram.store32(0x09FF53B0u, 0x09500000u);
    ram.store8(actor + 0x62u, 0u);
    check(!poll(), "actor class must follow equipment changes");
    ram.store8(actor + 0x62u, 3u);
    ram.store32(0x0A10790Cu, 0u);
    check(!poll(), "an unknown dispatcher signature cannot certify a route");
    ram.store32(0x0A10790Cu, 0x8C620304u);
    check(poll().has_value(), "valid quest state restores timing hints");
    ram.store32(0x0A05E600u, 0u);
    check(!poll(), "unloading the quest discards the timing snapshot");
}

} // namespace

int main() {
    test_types();
    test_ranges_and_character();
    test_polling();
    test_read_only();
    test_posture();
    test_scope();
    test_actions();
    test_horn_notes();
    test_combo_window();
    if (failures != 0)
        std::cerr << failures << " weapon state failures\n";
    else
        std::cout << "Weapon state contracts passed\n";
    return failures == 0 ? 0 : 1;
}
