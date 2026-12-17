// Which defaults each platform starts from; no settings.ini is read.
#include "settings/settings.hpp"

#include <cmath>
#include <iostream>
#include <optional>
#include <string>

namespace {
using namespace mhp3rd::settings;

int failures{};

void check(bool condition, const char *message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void test_desktop_is_the_declared_defaults() {
    const Settings desktop = defaults_for(Platform::Desktop);
    const Settings declared{};
    check(desktop.aspect == declared.aspect && desktop.fullscreen == declared.fullscreen &&
            desktop.mouse == declared.mouse && desktop.internal_scale == declared.internal_scale &&
            desktop.right_stick == declared.right_stick && desktop.analog_camera == declared.analog_camera,
        "the desktop defaults are Settings{} as declared");
    check(desktop.aspect == Aspect::Original && !desktop.fullscreen && desktop.mouse,
        "the desktop keeps the original aspect, a window and the mouse");
    check(desktop.fast_loading && !desktop.unthrottled, "loads run fast and the game keeps real time otherwise");
}

void test_android() {
    const Settings android = defaults_for(Platform::Android);
    check(android.aspect == Aspect::Fill, "a phone fills its wide screen");
    check(android.fullscreen, "a phone is full screen");
    check(!android.mouse, "a phone does not capture a mouse");
    check(android.analog_camera && android.right_stick == RightStick::Camera,
        "the analog camera is on, as the touch camera needs");
    check(android.touch_controls, "the touch controls are on");
    check(android.frame_rate == FrameRate::Fps30 && android.frame_rate_auto, "30 fps, lowered when behind");
    check(android.present_mode == PresentMode::Fifo && android.perf == PerfDisplay::Off,
        "vsync on and no performance overlay");
    check(android.fast_loading, "a phone loads fast too");
}

void test_interpolation_switches() {
    for (const Settings &s : {defaults_for(Platform::Desktop), defaults_for(Platform::Android), from_entries({}),
             from_entries({{"video.gpu_interpolation", "bad"}, {"video.async_match", "2"}})})
        check(!s.gpu_interpolation && !s.async_match, "experimental interpolation is opt-in on every platform");
    for (bool gpu : {false, true}) {
        for (bool async : {false, true}) {
            const auto s = from_entries(
                {{"video.gpu_interpolation", gpu ? "on" : "off"}, {"video.async_match", async ? "true" : "false"}});
            const auto saved = to_entries(s);
            const auto restored = from_entries(saved);
            check(saved.at("video.gpu_interpolation") == (gpu ? "1" : "0") &&
                    saved.at("video.async_match") == (async ? "1" : "0") && restored.gpu_interpolation == gpu &&
                    restored.async_match == async,
                "GPU interpolation and async frame matching persist independently");
        }
    }
}

void test_translation_language() {
    check(Settings{}.language == "original" && defaults_for(Platform::Desktop).language == "original" &&
            defaults_for(Platform::Android).language == "original" && from_entries({}).language == "original",
        "translation is opt-in on every platform and in old settings files");
    const Settings selected = from_entries({{"text.language", "en-US"}});
    check(selected.language == "en-US", "the selected translation is loaded from settings");
    const Entries written = to_entries(selected);
    check(written.at("text.language") == "en-US" && from_entries(written).language == "en-US",
        "the translation choice survives settings serialization");
}

void test_this_build() {
    const Settings expected = defaults_for(kPlatform);
    check(defaults().aspect == expected.aspect && defaults().mouse == expected.mouse &&
            defaults().fullscreen == expected.fullscreen,
        "defaults() is this platform's set");
}

// Controls written by earlier versions, and presets through settings.ini.
void test_control_presets() {
    using namespace mhp3rd;
    Settings fresh = from_entries({});
    check(fresh.control_preset.shipped == input::Preset::Default && fresh.user_presets.empty() &&
            fresh.controls == input::layout(input::Preset::Default),
        "a new player starts on Default");

    // An earlier version's file: bindings as they were, no preset.
    Entries earlier{
        {"input.bind.circle", "Mouse Right / F"}, {"input.bind.cross", "Space"}, {"input.trigger_profile", "standard"}};
    check(
        from_entries(earlier).control_preset.shipped == input::Preset::Default, "earlier default bindings are Default");
    earlier["input.bind.circle"] = "G";
    Settings changed = from_entries(earlier);
    check(!changed.control_preset.shipped && changed.control_preset.user == "Custom" &&
            changed.user_presets.size() == 1u && changed.user_presets[0].name == "Custom" &&
            changed.user_presets[0].layout == changed.controls &&
            changed.controls.keys[static_cast<std::size_t>(input::Action::Circle)][0] ==
                input::single(input::from_name("G")),
        "changed bindings become the player's preset Custom");
    Entries bows{{"input.trigger_profile", "bows"}};
    Settings shooter = from_entries(bows);
    check(!shooter.control_preset.shipped &&
            shooter.controls == input::layout_from_earlier(input::layout(input::Preset::Default).keys, "bows"),
        "a shooting trigger profile becomes Custom with its triggers");
    Entries classic;
    for (std::size_t i = 0; i < input::kActions; ++i)
        classic[std::string("input.bind.") + input::info(static_cast<input::Action>(i)).key] =
            input::format(input::layout(input::Preset::Classic).keys[i]);
    check(from_entries(classic).control_preset.shipped == input::Preset::Classic,
        "the classic keys are the Classic preset");

    // What is written reads back the same, without the retired key.
    Entries written = to_entries(changed);
    check(written.count("input.trigger_profile") == 0u && written["input.preset"] == "user:Custom",
        "the trigger profile is dropped and the preset kept");
    Settings again = from_entries(written);
    check(again.control_preset == changed.control_preset && again.controls == changed.controls &&
            again.user_presets.size() == 1u && again.user_presets[0].layout == changed.controls,
        "presets round-trip through settings.ini");

    // Presets of the player's, and choosing between them.
    choose_preset(again, {input::Preset::Modern, {}});
    check(again.controls == input::layout(input::Preset::Modern), "choosing a shipped preset puts it in use");
    const std::optional<std::string> made = prepare_controls_edit(again);
    check(made && *made == "Custom 2" && again.control_preset.user == "Custom 2" && again.user_presets.size() == 2u,
        "editing a shipped preset makes a new one of the player's");
    again.controls.swap_sticks = true;
    controls_edited(again);
    check(find_user_preset(again, "Custom 2")->layout.swap_sticks && !prepare_controls_edit(again),
        "which then keeps the edits");
    check(choose_preset(again, {std::nullopt, "Custom"}) && again.controls == changed.controls,
        "choosing the player's preset puts it back");
    check(!choose_preset(again, {std::nullopt, "Missing"}), "a preset that is not there cannot be chosen");
    Settings reread = from_entries(to_entries(again));
    check(reread.user_presets.size() == 2u && reread.user_presets[1].layout.swap_sticks &&
            reread.control_preset.user == "Custom",
        "both presets are kept");

    // The layout in use decides: bindings changed behind a shipped preset's
    // back (by hand, or by an earlier version) become the player's preset.
    Entries edited = to_entries(from_entries({}));
    edited["input.bind.square"] = "R";
    Settings behind = from_entries(edited);
    check(!behind.control_preset.shipped && behind.user_presets.size() == 1u &&
            behind.controls.keys[static_cast<std::size_t>(input::Action::Square)][0] ==
                input::single(input::from_name("R")),
        "bindings that are no longer the preset are kept as Custom");
}

// A settings.ini written by the version before bindings could be cleared:
// two chords at most, user presets without the preset they were made from.
// Everything reads the same, and what is cleared stays cleared.
void test_controls_from_the_previous_version() {
    using namespace mhp3rd;
    const auto action = [](input::Action a) { return static_cast<std::size_t>(a); };
    Entries previous = to_entries(from_entries({}));
    previous["input.preset"] = "user:Mine";
    previous["input.user_preset.1.name"] = "Mine";
    previous["input.user_preset.1.move_stick"] = "right";
    for (std::size_t i = 0; i < input::kActions; ++i) {
        const char *key = input::info(static_cast<input::Action>(i)).key;
        previous[std::string("input.user_preset.1.bind.") + key] =
            input::format(input::layout(input::Preset::Modern).keys[i]);
        previous[std::string("input.user_preset.1.pad.") + key] =
            input::format(input::layout(input::Preset::Modern).pad[i]);
    }
    previous["input.user_preset.1.pad.circle"] = "Pad East / Pad LB + Pad South";
    previous["input.user_preset.1.bind.square"] = "";
    // The layout in use, which that version wrote as the preset is.
    for (auto &[key, value] : Entries(previous)) {
        const std::string prefix = "input.user_preset.1.";
        if (key.starts_with(prefix + "bind.") || key.starts_with(prefix + "pad."))
            previous["input." + key.substr(prefix.size())] = value;
    }
    previous["input.move_stick"] = "right";
    Settings read = from_entries(previous);
    check(read.control_preset.user == "Mine" && read.user_presets.size() == 1u &&
            read.user_presets[0].base == input::Preset::Default && read.controls.swap_sticks,
        "a preset of the previous version is read, made from Default");
    const input::Slots &circle = read.controls.pad[action(input::Action::Circle)];
    check(circle[0] == input::single(input::pad(input::PadInput::East)) &&
            circle[1] == input::chord(input::pad(input::PadInput::LeftShoulder), input::pad(input::PadInput::South)) &&
            input::count(circle) == 2u,
        "with its chords as they were");
    check(input::count(read.controls.keys[action(input::Action::Square)]) == 0u, "and an unbound action unbound");
    check(settings::base_preset(read) == input::Preset::Default, "reset goes back to Default");

    // Cleared bindings, and more than two, survive a save.
    input::clear(read.controls.pad, input::Action::Cross, 0u);
    input::add(read.controls.keys, input::Action::Circle, input::single(input::from_name("G")));
    input::add(read.controls.keys, input::Action::Circle, input::single(input::from_name("H")));
    controls_edited(read);
    Settings again = from_entries(to_entries(read));
    check(input::count(again.controls.pad[action(input::Action::Cross)]) == 0u &&
            input::count(again.user_presets[0].layout.pad[action(input::Action::Cross)]) == 0u,
        "a cleared binding stays cleared");
    check(input::count(again.controls.keys[action(input::Action::Circle)]) == 4u, "four bindings are kept");

    // Editing a shipped preset makes one of the player's based on it.
    choose_preset(again, {input::Preset::LeftHanded, {}});
    check(settings::base_preset(again) == input::Preset::LeftHanded, "a shipped preset is its own base");
    prepare_controls_edit(again);
    check(!again.control_preset.shipped && settings::base_preset(again) == input::Preset::LeftHanded,
        "the preset made from it remembers it");
    Settings reread = from_entries(to_entries(again));
    check(settings::base_preset(reread) == input::Preset::LeftHanded, "through settings.ini");

    // Bindings changed by hand behind Modern's back are based on Modern.
    Entries by_hand = to_entries(from_entries({}));
    by_hand["input.preset"] = "modern";
    for (std::size_t i = 0; i < input::kActions; ++i) {
        const char *key = input::info(static_cast<input::Action>(i)).key;
        by_hand[std::string("input.bind.") + key] = input::format(input::layout(input::Preset::Modern).keys[i]);
        by_hand[std::string("input.pad.") + key] = input::format(input::layout(input::Preset::Modern).pad[i]);
    }
    by_hand["input.pad.square"] = "";
    Settings behind = from_entries(by_hand);
    check(!behind.control_preset.shipped && settings::base_preset(behind) == input::Preset::Modern,
        "a changed shipped preset becomes Custom, based on it");
}

// A settings.ini written by main before any chord and combination (#198)
// and before lock-on (#163): no keys for the item bar's actions, lock-on,
// the chord window or combinations.
// Every binding reads as it was; the new actions take the preset's inputs
// where they clash with nothing.
Entries as_main_wrote(Entries entries) {
    for (auto it = entries.begin(); it != entries.end();) {
        const std::string &key = it->first;
        const bool added = key.find("item_left") != std::string::npos || key.find("item_right") != std::string::npos ||
            key.find("lock_on") != std::string::npos || key == "input.chord_window" ||
            key.find("combo.") != std::string::npos;
        it = added ? entries.erase(it) : std::next(it);
    }
    return entries;
}

void test_controls_from_main() {
    using namespace mhp3rd;
    const auto action = [](input::Action a) { return static_cast<std::size_t>(a); };
    for (std::size_t p = 0; p < input::kPresets; ++p) {
        const auto preset = static_cast<input::Preset>(p);
        Settings chosen = from_entries({});
        choose_preset(chosen, {preset, {}});
        const Entries main_file = as_main_wrote(to_entries(chosen));
        check(main_file.count("input.pad.item_left") == 0u && main_file.count("input.bind.circle") == 1u,
            "the file is as main wrote it");
        const Settings read = from_entries(main_file);
        check(read.control_preset.shipped == preset && read.controls == input::layout(preset) &&
                read.user_presets.empty() && read.chord_window == input::kDefaultChordWindowMs,
            "a shipped preset from main is still that preset, whole");
    }

    // The player's preset from main, with a paddle on Hide HUD and LB + X
    // on SELECT: those stay, and Item left, which main did not have, does not
    // take the paddle.
    Settings mine = from_entries({});
    prepare_controls_edit(mine);
    input::Layout &layout = mine.controls;
    layout.pad[action(input::Action::HideHud)] = {input::single(input::pad(input::PadInput::LeftPaddle1))};
    layout.pad[action(input::Action::Select)] = {
        input::chord(input::pad(input::PadInput::LeftShoulder), input::pad(input::PadInput::West))};
    // Main had no item actions and no lock-on.
    for (const input::Action a : {input::Action::ItemLeft, input::Action::ItemRight, input::Action::LockOn})
        layout.keys[action(a)] = layout.pad[action(a)] = {};
    controls_edited(mine);
    const Entries main_file = as_main_wrote(to_entries(mine));
    const Settings read = from_entries(main_file);
    check(
        !read.control_preset.shipped && read.user_presets.size() == 1u && read.user_presets[0].layout == read.controls,
        "the player's preset from main is read and in use");
    bool same = true;
    for (std::size_t i = 0; i < input::kActions; ++i) {
        const auto a = static_cast<input::Action>(i);
        if (a == input::Action::ItemLeft || a == input::Action::ItemRight || a == input::Action::LockOn) continue;
        same = same && read.controls.keys[i] == mine.controls.keys[i] && read.controls.pad[i] == mine.controls.pad[i];
    }
    check(same, "every binding main wrote reads unchanged");
    check(input::count(read.controls.pad[action(input::Action::ItemLeft)]) == 0u &&
            read.controls.pad[action(input::Action::ItemRight)][0] ==
                input::single(input::pad(input::PadInput::RightPaddle1)),
        "Item left does not take the paddle Hide HUD has; Item right takes the free one");
    check(read.controls.keys[action(input::Action::ItemLeft)][0] == input::single(input::mouse_button(4)),
        "and the keyboard's item keys are added where free");
    check(
        read.controls.pad[action(input::Action::LockOn)][0] == input::single(input::pad(input::PadInput::RightStick)) &&
            read.controls.keys[action(input::Action::LockOn)][0] == input::single(input::mouse_button(2)),
        "lock-on takes R3 and the middle mouse button, which nothing else there has");
    for (std::size_t i = 0; i < input::kActions; ++i)
        for (const bool pad : {false, true})
            check(input::conflicts(input::table(read.controls, pad), i).size() ==
                        input::conflicts(input::table(mine.controls, pad), i).size() ||
                    i == action(input::Action::ItemLeft) || i == action(input::Action::ItemRight) ||
                    i == action(input::Action::LockOn),
                "and no new conflict");

    // A file with only a few keys: the rest keeps the preset's, and nothing
    // is taken away for a clash with the chords it adds.
    const Settings partial = from_entries({{"input.preset", "default"}, {"input.pad.item_right", "Pad LB + Pad East"}});
    check(partial.controls.pad[action(input::Action::Circle)] ==
            input::layout(input::Preset::Default).pad[action(input::Action::Circle)],
        "a key the file does not have keeps the preset's binding");

    // What this version writes reads back: combinations, the chord window,
    // and an item action cleared on purpose.
    Settings next = read;
    next.chord_window = 0u;
    next.controls.combos.push_back({0x4000u | 0x2000u, {input::single(input::from_name("V"))},
        {input::chord(input::pad(input::PadInput::North), input::pad(input::PadInput::East))}});
    next.controls.pad[action(input::Action::ItemRight)] = {};
    controls_edited(next);
    const Entries written = to_entries(next);
    check(written.at("input.combo.1.buttons") == "Circle + Cross" &&
            written.at("input.combo.1.pad") == "Pad North + Pad East",
        "a combination is written with its buttons and chords");
    const Settings again = from_entries(written);
    check(again.controls == next.controls && again.user_presets[0].layout.combos == next.controls.combos &&
            again.chord_window == 0u,
        "and read back, in the preset too");
    check(input::count(again.controls.pad[action(input::Action::ItemRight)]) == 0u,
        "a cleared item action stays cleared");
    Entries broken = written;
    broken["input.combo.1.buttons"] = "Nonsense";
    check(from_entries(broken).controls.combos.empty(), "a combination with no buttons it knows is dropped");
}

} // namespace

// Layered armor: off by default with every part real, and the choices kept
// by part: "real" or a piece id.
void test_layered_armor() {
    const Settings fresh = from_entries({});
    check(!fresh.layered_armor && !fresh.layered_all, "layered armor starts off, listing owned pieces");
    for (const std::int32_t choice : fresh.layered_pieces) check(choice == kLayeredReal, "every part starts real");
    Entries entries = to_entries(fresh);
    check(entries["look.layered_head"] == "real", "a real part is written as real");
    entries["look.layered_armor"] = "1";
    entries["look.layered_chest"] = "12";
    entries["look.layered_head"] = "0";
    entries["look.layered_legs"] = "70000"; // not a piece id: stays real
    const Settings read = from_entries(entries);
    check(read.layered_armor, "layered armor read on");
    check(read.layered_pieces[0] == 12, "the chest's piece read");
    check(read.layered_pieces[4] == 0, "nothing for the head read");
    check(read.layered_pieces[3] == kLayeredReal, "a number past the ids is not a piece");
    const Settings again = from_entries(to_entries(read));
    check(again.layered_pieces == read.layered_pieces && again.layered_armor, "the choices survive a round trip");
}

// Sharp text is off by default. v0.6.5 and v0.6.6 wrote text.crisp=1 into
// every settings.ini they saved, so a file without settings.version gets the
// new default; from version 2 on, the file's value is the player's.
void test_crisp_text() {
    check(!defaults_for(Platform::Desktop).crisp_text && !defaults_for(Platform::Android).crisp_text,
        "Sharp text is off by default on every platform");
    Entries earlier = to_entries(from_entries({}));
    earlier.erase("settings.version");
    earlier["text.crisp"] = "1";
    check(!from_entries(earlier).crisp_text, "text.crisp=1 from an earlier version is its default, not a choice");
    Settings chosen = from_entries({});
    chosen.crisp_text = true;
    const Entries written = to_entries(chosen);
    check(written.count("settings.version") == 1u && written.at("settings.version") == "2",
        "every file written says its version");
    check(from_entries(written).crisp_text, "Sharp text turned on now stays on");
    Entries off = written;
    off["text.crisp"] = "0";
    check(!from_entries(off).crisp_text, "and off stays off");
}

void test_port_offset() {
    check(from_entries({}).adhoc_port_offset == 0, "existing network clients keep unshifted ports");
    for (const auto *value : {"0", "1", "10000", "60000"})
        check(to_entries(from_entries({{"network.port_offset", value}})).at("network.port_offset") == value,
            "game port offset survives a settings round trip");
    for (const auto *value : {"", "-1", "1a", "60001", "65536", "99999999999"})
        check(from_entries({{"network.port_offset", value}}).adhoc_port_offset == 0,
            "invalid offsets do not change game ports");
}

void test_background_settings() {
    for (const auto platform : {Platform::Desktop, Platform::Android}) {
        const auto values = defaults_for(platform);
        check(!values.background_mute && !values.background_gamepad,
            "both background options are opt-in on desktop and Android");
    }
    Settings enabled = from_entries({{"audio.background_mute", "1"}, {"input.background_gamepad", "true"}});
    check(enabled.background_mute && enabled.background_gamepad, "both background options parse independently");
    const auto again = from_entries(to_entries(enabled));
    check(again.background_mute && again.background_gamepad, "background options survive serialization");
    check(!from_entries({{"audio.background_mute", "invalid"}, {"input.background_gamepad", "invalid"}})
                .background_mute &&
            !from_entries({{"input.background_gamepad", "invalid"}}).background_gamepad,
        "invalid background options retain safe defaults");
    const auto disabled = from_entries({{"audio.background_mute", "false"}, {"input.background_gamepad", "0"}});
    check(!disabled.background_mute && !disabled.background_gamepad, "explicit false values disable both options");
}

void test_performance_modes() {
    const std::pair<const char *, PerfDisplay> modes[] = {{"off", PerfDisplay::Off}, {"overlay", PerfDisplay::Overlay},
        {"overlay+log", PerfDisplay::OverlayAndLog}, {"log", PerfDisplay::Log}, {"compact", PerfDisplay::Compact},
        {"compact+log", PerfDisplay::CompactAndLog}};
    for (const auto &[name, mode] : modes) {
        const auto selected = from_entries({{"video.performance", name}});
        check(selected.perf == mode, "every performance mode loads from settings.ini");
        const auto written = to_entries(selected);
        check(written.at("video.performance") == name && from_entries(written).perf == mode,
            "each performance mode survives serialization without changing its name");
    }
    for (const char *invalid : {"", "Compact", "compact+invalid", "unknown"})
        check(from_entries({{"video.performance", invalid}}).perf == PerfDisplay::Off,
            "invalid performance modes retain the default");
}

void test_adaptive_settings() {
    using namespace mhp3rd::input::touch;
    for (const auto &[name, mode] : std::initializer_list<std::pair<const char *, TouchLayout>>{
             {"psp", TouchLayout::Psp}, {"action", TouchLayout::Action}, {"adaptive", TouchLayout::Adaptive}}) {
        const auto value = from_entries({{"input.touch_layout", name}});
        check(value.touch_layout == mode && from_entries(to_entries(value)).touch_layout == mode,
            "all three touch modes round trip with distinct names");
    }
    auto edited = from_entries({});
    check(edited.touch_layout == TouchLayout::Psp, "PSP remains the default touch layout");
    edited.touch_layout = TouchLayout::Adaptive;
    edited.touch_adaptive.at(AdaptiveElement::Attack).x = 0.45f;
    edited.touch_adaptive.at(AdaptiveElement::Attack).buttons = 0x8000;
    edited.touch_adaptive.at(AdaptiveElement::DPad).shown = true;
    check(!edited.touch_adaptive.at(AdaptiveElement::Scope).shown, "the dedicated bowgun scope starts hidden");
    edited.touch_adaptive.at(AdaptiveElement::Scope) = {Anchor::Left, .32f, .22f, .045f, 0, true};
    edited.touch_adaptive.at(AdaptiveElement::Reload) = {Anchor::Right, .33f, .27f, .055f, 0, false};
    edited.touch_adaptive_hub.at(AdaptiveElement::Alternate).x = .30f;
    edited.touch_adaptive_hub.floating_stick = false;
    edited.touch_adaptive_interface.at(AdaptiveElement::LeftShoulder).size = .07f;
    auto entries = to_entries(edited);
    const auto again = from_entries(entries);
    check(again.touch_adaptive_hub == edited.touch_adaptive_hub &&
            again.touch_adaptive_interface == edited.touch_adaptive_interface,
        "Village and Interface layouts persist independently of the Quest layout");
    check(again.touch_adaptive == edited.touch_adaptive && again.touch_action == default_action_layout() &&
            again.touch_psp == default_psp_layout(),
        "Adaptive positions/bindings/visibility persist independently");
    check(entries.erase("input.touch_adaptive.scope") == 1, "the Bowgun scope has its own saved placement");
    check(entries.erase("input.touch_adaptive.reload") == 1, "Reload has its own saved placement");
    const auto previous = from_entries(entries);
    for (auto element : {AdaptiveElement::Scope, AdaptiveElement::Reload})
        check(previous.touch_adaptive.at(element) == default_adaptive_layout().at(element) &&
                previous.touch_adaptive.at(element).shown == (element == AdaptiveElement::Reload),
            "older layouts receive a hidden scope and visible reload at their default positions");
    check(previous.touch_adaptive.at(AdaptiveElement::Attack) == edited.touch_adaptive.at(AdaptiveElement::Attack),
        "adding scope and reload preserves the player's attack button");
    const auto migrated = from_entries({{"input.touch_adaptive.attack", "left 0.5 0.5 0.1 0x8000 1"},
        {"input.touch_adaptive.dpad", "left 0.2 0.4 0.09 0x0000 0"}});
    check(
        migrated.touch_adaptive.at(AdaptiveElement::Attack) == default_adaptive_layout().at(AdaptiveElement::Attack) &&
            !migrated.touch_adaptive.at(AdaptiveElement::DPad).shown,
        "prototype migration replaces Action positions while preserving D-pad visibility");
    edited.touch_adaptive.floating_stick = false;
    check(!from_entries(to_entries(edited)).touch_adaptive.floating_stick,
        "fixed movement choice persists independently");
    const auto bad = from_entries({{"input.touch_adaptive.version", "2"}, {"input.touch_layout", "unknown"},
        {"input.touch_adaptive.attack", "bad"}, {"input.touch_adaptive.r3", "right 0.075 0.925 0.04 0x2000 1"},
        {"input.touch_adaptive.scope", "right 0.13 0.215 0.04 0x2000 1"},
        {"input.touch_adaptive.reload", "right 0.315 0.215 0.045 0x4000 1"},
        {"input.touch_adaptive.pause", "right 0.055 0.08 0.035 0x2000 0"}});
    check(bad.touch_layout == TouchLayout::Psp &&
            bad.touch_adaptive.at(AdaptiveElement::Attack) == default_adaptive_layout().at(AdaptiveElement::Attack) &&
            bad.touch_adaptive.at(AdaptiveElement::R3).buttons == 0 &&
            bad.touch_adaptive.at(AdaptiveElement::Scope).buttons == 0 &&
            bad.touch_adaptive.at(AdaptiveElement::Reload).buttons == 0 &&
            bad.touch_adaptive.at(AdaptiveElement::Pause).shown &&
            bad.touch_adaptive.at(AdaptiveElement::Pause).buttons == 0,
        "invalid Adaptive settings preserve defaults and cannot remove menu access");
}

void test_combat_settings() {
    const auto desktop = defaults_for(Platform::Desktop), android = defaults_for(Platform::Android);
    check(!desktop.damage_numbers && desktop.monster_hp == MonsterHp::Off && !android.damage_numbers &&
            android.monster_hp == MonsterHp::Off,
        "combat information is opt-in on every platform");
    for (const auto &[text, mode] : std::initializer_list<std::pair<const char *, MonsterHp>>{
             {"off", MonsterHp::Off}, {"large", MonsterHp::Large}, {"all", MonsterHp::All}}) {
        auto chosen =
            from_entries({{"qol.monster_hp", text}, {"qol.monster_hp_x", "0.3712"}, {"qol.monster_hp_y", "0.6389"}});
        auto loaded = from_entries(to_entries(chosen));
        check(loaded.monster_hp == mode && std::abs(loaded.monster_hp_x - 0.3712f) < 0.0001f &&
                std::abs(loaded.monster_hp_y - 0.6389f) < 0.0001f,
            "all HP modes and precise manual positions persist");
    }
    check(desktop.monster_hp_x == 0.5f && desktop.monster_hp_y == 0.f, "HP panels start at top center");
    for (const char *bad : {"nan", "inf", "bad", "0.5garbage"}) {
        auto invalid = from_entries({{"qol.monster_hp_x", bad}, {"qol.monster_hp_y", bad}});
        check(invalid.monster_hp_x == 0.5f && invalid.monster_hp_y == 0.f, "invalid panel coordinates retain defaults");
    }
    const auto clamped = from_entries({{"qol.monster_hp_x", "-2"}, {"qol.monster_hp_y", "3"}});
    check(clamped.monster_hp_x == 0.f && clamped.monster_hp_y == 1.f, "panel positions clamp to the picture");
    check(desktop.damage_number_scale == 1.f && android.damage_number_scale == 1.f,
        "damage numbers keep their original size on desktop and Android");
    for (const char *value : {"0.5", "1.25", "2"}) {
        const auto chosen = from_entries({{"qol.damage_number_scale", value}, {"qol.monster_hp_scale", "1.5"}});
        const auto loaded = from_entries(to_entries(chosen));
        check(
            loaded.damage_number_scale == std::stof(value) && loaded.monster_hp_scale == 1.5f && !loaded.damage_numbers,
            "damage number size persists independently of panel scale even while disabled");
    }
    for (const char *bad : {"nan", "inf", "bad", "1.2bad"})
        check(from_entries({{"qol.damage_number_scale", bad}}).damage_number_scale == 1.f,
            "invalid damage number size keeps the default");
    check(from_entries({{"qol.damage_number_scale", "-1"}}).damage_number_scale == 0.5f &&
            from_entries({{"qol.damage_number_scale", "3"}}).damage_number_scale == 2.f,
        "damage number size clamps to the slider range");
    check(desktop.monster_hp_opacity == 1.f && android.monster_hp_opacity == 1.f,
        "HP panels retain their original opacity by default");
    for (const char *value : {"0.1", "0.65", "1"}) {
        const auto chosen = from_entries({{"qol.monster_hp_opacity", value}, {"qol.monster_hp_scale", "1.25"}});
        const auto loaded = from_entries(to_entries(chosen));
        check(loaded.monster_hp_opacity == std::stof(value) && loaded.monster_hp_scale == 1.25f,
            "HP opacity persists independently of panel scale");
    }
    for (const char *bad : {"nan", "inf", "bad", "0.5bad"})
        check(from_entries({{"qol.monster_hp_opacity", bad}}).monster_hp_opacity == 1.f,
            "invalid HP opacity keeps the default");
    check(from_entries({{"qol.monster_hp_opacity", "-1"}}).monster_hp_opacity == 0.1f &&
            from_entries({{"qol.monster_hp_opacity", "2"}}).monster_hp_opacity == 1.f,
        "HP opacity clamps to the slider range");
    check(desktop.monster_hp_scale == 1.f && android.monster_hp_scale == 1.f,
        "both platforms and older settings retain 100 percent panel scale");
    for (const char *value : {"0.5", "1", "1.35", "2"}) {
        const auto chosen = from_entries({{"qol.monster_hp_scale", value}, {"qol.monster_hp_x", "0.3712"}});
        const auto loaded = from_entries(to_entries(chosen));
        check(std::abs(loaded.monster_hp_scale - std::stof(value)) < 0.0001f &&
                loaded.monster_hp_x == chosen.monster_hp_x,
            "panel scale persists independently of position and overlay mode");
    }
    for (const char *bad : {"nan", "inf", "bad", "1.2bad"})
        check(from_entries({{"qol.monster_hp_scale", bad}}).monster_hp_scale == 1.f,
            "invalid saved scale retains the default");
    check(from_entries({{"qol.monster_hp_scale", "-5"}}).monster_hp_scale == 0.5f &&
            from_entries({{"qol.monster_hp_scale", "5"}}).monster_hp_scale == 2.f,
        "saved scale clamps to the supported range");
    const auto enabled = from_entries({{"qol.damage_numbers", "1"}, {"qol.monster_hp", "1"}});
    const auto roundtrip = from_entries(to_entries(enabled));
    check(roundtrip.damage_numbers && roundtrip.monster_hp == MonsterHp::Large,
        "independent combat choices persist in settings.ini");
    check(!from_entries({{"qol.damage_numbers", "invalid"}}).damage_numbers &&
            from_entries({{"qol.monster_hp", "invalid"}}).monster_hp == MonsterHp::Off,
        "invalid values retain safe defaults");
}
int main() {
    test_combat_settings();
    test_adaptive_settings();
    {
        using namespace mhp3rd::gpu::hud;
        check(from_entries({}).hud == Layout{} && defaults_for(Platform::Android).hud == Layout{},
            "old settings and both platforms preserve the original HUD");
        const auto legacy = from_entries({{"hud.scale", "0.75"}});
        check(legacy.hud == Layout{} && !to_entries(legacy).contains("hud.scale"),
            "the removed global scale is ignored and no longer written");
        Settings edited;
        edited.hud.blocks[0] = {0.85f, 0.1234f, 0.2345f};
        edited.hud.blocks[1] = {1.25f, -0.2f, 0.3f};
        edited.hud.blocks[2] = {1.1f, -0.4f, -0.5f};
        check(from_entries(to_entries(edited)).hud == edited.hud, "all HUD blocks round trip with drag precision");
        for (const auto *bad : {"nan", "inf", "-inf", "1oops", ""}) {
            const auto invalid =
                from_entries({{"hud.status.scale", bad}, {"hud.map.x", bad}, {"hud.items.scale", bad}});
            check(invalid.hud == Layout{}, "invalid or non-finite HUD values retain safe defaults");
        }
        const auto clamped = from_entries(
            {{"hud.status.scale", "5"}, {"hud.map.scale", "0.1"}, {"hud.map.x", "-10"}, {"hud.map.y", "5"}});
        check(clamped.hud.blocks[0].scale == kMaxScale && clamped.hud.blocks[1].scale == kMinScale &&
                clamped.hud.blocks[1].x == -1.0f && clamped.hud.blocks[1].y == 1.0f,
            "saved HUD values obey supported scale and position limits");
    }
    {
        using namespace mhp3rd::input::touch;
        Settings edited = from_entries({});
        edited.touch_psp.floating_stick = false;
        edited.touch_action.at(Element::DPad) = {Anchor::Left, 0.4f, 0.5f, 0.1f, 0, true};
        edited.touch_action.at(Element::DpadToggle).shown = false;
        edited.touch_psp.at(PspElement::Circle) = {Anchor::Left, 0.6f, 0.7f, 0.09f, 0x2200, false};
        check(add_psp_combo(edited.touch_psp).has_value(), "a PSP combination can be added before saving");
        edited.touch_psp.at(PspElement::Combo1).shown = false;
        const auto again = from_entries(to_entries(edited));
        check(again.touch_psp == edited.touch_psp && again.touch_action == edited.touch_action,
            "PSP layout, hidden combinations and stick mode round trip independently from Action");
        const auto legacy = from_entries({});
        check(legacy.touch_psp == default_psp_layout(), "old settings receive the default editable PSP layout");
        auto previous = to_entries(legacy);
        previous.erase("input.touch_psp.version");
        previous["input.touch_psp.r3"] = "right 0.600 0.190 0.040 0x0000 1";
        check(from_entries(previous).touch_psp.at(PspElement::R3) == default_psp_layout().at(PspElement::R3),
            "the old factory R3 placement upgrades to the bottom-right corner");
        previous["input.touch_psp.version"] = "1";
        check(from_entries(previous).touch_psp.at(PspElement::R3).y == 0.19f,
            "a saved explicit R3 placement is not moved again");
        previous.erase("input.touch_psp.version");
        previous["input.touch_psp.r3"] = "left 0.300 0.500 0.050 0x0000 1";
        check(from_entries(previous).touch_psp.at(PspElement::R3).anchor == Anchor::Left,
            "customized old R3 placements are preserved");
        previous["input.touch_action.r3"] = "right 0.075 0.925 0.040 0x4000 1";
        check(from_entries(previous).touch_action.at(Element::R3).buttons == 0,
            "saved Action R3 bindings cannot inject PSP buttons");
        for (const bool global : {false, true})
            for (const bool element : {false, true}) {
                auto state = to_entries(legacy);
                state["input.touch_dpad"] = global ? "1" : "0";
                state["input.touch_psp.dpad"] = format(legacy.touch_psp.at(PspElement::DPad));
                auto p = legacy.touch_psp.at(PspElement::DPad);
                p.shown = element;
                state["input.touch_psp.dpad"] = format(p);
                const auto visible = from_entries(state);
                check(visible.touch_dpad == (global && element) &&
                        visible.touch_psp.at(PspElement::DPad).shown == visible.touch_dpad,
                    "loaded D-pad flags converge to one visibility state");
            }
        const auto invalid = from_entries({{"input.touch_psp.circle", "bad"}, {"input.touch_psp.floating_stick", "bad"},
            {"input.touch_psp.menu", "left 0.1 0.1 0.04 0x2000 0"}});
        check(invalid.touch_psp.at(PspElement::Circle) == default_psp_layout().at(PspElement::Circle) &&
                invalid.touch_psp.floating_stick && invalid.touch_psp.at(PspElement::Menu).shown &&
                invalid.touch_psp.at(PspElement::Menu).buttons == 0,
            "invalid PSP values preserve defaults and cannot disable menu access");
    }
    test_performance_modes();
    test_port_offset();
    test_background_settings();
    test_crisp_text();
    test_layered_armor();
    test_desktop_is_the_declared_defaults();
    test_android();
    test_interpolation_switches();
    test_this_build();
    for (const auto *name : {"default", "low", "medium", "high", "ultra"}) {
        const auto selected = from_entries({{"video.shadows", name}});
        check(to_entries(selected).at("video.shadows") == name, "shadow quality survives serialization");
    }
    check(from_entries({}).shadows == ShadowQuality::Default &&
            from_entries({{"video.shadows", "unknown"}}).shadows == ShadowQuality::Default &&
            defaults_for(Platform::Android).shadows == ShadowQuality::Default,
        "old files, invalid values and phones use original shadows");
    check(!from_entries({}).soft_shadows && !from_entries({{"video.soft_shadows", "bad"}}).soft_shadows &&
            from_entries({{"video.soft_shadows", "1"}}).soft_shadows &&
            to_entries(from_entries({{"video.soft_shadows", "1"}})).at("video.soft_shadows") == "1",
        "soft edges default off and round trip independently of quality");
    for (const auto *level : {"0", "1", "2", "3"})
        check(to_entries(from_entries({{"video.soft_shadows", level}})).at("video.soft_shadows") == level,
            "all four edge filter levels round trip");
    check(from_entries({{"video.soft_shadows", "true"}}).soft_shadows == 1 &&
            from_entries({{"video.soft_shadows", "4"}}).soft_shadows == 0,
        "legacy toggles use the original filter and unsupported values default off");
    check(from_entries({}).shadow_opacity == 100 &&
            from_entries({{"video.shadow_opacity", "bad"}}).shadow_opacity == 100 &&
            from_entries({{"video.shadow_opacity", "120"}}).shadow_opacity == 100 &&
            from_entries({{"video.shadow_opacity", "0"}}).shadow_opacity == 0 &&
            to_entries(from_entries({{"video.shadow_opacity", "65"}})).at("video.shadow_opacity") == "65",
        "shadow opacity defaults to the original strength and stays in range");
    const auto graphics = from_entries({});
    check(!graphics.fxaa && !graphics.color_correction && !graphics.contact_shadows && graphics.anisotropy == 1 &&
            graphics.brightness == 100 && graphics.contrast == 100 && graphics.saturation == 100 &&
            graphics.color_temperature == 100 && graphics.color_preset == ColorPreset::Default &&
            graphics.color_strength == 75 && graphics.red_gain == 100 && graphics.green_gain == 100 &&
            graphics.blue_gain == 100,
        "scene enhancements default to the original picture");
    for (const auto *preset : {"default", "protan", "deutan", "tritan", "rgb"}) {
        const auto entries = to_entries(from_entries({{"video.color_preset", preset}, {"video.color_strength", "35"},
            {"video.red_gain", "0"}, {"video.green_gain", "110"}, {"video.blue_gain", "200"}}));
        check(entries.at("video.color_preset") == preset && entries.at("video.color_strength") == "35" &&
                entries.at("video.red_gain") == "0" && entries.at("video.green_gain") == "110" &&
                entries.at("video.blue_gain") == "200",
            "color preset and independent channel gains survive reload even when disabled");
    }
    const auto invalid_color = from_entries({{"video.color_preset", "unknown"}, {"video.color_strength", "101"},
        {"video.red_gain", "-1"}, {"video.green_gain", "201"}, {"video.blue_gain", "invalid"}});
    check(invalid_color.color_preset == ColorPreset::Default && invalid_color.color_strength == 100 &&
            invalid_color.red_gain == 100 && invalid_color.green_gain == 200 && invalid_color.blue_gain == 100,
        "invalid color settings fall back or clamp to the slider range");
    for (const auto *level : {"1", "2", "4", "8", "16"})
        check(to_entries(from_entries({{"video.anisotropy", level}})).at("video.anisotropy") == level,
            "anisotropy level round trips");
    const auto custom = from_entries({{"video.anisotropy", "3"}, {"video.fxaa", "on"}, {"video.color_correction", "1"},
        {"video.brightness", "35"}, {"video.contrast", "200"}, {"video.saturation", "0"},
        {"video.color_temperature", "110"}, {"video.contact_shadows", "true"}});
    const auto restored = from_entries(to_entries(custom));
    check(restored.fxaa && restored.color_correction && restored.contact_shadows && restored.anisotropy == 1 &&
            restored.brightness == 50 && restored.contrast == 150 && restored.saturation == 0 &&
            restored.color_temperature == 110,
        "scene settings survive reload and reject unsupported filtering");
    test_translation_language();
    test_control_presets();
    test_controls_from_the_previous_version();
    test_controls_from_main();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "settings defaults tests passed\n";
    return 0;
}
