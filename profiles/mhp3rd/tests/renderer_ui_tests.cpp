// Real Vulkan/SDL/ImGui contracts with public synthetic buffers, no game data.
#include "gpu/vulkan_renderer.hpp"
#include "gpu/screenshot.hpp"
#include "gpu/texture_pack.hpp"
#include "gpu/game_hud.hpp"
#include "camera_probe.hpp"
#include "camera/free_camera.hpp"
#include "game/equipment_models.hpp"
#include "game/game_data.hpp"
#include "game/guest_ram.hpp"
#include "game/audio_settings.hpp"
#include "game/weapon_state.hpp"
#include "game/control_context.hpp"
#include "game/layered_armor.hpp"
#include "game/damage_hook.hpp"
#include "overlays.hpp"
#include "game/damage_numbers.hpp"
#include "ui/combat_overlay.hpp"
#include "ui/combat_overlay_layout.hpp"
#include "combat_fixture.hpp"
#include "ui/layered_armor_screen.hpp"
#include "ui/font_menu.hpp"
#include "fonts/game_font.hpp"
#include "mods/mhp3rd_mods.hpp"
#include "mods/mhp3rd_data_bin.hpp"
#include "kernel/iso_image.hpp"
#include "ui/mods_screen.hpp"
#include "ui/texture_pack_screen.hpp"
#include "ui/controllers_screen.hpp"
#include "ui/save_screen.hpp"
#include "ui/translation_screen.hpp"
#include "text/translation.hpp"
#include "save_data/savedata_store.hpp"
#include "save_data/save_transfer.hpp"
#include "input/chords.hpp"
#include "input/gamepad_devices.hpp"
#include "input/touch_controls.hpp"
#include "input/touch_action.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include "hle/hle_common.hpp"
#include "audio/audio_sink.hpp"
#include "adhoc/client.hpp"
#include "adhoc/server.hpp"
#include "adhoc/session.hpp"
#include "kernel/fast_forward.hpp"
#include "settings/settings.hpp"
#include "perf/frame_stats.hpp"
#include "perf/perf_overlay.hpp"
#include "ui/layer.hpp"
#include "ui/input_script.hpp"
#include "ui/text_input.hpp"
#include "ui/widgets.hpp"
#include "ui/file_browser.hpp"
#include "install/user_data.hpp"
#include "install/installer.hpp"
#include <thread>
#include <atomic>
#include "ui/ui.hpp"
#include "ui/bindings_editor.hpp"
#include "ui/touch_editor.hpp"
#include "ui/hud_editor.hpp"
#include "ui/touch_overlay.hpp"
#if defined(MHP3RD_DEBUG_MENU)
#include "debug/debug_console.hpp"
#include "debug/debug_tools.hpp"
#include "game/guest_ram.hpp"
#endif
#include "imgui_internal.h"
#include "backends/imgui_impl_sdl3.h"
#include <fstream>
#include "imgui.h"
#include <SDL3/SDL.h>
#include <array>
#include <bit>
#include <filesystem>
#include <iostream>
#include <optional>
#include <vector>

namespace {
using namespace mhp3rd;
void touch_context(
    game::control_context::Scene scene, bool interface_open = false, bool results = false, bool soaking = false) {
    game::BufferRam ram(0x08800000u, 0x03800000u);
    if (scene != game::control_context::Scene::Unknown) {
        constexpr auto slot = 0x0A05E600u;
        ram.store32(slot, 0x336F574Du);
        ram.store32(slot + 8u, slot);
        const std::string_view name = scene == game::control_context::Scene::Hub ? "lobby_task.ovl" : "game_task.ovl";
        for (std::size_t i = 0; i < name.size(); ++i) ram.store8(slot + 32u + static_cast<std::uint32_t>(i), name[i]);
        ram.store32(0x0A25DD28u, 0x0A25DD2Cu);
        ram.store32(0x0A25DD2Cu, interface_open ? 12u : 0u);
        ram.store32(0x09FF53B0u, 0x09FF53B4u);
        ram.store8(0x09FF53B8u, interface_open ? 1u : 0u);
        if (scene == game::control_context::Scene::Hub) {
            // Local hunter at the Gathering Hall entrance or seated in the hot spring.
            constexpr auto actor = 0x09004000u, target = 0x09006000u;
            ram.store32(0x08AB3640u, 0x09000000u);
            ram.store16(0x09000984u, 1);
            ram.store32(0x09FBE794u, 0x09002000u);
            ram.store32(0x09002008u, actor);
            ram.store32(actor, 0x0896FBC8u);
            ram.store32(actor + 4u, 1);
            ram.store8(actor + 0x1422u, 1);
            ram.store32(actor + 0x518u, target);
            ram.store16(target + 2u, soaking ? 16u : 1u);
            if (soaking) {
                ram.store8(actor + 0x18Cu, 14);
                ram.store8(actor + 0x18Du, 21);
            }
            ram.store16(0x0A18411Cu, 1);
            ram.store8(0x0A18411Eu, 3);
        }
        if (results) {
            constexpr auto result = 0x0A1BB000u;
            ram.store32(result, 0x336F574Du);
            ram.store32(result + 8u, result);
            constexpr std::string_view name = "result.ovl";
            for (std::size_t i = 0; i < name.size(); ++i)
                ram.store8(result + 32u + static_cast<std::uint32_t>(i), name[i]);
        }
    }
    game::control_context::refresh(ram);
}
int failures{};
void expect(bool ok, const char *what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
void set_environment(const char *name, const char *value) {
    // SDL's DLL and the test executable can have separate CRT environments on Windows.
#if defined(_WIN32)
    expect(_putenv_s(name, value) == 0, "test environment updates the executable CRT");
#endif
    expect(SDL_setenv_unsafe(name, value, 1) == 0, "test environment updates SDL");
    const char *actual = std::getenv(name);
    expect(actual && std::string_view(actual) == value, "host diagnostics see the configured test environment");
}
void clear_environment(const char *name) {
#if defined(_WIN32)
    expect(_putenv_s(name, "") == 0, "test environment clears the executable CRT override");
#endif
    expect(SDL_unsetenv_unsafe(name) == 0, "test environment clears the SDL override");
}
class ScriptedUiMouse {
public:
    explicit ScriptedUiMouse(SDL_Window *window) : window_(window), relative_(SDL_GetWindowRelativeMouseMode(window)) {}
    ~ScriptedUiMouse() { SDL_SetWindowRelativeMouseMode(window_, relative_); }
    void move(ImVec2 at) {
        // A previous touch scenario can leave NextMouseSource as TouchScreen.
        // Tag before enqueueing: changing it in prepare_frame is too late.
        ImGui::GetIO().AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    }
    void button(bool down) {
        ImGui::GetIO().AddMouseSourceEvent(ImGuiMouseSource_Mouse);
        ImGui::GetIO().AddMouseButtonEvent(0, down);
    }
    void prepare_frame() {
        // Suppress the backend's global-cursor fallback while supplying exact synthetic mouse coordinates.
        expect(SDL_SetWindowRelativeMouseMode(window_, true), "synthetic UI mouse uses relative SDL mode");
    }

private:
    SDL_Window *window_;
    bool relative_;
};

// A developer can keep using the physical mouse during the detached touch suite.
// SDL still processes real synthetic events; only unrelated physical pointer events
// are filtered, otherwise they replace the exact touch position before NewFrame.
class IsolatedTouchPointer {
public:
    IsolatedTouchPointer() {
        SDL_GetEventFilter(&previous_, &userdata_);
        SDL_SetEventFilter(filter, this);
    }
    ~IsolatedTouchPointer() { SDL_SetEventFilter(previous_, userdata_); }

private:
    static bool SDLCALL filter(void *userdata, SDL_Event *event) {
        auto &self = *static_cast<IsolatedTouchPointer *>(userdata);
        SDL_MouseID which{};
        bool pointer = true;
        switch (event->type) {
        case SDL_EVENT_MOUSE_MOTION:
            which = event->motion.which;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            which = event->button.which;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            which = event->wheel.which;
            break;
        default:
            pointer = false;
            break;
        }
        if (pointer && which != SDL_TOUCH_MOUSEID && which != gpu::kScriptedMouse) return false;
        return !self.previous_ || self.previous_(self.userdata_, event);
    }
    SDL_EventFilter previous_{};
    void *userdata_{};
};

class UiTextLog {
public:
    explicit UiTextLog(const std::filesystem::path &path) : path_(install::path_to_utf8(path)) {
        ImGuiContextHook hook;
        hook.Type = ImGuiContextHookType_NewFramePost;
        hook.UserData = this;
        hook.Callback = [](ImGuiContext *, ImGuiContextHook *entry) {
            ImGui::LogToFile(-1, static_cast<UiTextLog *>(entry->UserData)->path_.c_str());
        };
        hook_ = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    }
    ~UiTextLog() {
        ImGui::LogFinish();
        ImGui::RemoveContextHook(ImGui::GetCurrentContext(), hook_);
    }

private:
    std::string path_;
    ImGuiID hook_{};
};
void unavailable_renderer_contracts(const std::filesystem::path &sandbox) {
    gpu::VulkanRenderer unavailable;
    expect(!unavailable.available() && unavailable.window() == nullptr && !unavailable.pump_events(),
        "uninitialized renderer has no device or event window");
    expect(unavailable.frames_presented() == 0 && unavailable.draws_submitted() == 0 &&
            unavailable.device_name().empty() && unavailable.device_summary().empty(),
        "uninitialized renderer reports no submitted work or fabricated device identity");
    const auto idle_pad = unavailable.pad();
    expect(idle_pad.buttons == 0 && idle_pad.analog_x == 128 && idle_pad.analog_y == 128 && idle_pad.right_x == 128 &&
            idle_pad.right_y == 128,
        "unavailable renderer supplies the neutral PSP controller state");
    std::string ui_error;
    expect(!unavailable.initialize_ui(ui_error) && !ui_error.empty(),
        "UI initialization without a device fails with a diagnostic");
    expect(!unavailable.gpu_decode() && !unavailable.check_gpu_decode() && unavailable.gpu_compat_status() == "Off" &&
            unavailable.gpu_problem().empty() && !unavailable.take_gpu_compat_activation(),
        "unavailable device enables no GPU decoding or compatibility capabilities");
    std::vector<std::uint8_t> pixels;
    std::uint32_t width = 0, height = 0;
    const auto absent = sandbox / "unavailable-frame.bmp";
    expect(!unavailable.present(0x04000000) && !unavailable.read_frame(pixels, width, height) &&
            !unavailable.capture_frame(absent) && !std::filesystem::exists(absent),
        "unavailable renderer refuses presenting and capture without writing an empty image");
    unavailable.shutdown();
    unavailable.shutdown();
    expect(!unavailable.available(), "repeated shutdown of an uninitialized renderer is safe");
}
void render_contracts(gpu::VulkanRenderer &renderer) {
    psprecomp::GuestMemory memory;
    constexpr std::uint32_t framebuffer = 0x04000000;
    const std::array<std::uint8_t, 16> rgba{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    renderer.begin_frame();
    renderer.upload_frame(framebuffer, rgba.data(), 2, 2, 2);
    expect(renderer.present(framebuffer), "upload frame presents");
    std::vector<std::uint8_t> pixels;
    std::uint32_t width{}, height{};
    expect(renderer.read_frame(pixels, width, height), "offscreen frame reads back");
    expect(
        width == 480 && height == 272 && pixels.size() == width * height * 4, "native internal scale frame dimensions");
    if (width == 480 && height == 272 && pixels.size() == width * height * 4) {
        const auto at = [&](std::uint32_t x, std::uint32_t y, int channel) {
            return pixels[(y * width + x) * 4 + channel];
        };
        expect(at(40, 40, 0) > 240 && at(40, 40, 1) < 15 && at(40, 40, 2) < 15, "upload top-left red quadrant");
        expect(at(440, 40, 1) > 240 && at(440, 40, 0) < 15, "upload top-right green quadrant");
        expect(at(40, 230, 2) > 240 && at(40, 230, 0) < 15, "upload bottom-left blue quadrant");
    }
    // Through-mode clear sprites fill the guest framebuffer with a known color.
    gpu::DrawCall clear{};
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.through = true;
    clear.clear_mode = true;
    clear.clear_flags = 7;
    clear.target.color_address = framebuffer;
    clear.target.color_stride = 512;
    clear.target.color_format = 3;
    clear.target.depth_address = 0x04088000;
    clear.target.depth_stride = 512;
    clear.viewport.scissor_x2 = 479;
    clear.viewport.scissor_y2 = 271;
    gpu::Vertex a, b;
    a.position = {0, 0, 0, 1};
    b.position = {480, 272, 65535, 1};
    a.color = b.color = 0xff3366cc;
    clear.has_vertex_color = true;
    clear.vertices = {a, b};
    renderer.begin_frame();
    renderer.begin_display_list();
    renderer.submit(clear, memory);
    expect(renderer.present(framebuffer), "GE clear frame presents");
    expect(renderer.read_frame(pixels, width, height), "GE clear framebuffer reads");
    if (pixels.size() > 4) {
        expect(pixels[0] == 0xcc && pixels[1] == 0x66 && pixels[2] == 0x33 && pixels[3] == 255,
            "GE clear keeps channel order");
    }
    renderer.read_back_framebuffer(framebuffer, memory);
    expect(memory.load32(framebuffer) == 0xff3366cc, "GE block transfer source sees GPU framebuffer contents");
    renderer.present(framebuffer);
    const std::array<std::uint32_t, 4> packed_magenta{0xf81f, 0xfc1f, 0xff0f, 0xffff00ff};
    for (std::uint32_t format = 0; format < packed_magenta.size(); ++format) {
        clear.target.color_format = format;
        for (auto &v : clear.vertices) v.color = 0xffff00ff;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        expect(renderer.present(framebuffer), "each PSP framebuffer format presents");
        renderer.read_back_framebuffer(framebuffer, memory);
        const auto actual = format == 3 ? memory.load32(framebuffer) : memory.load16(framebuffer);
        expect(actual == packed_magenta[format], "framebuffer readback packs 5650/5551/4444/8888 exactly");
        renderer.present(framebuffer);
    }
    clear.target.color_format = 3;
    renderer.set_internal_scale(2);
    renderer.begin_frame();
    renderer.present(framebuffer);
    expect(renderer.target_size() == std::array<std::uint32_t, 2>{960, 544}, "internal scale resizes render targets");
    renderer.set_internal_scale(1);
    renderer.set_sharp_screen(true);
    renderer.set_sharp_textures(true);
    renderer.set_aspect(settings::Aspect::Original);
    expect(renderer.game_aspect() > 1.76f && renderer.game_aspect() < 1.77f, "original guest aspect fixed");
    renderer.set_texture_pack(false);
    expect(renderer.texture_pack_status() == "Off", "disabled texture pack status");
    expect(
        !renderer.device_name().empty() && !renderer.device_summary().empty(), "real Vulkan device identity reported");
}
void free_camera_lifecycle_contracts() {
    psprecomp::Runtime runtime;
    auto &memory = runtime.memory();
    auto &player = settings::current();
    player.free_camera = true;
    player.free_camera_speed = 100.0f;
    camera::FreeCameraRequest request;
    request.toggle = true;
    camera::free_camera_update(runtime, request, 0.1f);
    expect(!camera::free_camera_active(), "free camera rejects absent game camera");
    constexpr std::uint32_t object = 0x08900000u;
    memory.store32(0x08A2F958u, object);
    auto store = [&](std::uint32_t offset, float value) {
        memory.store32(object + offset, std::bit_cast<std::uint32_t>(value));
    };
    store(0, 30.0f);
    store(4, 65000.0f);
    store(8, 480.0f / 272.0f);
    store(12, 0.8722222f);
    const auto original = camera::view_of_pose({{10, 20, 30}, 0, 0});
    for (std::uint32_t i = 0; i < original.size(); ++i) store(0xf50u + i * 4, original[i]);
    camera::free_camera_update(runtime, request, 0.1f);
    expect(camera::free_camera_active() && !camera::free_camera_status().paused,
        "valid public camera object starts free camera unpaused");
    request = {};
    request.input.forward = 1;
    camera::free_camera_update(runtime, request, 0.1f);
    auto hook = camera::free_camera_view_hook(memory);
    expect(bool(hook), "active camera installs view hook");
    gpu::DrawCall moved, other;
    moved.view = original;
    other.view = original;
    other.view[12] += 99;
    if (hook) {
        hook(moved);
        hook(other);
    }
    const auto pose = camera::pose_of_view(moved.view);
    expect(pose && std::abs(pose->eye[2] - 40.0f) < 0.001f,
        "free camera moves matching game view by speed times elapsed seconds");
    expect(other.view[12] == original[12] + 99, "unrelated view remains unchanged");
    camera::free_camera_frame_end(runtime);
    const auto status = camera::free_camera_status();
    expect(status.moved_draws == 1 && status.other_draws == 1,
        "frame end publishes exact moved and untouched draw counts");
    ui::draw_over_game();
    auto *camera_window = ImGui::FindWindowByName("##freecam");
    expect(camera_window && camera_window->Active && camera_window->DrawList->VtxBuffer.Size > 0,
        "active free camera draws its real status indicator over the game");
    ui::Layer::get().renderer().present_ui(true);
    request = {};
    request.pause = true;
    request.speed_steps = 100;
    camera::free_camera_update(runtime, request, 0);
    expect(camera::free_camera_status().paused && camera::free_camera_status().speed == settings::kMaxFreeCameraSpeed,
        "photo pause and maximum speed clamp apply");
    ui::draw_over_game();
    camera_window = ImGui::FindWindowByName("##freecam");
    expect(camera_window && camera_window->Active && camera_window->DrawList->VtxBuffer.Size > 0,
        "photo mode keeps the free-camera status visible");
    ui::Layer::get().renderer().present_ui(true);
    request.speed_steps = -100;
    camera::free_camera_update(runtime, request, 0);
    expect(!camera::free_camera_status().paused && camera::free_camera_status().speed == settings::kMinFreeCameraSpeed,
        "second pause resumes and minimum speed clamps");
    request = {};
    request.reset = true;
    camera::free_camera_update(runtime, request, 0);
    moved.view = original;
    camera::free_camera_view_hook(memory)(moved);
    expect(camera::same_uploaded(moved.view, original), "reset restores original game pose");
    player.free_camera = false;
    camera::free_camera_update(runtime, {}, 0);
    expect(!camera::free_camera_active() && !camera::free_camera_status().paused,
        "disabling free camera leaves active and photo state");
    expect(player.free_camera_speed == settings::kMinFreeCameraSpeed,
        "leaving persists chosen camera speed in sandbox settings");
}

void keyboard_contracts(gpu::VulkanRenderer &renderer) {
    auto &layer = ui::Layer::get();
    expect(layer.attach(renderer), "real ImGui Vulkan layer attaches");
    if (!layer.attached()) return;
    layer.set_interactive(true);
    auto frame = [&]() {
        layer.begin_frame();
        ui::text_input_frame();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto press = [&](ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        frame();
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    std::optional<std::string> result;
    int callbacks{};
    ui::TextInputRequest request;
    request.title = "Synthetic nickname";
    request.initial = "A!B";
    request.max_length = 4;
    request.allowed = [](char32_t c) { return c >= U'A' && c <= U'Z'; };
    ui::open_text_input(request, [&](auto text) {
        ++callbacks;
        result = std::move(text);
    });
    frame();
    ImGui::GetIO().AddInputCharactersUTF8("C!DE");
    frame();
    press(ImGuiKey_Enter);
    expect(result == "ABCD" && callbacks == 1 && !ui::text_input_open(),
        "keyboard filters disallowed characters and truncates at character limit");
    request.initial = "ABCD";
    request.allowed = nullptr;
    request.max_length = 8;
    ui::open_text_input(request, [&](auto text) {
        ++callbacks;
        result = std::move(text);
    });
    frame();
    press(ImGuiKey_Home);
    press(ImGuiKey_Delete);
    press(ImGuiKey_End);
    press(ImGuiKey_Backspace);
    press(ImGuiKey_LeftArrow);
    ImGui::GetIO().AddInputCharactersUTF8("X");
    frame();
    press(ImGuiKey_Enter);
    expect(result == "BXC" && callbacks == 2, "keyboard home/end/delete/backspace/cursor insertion contract");
    ui::open_text_input(request, [&](auto text) {
        ++callbacks;
        result = std::move(text);
    });
    ui::cancel_text_input();
    ui::cancel_text_input();
    expect(!result && callbacks == 3, "cancel returns null once");
    ui::open_text_input(request, [&](auto text) {
        ++callbacks;
        result = std::move(text);
    });
    ui::open_text_input(request, {});
    expect(!result && callbacks == 4 && ui::text_input_open(), "replacement cancels existing keyboard");
    ui::cancel_text_input();
    expect(ui::printable_ascii(U' ') && ui::printable_ascii(U'~') && !ui::printable_ascii(U'\n') &&
            !ui::printable_ascii(U'\u00e9'),
        "printable ASCII boundaries");
    expect(ui::hunter_name_character(U'A') && ui::hunter_name_character(U'9') && !ui::hunter_name_character(U'%'),
        "hunter name allowed set");
    request.initial = "A\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
    request.allowed = [](char32_t) { return true; };
    request.max_length = 4;
    ui::open_text_input(request, [&](auto text) { result = std::move(text); });
    frame();
    ImGui::GetIO().AddInputCharactersUTF8("Z");
    frame();
    press(ImGuiKey_Enter);
    expect(result == request.initial,
        "UTF-8 one/two/three/four-byte characters roundtrip and character limit rejects overflow");
    ui::open_text_input(request, [&](auto text) { result = std::move(text); });
    frame();
    press(ImGuiKey_Backspace);
    press(ImGuiKey_Enter);
    expect(result == "A\xc3\xa9\xe2\x82\xac", "backspace removes one Unicode character rather than one byte");

    layer.set_interactive(false);
}

// A top-down camera sees a white caster over a white clearing. The guest decal
// samples transparent texels, so any dark pixel comes from the projected mesh.
void actor_shadow_pixel_contracts(gpu::VulkanRenderer &renderer) {
    renderer.set_internal_scale(1);
    renderer.set_frame_rate(settings::FrameRate::Fps30);
    renderer.set_frame_rate_auto(false);
    psprecomp::GuestMemory memory;
    gpu::DrawCall clear{};
    clear.through = clear.clear_mode = clear.has_vertex_color = true;
    clear.clear_flags = 7u;
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.target.color_address = 0x04000000u;
    clear.target.color_format = 3u;
    clear.target.depth_address = 0x04088000u;
    clear.vertices.resize(2);
    clear.vertices[1].position = {480, 272, 65535, 1};

    gpu::DrawCall actor{};
    actor.target = clear.target;
    actor.world[0] = actor.world[5] = actor.world[10] = actor.world[15] = 1;
    actor.view[0] = actor.view[6] = actor.view[9] = actor.view[15] = 1;
    actor.view[14] = -100;
    actor.projection[0] = actor.projection[5] = 2;
    actor.projection[10] = actor.projection[11] = -1;
    actor.projection[14] = -1;
    actor.viewport.x_scale = actor.viewport.x_offset = 240;
    actor.viewport.y_scale = -136;
    actor.viewport.y_offset = 136;
    actor.depth.test_enabled = true;
    actor.depth.function = 1; // always
    actor.primitive = gpu::PrimitiveType::Triangles;
    actor.vertex_type = 1u << 9u;
    actor.vertices.resize(3);
    actor.vertices[0].position = {-20, 10, -20, 1};
    actor.vertices[1].position = {20, 10, -20, 1};
    actor.vertices[2].position = {-20, 10, 20, 1};

    auto decal = actor;
    decal.primitive = gpu::PrimitiveType::TriangleStrip;
    decal.vertex_type = 0x122;
    decal.primitive_count = 4;
    decal.material_color = 0xcc000000;
    decal.blend = {true, 2, 3, 0};
    decal.depth.write_enabled = false;
    decal.texture.enabled = decal.texture.alpha_from_texture = true;
    decal.texture.address = 0x08070000;
    decal.texture.width = decal.texture.height = decal.texture.buffer_width = 64;
    decal.texture.format = gpu::TextureFormat::Rgba8888;
    decal.vertices.resize(4);
    for (unsigned i = 0; i < 4; ++i) decal.vertices[i].position = {float(i % 2) * 20, 0, float(i / 2) * 20, 1};

    auto &s = settings::current();
    const auto previous = s.shadows;
    const auto previous_soft = s.soft_shadows;
    const auto previous_opacity = s.shadow_opacity;
    s.shadow_opacity = 100;
    const auto capture = [&](settings::ShadowQuality quality, unsigned soft, const gpu::DrawCall *floor = nullptr) {
        s.shadows = quality;
        s.soft_shadows = soft;
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        if (floor) renderer.submit(*floor, memory);
        renderer.submit(actor, memory);
        renderer.submit(decal, memory);
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        expect(renderer.present(clear.target.color_address) && renderer.read_frame(pixels, width, height) &&
                width == 480 && height == 272,
            "shadow contract reads the native render target");
        std::array<unsigned, 256> histogram{};
        for (size_t i = 0; i < pixels.size(); i += 4) ++histogram[pixels[i]];
        return histogram;
    };
    const auto original = capture(settings::ShadowQuality::Default, false);
    const auto sharp = capture(settings::ShadowQuality::Low, false);
    const auto soft = capture(settings::ShadowQuality::Low, true);
    expect(original[255] == 480 * 272 && original == capture(settings::ShadowQuality::Default, true),
        "default and restored default keep the transparent game decal");
    expect(sharp[153] > 1000 && soft[153] > 1000, "hard and soft shadows render the dense silhouette interior");
    unsigned hard_ramp = 0, soft_ramp = 0;
    for (unsigned shade = 160; shade <= 245; ++shade) {
        hard_ramp += sharp[shade];
        soft_ramp += soft[shade];
    }
    expect(hard_ramp == 0 && soft_ramp > 100, "only soft edges produce a gradual opacity ramp");

    s.shadow_opacity = 50;
    const auto half = capture(settings::ShadowQuality::Ultra, 0);
    expect(half[204] > 1000 && half[153] == 0, "half opacity halves the Ultra shadow darkening");
    s.shadow_opacity = 0;
    expect(capture(settings::ShadowQuality::High, 3) == original, "zero opacity suppresses the projected shadow");
    s.shadow_opacity = 100;
    unsigned previous_ramp = soft_ramp;
    for (unsigned level : {2u, 3u}) {
        const auto blurred = capture(settings::ShadowQuality::Low, level);
        unsigned ramp = 0;
        for (unsigned shade = 160; shade <= 245; ++shade) ramp += blurred[shade];
        expect(ramp > previous_ramp && blurred[153] > 0, "wider filters grow the ramp and keep an opaque core");
        previous_ramp = ramp;
    }

    // A moved screen-space sprite stays white over a darkened scene. Check
    // both positions and the no-HUD path, with and without FXAA.
    const auto before_effects = s;
    s.shadows = settings::ShadowQuality::Default;
    s.color_correction = true;
    s.brightness = 50;
    s.saturation = s.contrast = s.color_temperature = 100;
    for (int x : {16, 368, -1}) {
        s.fxaa = x != 16;
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(actor, memory);
        if (x >= 0) {
            auto sprite = clear;
            sprite.clear_mode = false;
            sprite.clear_flags = 0;
            sprite.vertices[0].position = {float(x), 20, 0, 1};
            sprite.vertices[1].position = {float(x + 32), 52, 0, 1};
            renderer.submit(sprite, memory);
        }
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        const bool ok = renderer.present(clear.target.color_address) && renderer.read_frame(pixels, width, height) &&
            width == 480 && height == 272 && pixels.size() == 480 * 272 * 4;
        expect(ok && std::abs(int(pixels[(32 * 480 + 120) * 4]) - 128) <= 1,
            "brightness is applied once to the world with or without a HUD");
        if (x >= 0)
            expect(
                ok && pixels[(32 * 480 + x + 12) * 4] == 255, "screen-space sprites retain their color after a move");
    }
    // Presets act on the finished game image, including a moved HUD sprite.
    // Re-read the same frame to exercise pause and changes without a new draw.
    s.brightness = 100;
    s.fxaa = false;
    renderer.begin_frame();
    renderer.begin_display_list();
    renderer.submit(clear, memory);
    renderer.submit(actor, memory);
    auto patch = clear;
    patch.clear_mode = false;
    patch.clear_flags = 0;
    int left = 300;
    for (auto color : {0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xff808080u}) {
        patch.vertices[0].position = {float(left), 20, 0, 1};
        patch.vertices[1].position = {float(left + 32), 52, 0, 1};
        for (auto &vertex : patch.vertices) vertex.color = color;
        renderer.submit(patch, memory);
        left += 40;
    }
    expect(renderer.present(clear.target.color_address), "present a synthetic HUD for color assist");
    using Preset = settings::ColorPreset;
    const auto sample = [&](Preset preset, int x, int channel) {
        s.color_preset = preset;
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        if (!renderer.read_frame(pixels, width, height) || width != 480 || height != 272) return -1;
        return int(pixels[(32 * width + x) * 4 + channel]);
    };
    s.color_strength = 100;
    expect(sample(Preset::Protan, 316, 2) == 255 && sample(Preset::Deutan, 356, 2) == 255 &&
            sample(Preset::Tritan, 396, 0) == 255,
        "color assist adds a contrasting channel to red, green or blue HUD markers");
    for (auto mode : {Preset::Protan, Preset::Deutan, Preset::Tritan})
        expect(sample(mode, 436, 0) == 128 && sample(mode, 436, 2) == 128, "assist preserves gray");
    s.color_strength = 50;
    expect(std::abs(sample(Preset::Protan, 316, 2) - 128) <= 1, "preset strength blends with the original");
    s.color_strength = 0;
    expect(sample(Preset::Protan, 316, 2) == 0 && sample(Preset::Tritan, 396, 0) == 0 &&
            sample(Preset::CustomRGB, 436, 0) == 128,
        "zero strength and neutral RGB preserve the original");
    s.red_gain = 50;
    s.green_gain = 0;
    s.blue_gain = 200;
    expect(sample(Preset::CustomRGB, 436, 0) == 64 && sample(Preset::CustomRGB, 436, 1) == 0 &&
            sample(Preset::CustomRGB, 436, 2) == 255 && std::abs(sample(Preset::CustomRGB, 120, 0) - 128) <= 1,
        "RGB affects the scene and HUD once per presentation without compounding");
    s.color_correction = false;
    expect(sample(Preset::CustomRGB, 436, 0) == 128, "turning off correction restores the unmodified frame");
    s = before_effects;

    // Draw an opaque inclined floor with a flat original foot sprite. A shadow
    // left at foot height intersects the floor and loses the uphill half.
    auto floor = actor;
    floor.vertex_type = 0x11a;
    floor.texture.enabled = true;
    floor.texture.address = 0x08078000;
    floor.texture.width = floor.texture.height = floor.texture.buffer_width = 1;
    floor.texture.format = gpu::TextureFormat::Rgba8888;
    memory.store32(floor.texture.address, 0xffffffffu);
    floor.vertices[0].position = {-90, -47, -80, 1};
    floor.vertices[1].position = {90, 43, -80, 1};
    floor.vertices[2].position = {0, -2, 90, 1};
    actor.depth.function = 0; // keep the test caster out of the color and depth images
    decal.depth.function = 5; // less or equal, as in the game's actor decals
    for (auto &v : decal.vertices) v.position[1] = 0.5f * v.position[0];
    const auto expected = capture(settings::ShadowQuality::Low, false, &floor);
    for (auto &v : decal.vertices) v.position[1] = 0;
    (void)capture(settings::ShadowQuality::Default, false, &floor);
    (void)capture(settings::ShadowQuality::Low, false, &floor);
    const auto fitted = capture(settings::ShadowQuality::Low, false, &floor);
    expect(expected[153] > 1000 && std::abs(int(fitted[153]) - int(expected[153])) < 16,
        "a flat foot sprite on an incline casts the same visible silhouette as an explicitly sloped decal");

    // A V-shaped trail cuts through both ends of a planar silhouette.
    // Compare the visible pixels to the same geometry without occlusion.
    floor.vertices.clear();
    for (int side : {-1, 1}) {
        for (auto corner : {0, 1, 2, 2, 1, 3}) {
            gpu::Vertex v{};
            const float x = corner & 1 ? 90.f * side : 0.f;
            v.position = {x, .45f * std::abs(x) - 2.f, corner & 2 ? 90.f : -90.f, 1};
            floor.vertices.push_back(v);
        }
    }
    floor.primitive_count = static_cast<std::uint32_t>(floor.vertices.size());
    (void)capture(settings::ShadowQuality::Default, false, &floor);
    (void)capture(settings::ShadowQuality::Low, false, &floor);
    const auto folded = capture(settings::ShadowQuality::Low, false, &floor);
    decal.depth.function = 1;
    const auto unoccluded = capture(settings::ShadowQuality::Low, false, &floor);
    expect(unoccluded[153] > 1000 && folded[153] == unoccluded[153],
        "the terrain fold does not occlude any pixels of the fitted actor shadow");

    // No original decal in water. A degenerate strip identifies the ripple
    // without coloring the framebuffer, so only the water shadow darkens it.
    auto ring = decal;
    ring.primitive_count = 25;
    ring.vertices.assign(25, gpu::Vertex{});
    ring.texture.width = ring.texture.buffer_width = 128;
    ring.material_color = 0x33ffffff;
    ring.world[13] = 9;
    auto hud = clear;
    hud.clear_mode = false;
    hud.vertices[1].position = {2, 2, 0, 1};
    const auto water_pixels = [&](bool ripple) {
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(actor, memory);
        if (ripple) renderer.submit(ring, memory);
        renderer.submit(hud, memory);
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        expect(renderer.present(clear.target.color_address) && renderer.read_frame(pixels, width, height),
            "water shadow is readable after the HUD boundary");
        unsigned count = 0;
        for (size_t i = 0; i < pixels.size(); i += 4)
            if (pixels[i] >= 223 && pixels[i] <= 225) ++count;
        return count;
    };
    s.shadows = settings::ShadowQuality::Default;
    expect(water_pixels(true) == 0, "default mode keeps water unchanged");
    s.shadows = settings::ShadowQuality::Low;
    const auto wet = water_pixels(true);
    expect(wet > 1000 && wet == water_pixels(false), "a faint shadow remains visible between ripple effects");
    s.shadows = previous;
    s.soft_shadows = previous_soft;
    s.shadow_opacity = previous_opacity;
}

void opaque_alpha_contracts(gpu::VulkanRenderer &renderer) {
    renderer.set_frame_rate_auto(false);
    renderer.set_frame_rate(settings::FrameRate::Fps30);
    renderer.set_sharp_textures(false);
    renderer.set_texture_pack(false);
    // Compare with the pre-optimization pipeline on this GPU. Perspective
    // interpolation can put a constant vertex alpha just below one, so an
    // untested draw is not an oracle for a strict GEQUAL255 comparison.
    const char *previous_rollback = std::getenv("MHP3RD_NO_OPAQUE_DRAWS");
    const std::optional<std::string> rollback =
        previous_rollback ? std::optional<std::string>(previous_rollback) : std::nullopt;
    set_environment("MHP3RD_NO_OPAQUE_DRAWS", "1");
    gpu::VulkanRenderer reference;
    std::string reference_error;
    const bool reference_ready = reference.initialize({"Yakumo opacity reference"}, reference_error);
    if (rollback)
        set_environment("MHP3RD_NO_OPAQUE_DRAWS", rollback->c_str());
    else
        clear_environment("MHP3RD_NO_OPAQUE_DRAWS");
    expect(reference_ready, "opacity reference initializes the actual rollback renderer");
    if (!reference_ready) {
        std::cerr << reference_error << '\n';
        return;
    }
    SDL_HideWindow(reference.window());
    reference.set_frame_rate_auto(false);
    reference.set_frame_rate(settings::FrameRate::Fps30);
    reference.set_sharp_textures(false);
    reference.set_texture_pack(false);
    psprecomp::GuestMemory memory;
    gpu::DrawCall clear{};
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.through = clear.clear_mode = clear.has_vertex_color = true;
    clear.clear_flags = 7u;
    clear.target.color_address = 0x04000000u;
    clear.target.color_stride = clear.target.depth_stride = 512u;
    clear.target.color_format = 3u;
    clear.target.depth_address = 0x04088000u;
    clear.viewport.scissor_x2 = 479u;
    clear.viewport.scissor_y2 = 271u;
    gpu::Vertex lo{}, hi{};
    lo.position = {0, 0, 0, 1};
    hi.position = {480, 272, 65535, 1};
    constexpr std::uint32_t background = 0x7147391du;
    lo.color = hi.color = background;
    clear.vertices = {lo, hi};
    auto draw = clear;
    draw.clear_mode = draw.through = false;
    draw.primitive = gpu::PrimitiveType::Triangles;
    draw.vertices.resize(3u);
    const std::array<std::array<float, 3>, 3> positions{
        {{-0.75f, -0.75f, -1.0f}, {1.5f, -1.5f, -2.0f}, {0.0f, 3.0f, -4.0f}}};
    const std::array<std::array<float, 2>, 3> uv{{{0.1f, 0.1f}, {0.9f, 0.1f}, {0.5f, 0.9f}}};
    for (std::size_t i = 0; i < draw.vertices.size(); ++i) {
        draw.vertices[i].position = {positions[i][0], positions[i][1], positions[i][2], 1};
        draw.vertices[i].texcoord = uv[i];
        draw.vertices[i].color = 0xffcf5b92u;
    }
    for (auto matrix : {&draw.world, &draw.view, &draw.projection, &draw.texture_matrix}) {
        matrix->fill(0.0f);
        (*matrix)[0] = (*matrix)[5] = (*matrix)[10] = (*matrix)[15] = 1.0f;
    }
    // Synthetic submissions use fresh versions, just as GE register writes do.
    draw.environment_version = draw.material_version = 0x10000u;
    draw.projection[10] = -1.020202f;
    draw.projection[11] = -1.0f;
    draw.projection[14] = -0.2020202f;
    draw.projection[15] = 0.0f;
    draw.viewport.x_scale = draw.viewport.x_offset = 240.0f;
    draw.viewport.y_scale = -136.0f;
    draw.viewport.y_offset = 136.0f;
    draw.texture.enabled = true;
    draw.texture.address = 0x08070000u;
    draw.texture.width = draw.texture.height = draw.texture.buffer_width = 2u;
    draw.texture.format = gpu::TextureFormat::Rgba8888;
    const std::array<std::uint32_t, 4> texture{0xff204080u, 0xffc04020u, 0xff70b030u, 0xffd07090u};
    const auto put_texture = [&](std::uint32_t alpha) {
        for (std::uint32_t i = 0; i < texture.size(); ++i)
            memory.store32(draw.texture.address + 4u * i, (texture[i] & 0x00ffffffu) | (alpha << 24u));
    };
    const auto capture_with = [&](gpu::VulkanRenderer &target, const gpu::DrawCall &submitted) {
        target.begin_frame();
        target.begin_display_list();
        target.submit(clear, memory);
        target.submit(submitted, memory);
        expect(target.present(clear.target.color_address), "opacity contract presents its synthetic target");
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        expect(target.read_frame(pixels, width, height) && width == 480u && height == 272u,
            "opacity contract reads the complete native target");
        return pixels;
    };
    const auto capture = [&](const gpu::DrawCall &submitted) { return capture_with(renderer, submitted); };
    put_texture(255u);
    // Keep exact independent color checks where alpha comes from the opaque
    // texture alone, and exact rollback comparisons for interpolated vertex alpha.
    for (std::uint32_t function = 0u; function <= 4u; ++function) {
        draw.texture.function = function;
        draw.alpha_test.enabled = draw.blend.enabled = false;
        const auto untested = capture_with(reference, draw);
        std::size_t covered = 0u;
        for (std::size_t i = 3u; i < untested.size(); i += 4u) covered += untested[i] == 255u;
        expect(covered > 2000u, "opacity reference covers a nonempty perspective triangle");
        draw.blend.enabled = true;
        draw.blend.source_factor = 2u;
        draw.blend.destination_factor = 3u;
        draw.blend.equation = 0u;
        draw.alpha_test.enabled = true;
        for (const auto comparison : {std::array<std::uint32_t, 2>{7u, 128u}, {7u, 192u}, {7u, 255u}, {2u, 255u}}) {
            draw.alpha_test.function = comparison[0];
            draw.alpha_test.reference = comparison[1];
            const auto expected = capture_with(reference, draw);
            if (function >= 3u)
                expect(expected == untested, "opaque sampled alpha passes without changing independent RGBA");
            const auto actual = capture(draw);
            if (actual != expected) {
                std::size_t changed = 0u;
                for (std::size_t i = 0u; i + 3u < actual.size() && i + 3u < expected.size(); i += 4u) {
                    if (std::equal(actual.begin() + i, actual.begin() + i + 4u, expected.begin() + i)) continue;
                    if (changed++ == 0u) {
                        std::cerr << "Opacity pixel mismatch: texture function " << function << ", alpha function "
                                  << comparison[0] << ", reference " << comparison[1] << ", pixel " << i / 4u
                                  << ", expected/actual RGBA";
                        for (std::size_t channel = 0u; channel < 4u; ++channel)
                            std::cerr << ' ' << static_cast<unsigned>(expected[i + channel]) << '/'
                                      << static_cast<unsigned>(actual[i + channel]);
                        std::cerr << '\n';
                    }
                }
                std::cerr << "Opacity differing pixels: " << changed << '\n';
            }
            expect(actual == expected,
                "opaque filtered/perspective fragment preserves the original pipeline's exact RGBA");
        }
    }
    draw.texture.function = 3u;
    draw.alpha_test.function = 7u;
    draw.alpha_test.reference = 192u;
    put_texture(0u);
    const auto transparent = capture(draw);
    bool retained = !transparent.empty();
    for (std::size_t i = 0; i < transparent.size(); ++i)
        retained &= transparent[i] == static_cast<std::uint8_t>(background >> (8u * (i % 4u)));
    expect(retained, "opaque-to-transparent texture recreation retains destination after alpha rejection");
    put_texture(255u);
    auto oracle = draw;
    oracle.alpha_test.enabled = oracle.blend.enabled = false;
    expect(capture(draw) == capture(oracle), "returning to a cached opaque image restores the correct alpha proof");

    draw.texture.enabled = false;
    draw.alpha_test.enabled = false;
    draw.texture.function = 0u;
    draw.lighting_enabled = false;
    // A single nonopaque vertex prevents the proof. Perspective interpolation
    // produces partial alpha, so compare RGB to independently evaluated blending.
    draw.vertices[0].color &= 0x80ffffffu;
    draw.blend.enabled = false;
    const auto source = capture(draw);
    draw.blend.enabled = true;
    const auto blended = capture(draw);
    const std::size_t centre = (150u * 480u + 240u) * 4u;
    expect(source.size() > centre + 3u && blended.size() > centre + 3u,
        "translucent vertex contract has an interior sample");
    if (source.size() > centre + 3u && blended.size() > centre + 3u) {
        const double alpha = static_cast<double>(source[centre + 3u]) / 255.0;
        expect(alpha > 0.5 && alpha < 1.0, "unequal-W triangle interpolates a genuinely partial vertex alpha");
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            const double destination = (background >> (8u * channel)) & 255u;
            const int expected =
                static_cast<int>(std::lround(source[centre + channel] * alpha + destination * (1.0 - alpha)));
            expect(std::abs(static_cast<int>(blended[centre + channel]) - expected) <= 1,
                "partial vertex alpha preserves source-alpha RGB blending over a nonblack destination");
        }
        expect(blended[centre + 3u] == source[centre + 3u], "blend alpha remains the source alpha");
    }
    // Lit alpha chooses material or vertex ambient, and multiplies global ambient.
    for (const std::uint32_t global_alpha : {254u, 255u}) {
        for (const std::uint32_t material_alpha : {128u, 255u}) {
            for (const std::uint32_t update : {0u, 1u}) {
                draw.lighting_enabled = true;
                ++draw.environment_version;
                ++draw.material_version;
                draw.lighting.ambient_color = 0x00ffffffu;
                draw.lighting.ambient_alpha = global_alpha;
                draw.lighting.material_update = update;
                draw.material_color = (material_alpha << 24u) | 0x00cf5b92u;
                for (auto &v : draw.vertices) v.color = 0xffcf5b92u;
                const auto pixels = capture(draw);
                const auto selected_alpha = update == 1u ? 255u : material_alpha;
                const int expected = static_cast<int>(std::lround(global_alpha * selected_alpha / 255.0));
                if (pixels.size() > centre + 3u)
                    expect(std::abs(static_cast<int>(pixels[centre + 3u]) - expected) <= 1,
                        "lit alpha preserves ambient multiplication and material-update selection boundaries");
            }
        }
    }
}

void hud_preview_contracts(gpu::VulkanRenderer &renderer, const psprecomp::GuestMemory &memory,
    const gpu::DrawCall &clear, const gpu::DrawCall &draw, const auto &pixel) {
    using Rate = settings::FrameRate;
    auto preview = draw;
    for (auto &v : preview.vertices) v.color = 0xff00ff00;
    const auto game_flip = [&] {
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        return renderer.present(clear.target.color_address);
    };
    const auto edit = [&](int index) {
        preview.world[12] = static_cast<float>(index) * 0.001f;
        renderer.begin_frame(gpu::VulkanRenderer::FrameKind::Ui);
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(preview, memory);
        const bool recording = renderer.skinning_replay();
        renderer.present_ui(true);
        return recording;
    };
    for (const auto rate : {Rate::Fps30, Rate::Fps60, Rate::Fps120}) {
        renderer.set_frame_rate(rate);
        const bool direct = rate == Rate::Fps30;
        const std::size_t draws = direct ? 0u : 2u;
        game_flip();
        game_flip();
        renderer.pause_interpolation();
        renderer.set_game_input(false);
        const auto before = renderer.frames_presented();
        renderer.present_ui(true);
        bool recorded = false;
        std::size_t max_draws{}, max_groups{};
        for (int i = 0; i < 100; ++i) {
            recorded |= edit(i);
            const auto counts = renderer.replay_counts();
            max_draws = std::max(max_draws, counts.pending_draws);
            max_groups = std::max(max_groups, counts.pending_groups);
        }
        std::cout << "HUD preview at " << renderer.frame_rate_now() << " FPS, peak pending draws " << max_draws
                  << ", groups " << max_groups << '\n';
        expect(!recorded && !max_draws && !max_groups, "held redraws never record replay geometry");
        expect(renderer.frames_presented() == before && pixel() == 0xff00ff00,
            "edits change the held target without advancing gameplay");
        const auto held = renderer.replay_counts();
        expect(held.older_draws == draws && held.newer_draws == draws, "the paused gameplay pair survives editing");
        // A running menu still owns input at the first flip.
        for (int i = 0; i < 2; ++i) {
            expect(game_flip() == direct, "gameplay resumes at the selected rate");
            const auto resumed = renderer.replay_counts();
            expect(resumed.older_draws == draws && resumed.newer_draws == draws,
                "resumed pairs contain only the two gameplay draws per frame");
            renderer.set_game_input(true);
        }
        expect(renderer.frames_presented() == before + 2 && pixel() == 0xff2255cc,
            "the first two resumed flips restore the gameplay image");
    }
    renderer.set_still(true);
    expect(!edit(0) && game_flip(), "a nested HUD preview leaves photo mode presenting directly");
    renderer.set_still(false);
    expect(!game_flip(), "leaving photo mode restores interpolation");
}

void primitive_contracts(gpu::VulkanRenderer &renderer, bool hud_preview = false) {
    const bool trace_fb = std::getenv("MHP3RD_TRACE_FB_TEXTURES") != nullptr;
    const bool trace_3d = std::getenv("MHP3RD_TRACE_3D") != nullptr;
    std::ostringstream trace;
    struct RestoreTrace {
        std::streambuf *previous;
        ~RestoreTrace() {
            if (previous) std::cout.rdbuf(previous);
        }
    } restore{trace_fb || trace_3d ? std::cout.rdbuf(trace.rdbuf()) : nullptr};
    psprecomp::GuestMemory memory;
    gpu::DrawCall clear{};
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.through = true;
    clear.clear_mode = true;
    clear.clear_flags = 7;
    clear.has_vertex_color = true;
    clear.target.color_address = 0x04000000;
    clear.target.color_stride = 512;
    clear.target.color_format = 3;
    clear.target.depth_address = 0x04088000;
    gpu::Vertex lo, hi;
    lo.position = {0, 0, 0, 1};
    hi.position = {480, 272, 65535, 1};
    lo.color = hi.color = 0xff000000;
    clear.vertices = {lo, hi};
    auto draw = clear;
    draw.clear_mode = false;
    auto pixel = [&](std::uint32_t x = 240) {
        std::vector<std::uint8_t> bytes;
        std::uint32_t w{}, h{};
        expect(renderer.read_frame(bytes, w, h), "primitive frame readback succeeds");
        if (bytes.size() < (150 * w + x) * 4 + 4) return std::uint32_t{0};
        const auto at = (150 * w + x) * 4;
        return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
            (static_cast<std::uint32_t>(bytes[at + 2]) << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
    };
    auto vertex = [](float x, float y) {
        gpu::Vertex v;
        v.position = {x, y, 0, 1};
        v.color = 0xff2255cc;
        return v;
    };
    {
        // Consecutive through-mode packets with identical state must keep
        // their vertex order. A scissor change ends the run.
        auto sprite = draw;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(sprite, memory);
        sprite.vertices = {vertex(210, 130), vertex(260, 180)};
        renderer.submit(sprite, memory);
        sprite.viewport.scissor_x2 = 200;
        for (auto &v : sprite.vertices) v.color = 0xff00ff00;
        renderer.submit(sprite, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xff2255cc, "batched sprites preserve order and stop at a scissor change");

        renderer.begin_frame();
        renderer.submit(clear, memory);
        sprite.viewport.scissor_x2 = 479;
        renderer.submit(sprite, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xff000000, "a later screen sprite covers an earlier one in the same batch");
    }
    for (auto primitive : {gpu::PrimitiveType::Triangles, gpu::PrimitiveType::TriangleStrip,
             gpu::PrimitiveType::TriangleFan, gpu::PrimitiveType::Sprites}) {
        draw.primitive = primitive;
        if (primitive == gpu::PrimitiveType::Triangles)
            draw.vertices = {vertex(60, 60), vertex(420, 60), vertex(240, 230)};
        else if (primitive == gpu::PrimitiveType::TriangleStrip)
            draw.vertices = {vertex(60, 60), vertex(420, 60), vertex(60, 230), vertex(420, 230)};
        else if (primitive == gpu::PrimitiveType::TriangleFan)
            draw.vertices = {vertex(60, 60), vertex(420, 60), vertex(420, 230), vertex(60, 230)};
        else
            draw.vertices = {vertex(60, 60), vertex(420, 230)};
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xff2255cc, "through primitive expansion renders specified color at interior pixel");
    }
    // Alpha-test equality boundaries are observable as an exact pixel or
    // untouched clear color, independent of the GPU's framebuffer alpha mode.
    for (auto &v : draw.vertices) v.color = 0x802255cc;
    draw.alpha_test.enabled = true;
    draw.alpha_test.reference = 128;
    const std::array<bool, 8> accepted{true, false, true, false, false, true, false, true};
    for (std::uint32_t function = 0; function < accepted.size(); ++function) {
        draw.alpha_test.function = function;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect((pixel() & 0xffffff) == (accepted[function] ? 0x2255ccu : 0u),
            "alpha comparison accepts or discards equal-reference fragment");
    }
    // Always-passing endpoint comparisons must keep even transparent RGB;
    // adjacent references must still reject the opposite endpoint.
    for (const std::uint32_t alpha : {0u, 128u, 255u}) {
        for (auto &v : draw.vertices) v.color = (alpha << 24u) | 0x2255ccu;
        for (const auto [function, reference] :
            {std::pair{7u, 0u}, std::pair{5u, 255u}, std::pair{7u, 1u}, std::pair{5u, 254u}}) {
            draw.alpha_test.function = function;
            draw.alpha_test.reference = reference;
            renderer.begin_frame();
            renderer.submit(clear, memory);
            renderer.submit(draw, memory);
            renderer.present(0x04000000);
            const bool passes = function == 7u ? alpha >= reference : alpha <= reference;
            expect((pixel() & 0xffffffu) == (passes ? 0x2255ccu : 0u),
                "alpha endpoint specialization preserves transparent RGB and adjacent rejection");
        }
    }
    draw.alpha_test.enabled = false;
    for (auto &v : draw.vertices) v.color = 0xff2255cc;
    draw.blend.enabled = true;
    draw.blend.source_factor = draw.blend.destination_factor = 10;
    draw.blend.fixed_source = draw.blend.fixed_destination = 0xffffff;
    const std::array<std::uint32_t, 5> blended{0x2255cc, 0x2255cc, 0, 0, 0x2255cc};
    for (std::uint32_t equation = 0; equation < blended.size(); ++equation) {
        draw.blend.equation = equation;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect((pixel() & 0xffffff) == blended[equation],
            "blend add/subtract/reverse/min/max preserve specified operands");
    }
    draw.blend.equation = 0;
    draw.blend.destination_factor = 10;
    draw.blend.fixed_destination = 0;
    for (auto &v : draw.vertices) v.color = 0x80404040;
    const std::array<int, 6> source_blended{0, 64, 32, 32, 64, 0};
    for (std::uint32_t factor = 0; factor < source_blended.size(); ++factor) {
        draw.blend.source_factor = factor;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        const auto color = pixel();
        expect(std::abs(static_cast<int>(color & 255) - source_blended[factor]) <= 1 &&
                ((color >> 8) & 255) == (color & 255) && ((color >> 16) & 255) == (color & 255),
            "source blend factor gives documented gray RGB within one UNORM rounding step");
    }
    draw.blend.source_factor = 10;
    draw.blend.fixed_source = 0;
    for (auto &v : clear.vertices) v.color = 0x20404040;
    const std::array<int, 6> destination_blended{16, 48, 32, 32, 8, 56};
    for (std::uint32_t factor = 0; factor < destination_blended.size(); ++factor) {
        draw.blend.destination_factor = factor;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(std::abs(static_cast<int>(pixel() & 255) - destination_blended[factor]) <= 1,
            "destination blend factor scales retained framebuffer by documented operand");
    }
    draw.blend.source_factor = draw.blend.destination_factor = 10;
    draw.blend.fixed_source = 0x808080;
    draw.blend.fixed_destination = 0x7f7f7f;
    for (auto &v : clear.vertices) v.color = 0xff202020;
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect(std::abs(static_cast<int>(pixel() & 255) - 48) <= 1,
        "complementary fixed constants independently mix source gray64 and destination gray32");
    for (auto &v : clear.vertices) v.color = 0xff000000;
    for (auto &v : draw.vertices) v.color = 0xff2255cc;
    draw.blend.enabled = false;
    draw.viewport.scissor_x2 = 200;
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect((pixel() & 0xffffff) == 0, "scissor boundary excludes interior sample outside the allowed region");
    draw.viewport.scissor_x2 = 479;
    draw.primitive = gpu::PrimitiveType::Triangles;
    draw.through = false;
    draw.vertices = {vertex(-0.8f, -0.8f), vertex(0.8f, -0.8f), vertex(0, 0.8f)};
    for (auto matrix : {&draw.world, &draw.view, &draw.projection, &draw.texture_matrix}) {
        matrix->fill(0);
        (*matrix)[0] = (*matrix)[5] = (*matrix)[10] = (*matrix)[15] = 1;
    }
    draw.viewport.x_scale = 240;
    draw.viewport.y_scale = -136;
    draw.viewport.x_offset = 240;
    draw.viewport.y_offset = 136;
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect(pixel() == 0xff2255cc, "transformed triangle uses matrices and PSP viewport");
    for (auto &v : draw.vertices) v.position[2] = -1;
    draw.projection[10] = -1.020202f;
    draw.projection[11] = -1;
    draw.projection[14] = -0.2020202f;
    draw.projection[15] = 0;
    draw.primitive_count = 3;
    renderer.set_frame_rate_auto(false);
    if (hud_preview) return hud_preview_contracts(renderer, memory, clear, draw, pixel);
    renderer.set_frame_rate(settings::FrameRate::Fps60);
    const auto presented_before = renderer.frames_presented();
    const int replay_frames = std::getenv("MHP3RD_CHECK_REPLAY") ? 160 : 16;
    int deferred{};
    for (int frame = 0; frame < replay_frames; ++frame) {
        draw.world[12] = static_cast<float>(frame) * 0.002f;
        draw.lighting_enabled = frame >= 8;
        draw.lighting.material_update = 1;
        draw.lighting.ambient_color = 0x00ffffff;
        draw.lighting.lights[0].enabled = true;
        draw.lighting.lights[0].type = static_cast<std::uint32_t>(frame % 3);
        draw.lighting.lights[0].position = {0, 0, 1};
        draw.lighting.lights[0].direction = {0, 0, -1};
        draw.environment_version = static_cast<std::uint64_t>(frame + 1);
        const auto moment = std::chrono::steady_clock::now();
        renderer.begin_frame();
        expect(renderer.skinning_replay(), "interpolation recording preserves full skinning spans for the older frame");
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        // A repeated draw also exercises replay-group batching.
        renderer.submit(draw, memory);
        if (!renderer.present(0x04000000, moment)) ++deferred;
        renderer.present_due();
        renderer.present_until(moment + std::chrono::milliseconds(33));
    }
    expect(deferred == replay_frames, "60 fps guest flips defer rendering to interpolation schedule");
    expect(renderer.frames_presented() == presented_before + replay_frames && renderer.frame_rate_now() >= 59.0,
        "guest frame counter advances once per flip while interpolation retains requested rate");
    expect(pixel() == 0xff2255cc, "interpolation replay preserves interior opaque triangle color");
    renderer.pause_interpolation();
    renderer.set_still(true);
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    expect(renderer.present(0x04000000), "photo still presents directly instead of interpolating");
    renderer.set_still(false);
    renderer.set_fast_forward(true);
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    renderer.set_fast_forward(false);
    renderer.set_frame_rate(settings::FrameRate::Fps30);
    renderer.set_frame_rate_auto(true);
    expect(!renderer.skinning_replay(), "ordinary 30 FPS rendering can compact sparse skinning again");
    draw.world[12] = 0;
    draw.lighting_enabled = false;
    for (auto &v : draw.vertices) v.position[2] = 0;
    draw.projection[10] = draw.projection[15] = 1;
    draw.projection[11] = draw.projection[14] = 0;
    draw.depth.test_enabled = true;
    const std::array<bool, 8> depth_accepted{false, true, false, true, true, true, false, false};
    for (std::uint32_t function = 0; function < depth_accepted.size(); ++function) {
        draw.depth.function = function;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect((pixel() & 0xffffff) == (depth_accepted[function] ? 0x2255ccu : 0u),
            "depth comparison tests exact ordering against the cleared far plane");
    }
    // Vendor previews place a transparent screen-space sprite between
    // the village and the preview camera to reset depth in the panel only.
    const auto preview_pixel = [&](bool test, bool write, unsigned right) {
        auto village = draw;
        village.depth.function = 5; // less or equal
        auto preview = village;
        for (auto &v : preview.vertices) {
            v.position[2] = .5f;
            v.color = 0xff00ff00;
        }
        auto panel = clear;
        panel.clear_mode = false;
        panel.clear_flags = 0;
        panel.depth = {test, write, 1}; // always
        panel.blend = {true, 2, 3, 0};
        panel.vertices[1].position[2] = 65534;
        panel.vertices[1].color = 0;
        panel.viewport.scissor_x2 = right;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(village, memory);
        renderer.submit(panel, memory);
        renderer.submit(preview, memory);
        renderer.present(clear.target.color_address);
        return pixel() & 0xffffffu;
    };
    expect(preview_pixel(true, true, 300) == 0x00ff00u, "the preview sprite clears the village depth");
    expect(preview_pixel(false, true, 300) == 0x2255ccu, "disabled depth testing preserves the village depth");
    expect(preview_pixel(true, false, 300) == 0x2255ccu, "a read-only sprite preserves the village depth");
    expect(preview_pixel(true, true, 200) == 0x2255ccu, "the depth reset stays inside the preview scissor");
    // A transparent but accepted near fragment still writes depth; removing
    // an always-passing discard must not expose a farther opaque fragment.
    for (const auto [function, reference] : {std::pair{7u, 0u}, std::pair{5u, 255u}}) {
        draw.depth.function = 4; // less
        draw.alpha_test.enabled = true;
        draw.alpha_test.function = function;
        draw.alpha_test.reference = reference;
        for (auto &v : draw.vertices) v.color = 0x002255cc;
        auto farther = draw;
        farther.alpha_test.enabled = false;
        for (auto &v : farther.vertices) {
            v.position[2] = 0.5f;
            v.color = 0xff00ff00;
        }
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.submit(farther, memory);
        renderer.present(0x04000000);
        expect((pixel() & 0xffffffu) == 0x2255ccu,
            "trivial alpha comparison keeps depth writes and farther-fragment occlusion");
    }
    draw.alpha_test.enabled = false;
    for (auto &v : draw.vertices) v.color = 0xff2255cc;
    draw.depth.test_enabled = false;

    draw.fog.enabled = true;
    draw.fog.scale = 1;
    draw.fog.color = 0x000000ff;
    for (const float fog_end : {0.0f, 0.5f, 1.0f}) {
        draw.fog.end = fog_end;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        const auto color = pixel();
        const int red = static_cast<int>(255 * (1 - fog_end) + 204 * fog_end);
        const int green = static_cast<int>(85 * fog_end);
        const int blue = static_cast<int>(34 * fog_end);
        expect(std::abs(static_cast<int>(color & 255) - red) <= 1 &&
                std::abs(static_cast<int>((color >> 8) & 255) - green) <= 1 &&
                std::abs(static_cast<int>((color >> 16) & 255) - blue) <= 1,
            "view-distance fog independently mixes red fog with triangle color at both boundaries and midpoint");
    }
    draw.fog.enabled = false;
    draw.culling_enabled = true;
    std::array<std::uint32_t, 2> culled{};
    for (int winding = 0; winding < 2; ++winding) {
        draw.cull_clockwise = winding != 0;
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        culled[winding] = pixel() & 0xffffff;
    }
    expect((culled[0] == 0 && culled[1] == 0x2255cc) || (culled[0] == 0x2255cc && culled[1] == 0),
        "opposite cull winding admits exactly one orientation of the same transformed triangle");
    draw.culling_enabled = false;

    for (const bool degenerate : {true, false}) {
        draw.indices = degenerate ? std::vector<std::uint16_t>{0, 1, 0} : std::vector<std::uint16_t>{2, 0, 1};
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect((pixel() & 0xffffff) == (degenerate ? 0 : 0x2255cc),
            "decoded indexed geometry obeys repeated versus reordered vertex indices");
    }
    draw.indices.clear();

    // Feed the PSP byte layout directly to the shader vertex decoder.
    std::array<std::uint32_t, 12> raw{};
    const std::array<std::array<float, 3>, 3> positions{{{-0.8f, -0.8f, -1}, {0.8f, -0.8f, -1}, {0, 0.8f, -1}}};
    for (std::size_t i = 0; i < positions.size(); ++i) {
        raw[i * 4] = 0xff2255cc;
        for (std::size_t axis = 0; axis < 3; ++axis)
            raw[i * 4 + axis + 1] = std::bit_cast<std::uint32_t>(positions[i][axis]);
    }
    // CHECK_GPU_DECODE also needs independently specified decoded reference vertices.
    draw.vertices.clear();
    for (const auto &position : positions) {
        auto decoded = vertex(position[0], position[1]);
        decoded.position[2] = position[2];
        draw.vertices.push_back(decoded);
    }
    draw.raw_vertices = reinterpret_cast<const std::uint8_t *>(raw.data());
    draw.raw_count = 3;
    draw.raw_stride = 16;
    draw.vertex_type = (7u << 2) | (3u << 7);
    renderer.begin_frame();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect(pixel() == 0xff2255cc, "raw PSP vertices decode color and float positions on the GPU");
    for (const std::uint32_t index_type : {1u, 2u}) {
        draw.vertex_type = (7u << 2) | (3u << 7) | (index_type << 11);
        for (const bool degenerate : {true, false}) {
            draw.indices = degenerate ? std::vector<std::uint16_t>{0, 1, 0} : std::vector<std::uint16_t>{2, 0, 1};
            renderer.begin_frame();
            renderer.submit(clear, memory);
            renderer.submit(draw, memory);
            renderer.present(0x04000000);
            expect((pixel() & 0xffffff) == (degenerate ? 0 : 0x2255cc),
                "raw indexed geometry obeys normalized PSP byte/word index order and repeated-index degeneracy");
        }
    }
    draw.indices.clear();
    draw.vertex_type = (7u << 2) | (3u << 7);

    draw.projection[10] = -1.020202f;
    draw.projection[11] = -1;
    draw.projection[14] = -0.2020202f;
    draw.projection[15] = 0;
    renderer.set_frame_rate_auto(false);
    renderer.set_frame_rate(settings::FrameRate::Fps60);
    int raw_deferred{};
    for (int frame = 0; frame < 8; ++frame) {
        draw.world[12] = static_cast<float>(frame) * 0.003f;
        draw.lighting_enabled = frame >= 4;
        const auto moment = std::chrono::steady_clock::now();
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        if (!renderer.present(0x04000000, moment)) ++raw_deferred;
        renderer.present_until(moment + std::chrono::milliseconds(33));
    }
    expect(raw_deferred == 8 && pixel() == 0xff2255cc,
        "raw vertex replay schedules all frames and preserves decoded lit color");
    std::array<std::uint32_t, 15> weighted{};
    for (std::size_t i = 0; i < positions.size(); ++i) {
        weighted[i * 5] = std::bit_cast<std::uint32_t>(1.0f);
        weighted[i * 5 + 1] = 0xff2255cc;
        for (std::size_t axis = 0; axis < 3; ++axis)
            weighted[i * 5 + axis + 2] = std::bit_cast<std::uint32_t>(positions[i][axis]);
    }
    std::array<float, 96> bones{};
    for (std::size_t bone = 0; bone < 8; ++bone) bones[bone * 12] = bones[bone * 12 + 4] = bones[bone * 12 + 8] = 1;
    draw.raw_vertices = reinterpret_cast<const std::uint8_t *>(weighted.data());
    draw.raw_stride = 20;
    draw.vertex_type |= 3u << 9;
    draw.bone_matrices = bones.data();
    int weighted_deferred{};
    for (int frame = 0; frame < 8; ++frame) {
        bones[9] = static_cast<float>(frame) * 0.004f;
        for (std::size_t i = 0; i < positions.size(); ++i) draw.vertices[i].position[0] = positions[i][0] + bones[9];
        const auto moment = std::chrono::steady_clock::now();
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        if (!renderer.present(0x04000000, moment)) ++weighted_deferred;
        // Allow several 60 Hz presents so animated bones also exercise an intermediate replay.
        renderer.present_until(moment + std::chrono::milliseconds(50));
    }
    expect(weighted_deferred == 8 && pixel() == 0xff2255cc,
        "single-weight raw skinning and animated bone replay preserve lit interior color");
    draw.bone_matrices = nullptr;
    draw.raw_vertices = nullptr;
    draw.raw_count = draw.raw_stride = 0;
    // More than one intermediate present exercises the same pose pair at different factors.
    renderer.set_frame_rate(settings::FrameRate::Fps120);
    int cooked_deferred{};
    for (int frame = 0; frame < 8; ++frame) {
        for (std::size_t i = 0; i < positions.size(); ++i)
            draw.vertices[i].position[0] = positions[i][0] + static_cast<float>(frame) * 0.005f;
        const auto moment = std::chrono::steady_clock::now();
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        if (!renderer.present(0x04000000, moment)) ++cooked_deferred;
        renderer.present_until(moment + std::chrono::milliseconds(33));
    }
    expect(cooked_deferred == 8 && pixel() == 0xff2255cc,
        "Skinned vertex replay interpolates animated decoded positions without changing material color");
    // Turn the rate off with a pair pending, then reuse the frame slots.
    // No idle callback gets to consume the pair between these flips.
    for (int pass = 0; pass < 3; ++pass) {
        renderer.set_frame_rate(settings::FrameRate::Fps120);
        for (int frame = 0; frame < 3; ++frame) {
            renderer.begin_frame();
            renderer.submit(clear, memory);
            renderer.submit(draw, memory);
            expect(!renderer.present(0x04000000), "rapid flips still use the interpolated path");
        }
        renderer.set_frame_rate(settings::FrameRate::Fps30);
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xff2255cc, "disabling interpolation drains pending geometry before frame reuse");
    }
    renderer.pause_interpolation();
    renderer.set_frame_rate(settings::FrameRate::Fps30);
    renderer.set_frame_rate_auto(true);
    draw.world[12] = 0;
    draw.lighting_enabled = false;
    draw.raw_vertices = nullptr;
    draw.raw_count = draw.raw_stride = 0;
    draw.through = true;
    draw.primitive = gpu::PrimitiveType::Sprites;
    draw.vertices = {vertex(60, 60), vertex(420, 230)};
    draw.vertices[0].texcoord = {0, 0};
    draw.vertices[1].texcoord = {2, 2};
    draw.texture.enabled = true;
    draw.texture.address = 0x08008000;
    draw.texture.width = draw.texture.height = 2;
    draw.texture.buffer_width = 2;
    draw.texture.format = gpu::TextureFormat::Rgba8888;
    draw.texture.function = 3;
    draw.texture.alpha_from_texture = true;
    for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4, 0xffee3311);
    renderer.begin_frame();
    renderer.begin_display_list();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect(pixel() == 0xffee3311, "textured sprite replaces vertex color and repeated draw reuses cached texture");
    {
        // Fill the 8 MiB upload ring, then draw two smaller textures side by
        // side from one temporary buffer. Both copies must keep their offsets.
        auto burst = draw;
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        for (std::uint32_t i = 0; i < 10; ++i) {
            const std::uint16_t side = i < 8 ? 512 : 128;
            burst.texture.width = burst.texture.height = burst.texture.buffer_width = side;
            burst.texture.address = 0x08100000u + i * 0x100000u;
            const auto color = 0xff112200u + i;
            for (const auto row : {0u, 1u}) {
                const auto address = burst.texture.address + row * side * 4u;
                memory.store32(address, color);
                memory.store32(address + 4, color);
            }
            if (i == 9) burst.vertices[0].position[0] = 300;
            renderer.submit(burst, memory);
        }
        renderer.present(0x04000000);
        expect(
            pixel() == 0xff112208 && pixel(360) == 0xff112209, "texture uploads beyond the ring preserve both colors");
    }
    // Texture alpha participates in modulate/replace but decal keeps vertex
    // alpha. Every combination is bounded and passes both trivial endpoints.
    const auto alpha_texture_draw = draw;
    for (const std::uint32_t alpha : {0u, 128u, 255u}) {
        for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4u, (alpha << 24u) | 0xee3311u);
        for (const std::uint32_t texture_function : {0u, 1u, 3u}) {
            draw.texture.function = texture_function;
            draw.alpha_test.enabled = true;
            for (const auto [function, reference] : {std::pair{7u, 0u}, std::pair{5u, 255u}}) {
                draw.alpha_test.function = function;
                draw.alpha_test.reference = reference;
                renderer.begin_frame();
                renderer.submit(clear, memory);
                renderer.begin_display_list();
                renderer.submit(draw, memory);
                renderer.present(0x04000000);
                const auto specialized = pixel();
                draw.alpha_test.enabled = false;
                renderer.begin_frame();
                renderer.submit(clear, memory);
                renderer.submit(draw, memory);
                renderer.present(0x04000000);
                expect(pixel() == specialized, "trivial alpha test preserves textured modulate/decal/replace pixels");
                draw.alpha_test.enabled = true;
            }
        }
    }
    draw = alpha_texture_draw;
    memory.store32(draw.texture.address, 0xff11cc77);
    memory.store32(draw.texture.address + 4, 0xff11cc77);
    memory.store32(draw.texture.address + 8, 0xff11cc77);
    memory.store32(draw.texture.address + 12, 0xff11cc77);
    renderer.begin_frame();
    renderer.begin_display_list();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(0x04000000);
    expect(pixel() == 0xff11cc77, "rewriting texture bytes invalidates cache on next display list");
    draw.texture.clut_address = 0x0800a000;
    draw.texture.clut_format = 3;
    draw.texture.clut_mask = 255;
    draw.texture.clut_load_bytes = draw.texture.clut_max_bytes = 1024;
    memory.store32(draw.texture.clut_address + 4, 0xffff00ff);
    const std::array<std::uint32_t, 4> packed{0xf81f, 0xfc1f, 0xff0f, 0xffff00ff};
    for (std::uint32_t format = 0; format < 8; ++format) {
        draw.texture.format = static_cast<gpu::TextureFormat>(format);
        for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4, 0);
        if (format < 3) {
            for (std::uint32_t i = 0; i < 4; ++i)
                memory.store16(draw.texture.address + i * 2, static_cast<std::uint16_t>(packed[format]));
        } else if (format == 3) {
            for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4, packed[format]);
        } else if (format == 4) {
            memory.store8(draw.texture.address, 0x11);
            memory.store8(draw.texture.address + 1, 0x11);
        } else if (format == 5) {
            for (std::uint32_t i = 0; i < 4; ++i) memory.store8(draw.texture.address + i, 1);
        } else if (format == 6) {
            for (std::uint32_t i = 0; i < 4; ++i) memory.store16(draw.texture.address + i * 2, 1);
        } else {
            for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4, 1);
        }
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xffff00ff, "real GPU texture path decodes each direct and indexed PSP format");
    }
    draw.texture.width = draw.texture.height = draw.texture.buffer_width = 4;
    for (auto format : {gpu::TextureFormat::Dxt1, gpu::TextureFormat::Dxt3, gpu::TextureFormat::Dxt5}) {
        draw.texture.format = format;
        memory.store32(draw.texture.address, 0); // PSP colour indices precede endpoints.
        memory.store32(draw.texture.address + 4, 0x0000f81f);
        memory.store32(draw.texture.address + 8, format == gpu::TextureFormat::Dxt3 ? 0xffffffff : 0);
        memory.store32(draw.texture.address + 12,
            format == gpu::TextureFormat::Dxt3 ? 0xffffffff : 0x00ff0000); // DXT5 alpha endpoint at byte14.
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(pixel() == 0xffff00ff, "real GPU texture path renders PSP-layout DXT1, DXT3 and DXT5 blocks");
    }
    draw.texture.width = draw.texture.height = draw.texture.buffer_width = 2;
    draw.texture.format = gpu::TextureFormat::Rgba8888;
    for (std::uint32_t i = 0; i < 4; ++i) memory.store32(draw.texture.address + i * 4, 0xff11cc77);
    const auto ui_textures = settings::current().ui_textures;
    settings::current().ui_textures = settings::UiTextures::Mmpx;
    renderer.set_internal_scale(2);
    for (int frame = 0; frame < 2; ++frame) {
        renderer.begin_frame();
        renderer.begin_display_list();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        expect(renderer.target_size() == std::array<std::uint32_t, 2>{960, 544} && pixel() == 0xff11cc77,
            "MMPX upscaled UI texture and cached copy preserve uniform source pixel");
    }
    settings::current().ui_textures = ui_textures;
    renderer.set_internal_scale(1);
    // Sample an offscreen framebuffer as a texture before its bytes reach RAM.
    clear.vertices[0].color = clear.vertices[1].color = 0xffff00ff;
    draw.target.color_address = 0x04110000;
    draw.target.depth_address = 0x04198000;
    draw.vertices[0].position = {50, 50, 0, 1};
    draw.vertices[1].position = {430, 230, 0, 1};
    draw.vertices[0].texcoord = {0, 0};
    draw.vertices[1].texcoord = {480, 272};
    draw.texture.address = clear.target.color_address;
    draw.texture.buffer_width = 512;
    draw.texture.width = 480;
    draw.texture.height = 272;
    renderer.begin_frame();
    renderer.begin_display_list();
    renderer.submit(clear, memory);
    renderer.submit(draw, memory);
    renderer.present(draw.target.color_address);
    expect(pixel() == 0xffff00ff, "framebuffer texture copies freshly rendered source before guest RAM writeback");
    renderer.read_back_framebuffer(draw.target.color_address, memory);
    expect(memory.load32(draw.target.color_address + (150 * 512 + 240) * 4) == 0xffff00ff,
        "sampled framebuffer readback stores exact rendered color at guest stride");

    if (restore.previous) {
        std::cout.rdbuf(restore.previous);
        restore.previous = nullptr;
        const auto text = trace.str();
        // Keep all existing diagnostics visible to CTest's comparison failure patterns.
        std::cout << text;
        if (trace_fb)
            expect(text.find("[fbtex]") != std::string::npos && text.find("texture 0x4000000") != std::string::npos &&
                    text.find("drawn to 0x4110000") != std::string::npos &&
                    text.find("stride=512") != std::string::npos,
                "framebuffer diagnostic identifies the real synthetic source, destination and stride");
        if (trace_3d)
            expect(text.find("[3d] draw#") != std::string::npos && text.find("world =") != std::string::npos &&
                    text.find("proj  =") != std::string::npos && text.find("clip=(") != std::string::npos &&
                    text.find("scissor=(") != std::string::npos,
                "3D diagnostic reports matrix, clip-space and viewport contracts for actual transformed draws");
    }
}

void screenshot_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    std::vector<std::uint8_t> pixels;
    std::uint32_t width = 0, height = 0;
    expect(renderer.read_frame(pixels, width, height), "screenshot source framebuffer is available");
    const auto path = sandbox / "public-frame.bmp";
    expect(renderer.capture_frame(path), "GPU framebuffer capture writes an isolated BMP");
    std::ifstream in(path, std::ios::binary);
    const std::vector<std::uint8_t> bmp{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto u32 = [&](std::size_t at) {
        return static_cast<std::uint32_t>(bmp[at]) | (static_cast<std::uint32_t>(bmp[at + 1]) << 8) |
            (static_cast<std::uint32_t>(bmp[at + 2]) << 16) | (static_cast<std::uint32_t>(bmp[at + 3]) << 24);
    };
    const auto stride = (width * 3 + 3) & ~3u;
    const bool header = bmp.size() == 54 + stride * height && bmp.size() >= 54 && bmp[0] == 'B' && bmp[1] == 'M';
    expect(header, "BMP contains exactly the public 24-bit header and padded image bytes");
    if (header) {
        expect(u32(2) == bmp.size() && u32(10) == 54 && u32(14) == 40 && u32(18) == width && u32(22) == height &&
                bmp[26] == 1 && bmp[28] == 24,
            "BMP header records framebuffer dimensions, size, offset and 24-bit pixels");
        bool equal = true;
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x) {
                const auto src = (static_cast<std::size_t>(y) * width + x) * 4;
                const auto dst = 54 + static_cast<std::size_t>(height - 1 - y) * stride + x * 3;
                equal = equal && bmp[dst] == pixels[src + 2] && bmp[dst + 1] == pixels[src + 1] &&
                    bmp[dst + 2] == pixels[src];
            }
        }
        expect(equal, "every captured BMP pixel matches independent framebuffer readback with bottom-up BGR rows");
    }
    expect(!renderer.capture_frame(sandbox / "missing-directory" / "frame.bmp"),
        "framebuffer capture reports a destination failure without claiming success");
    const auto window_path = sandbox / "public-window.bmp";
    renderer.capture_window(window_path);
    expect(renderer.window_capture_pending(), "window capture queues one actual swapchain readback");
    auto &layer = ui::Layer::get();
    for (int i = 0; i < 3 && renderer.window_capture_pending(); ++i) {
        layer.begin_frame();
        layer.end_frame();
        renderer.present_ui(true);
    }
    expect(!renderer.window_capture_pending() && std::filesystem::is_regular_file(window_path) &&
            std::filesystem::file_size(window_path) > 54,
        "bounded presentation consumes window capture and writes pixel data");
    std::ifstream window_in(window_path, std::ios::binary);
    const std::vector<std::uint8_t> window_bmp{
        std::istreambuf_iterator<char>(window_in), std::istreambuf_iterator<char>()};
    if (window_bmp.size() >= 54) {
        auto window_u32 = [&](std::size_t at) {
            return static_cast<std::uint32_t>(window_bmp[at]) | (static_cast<std::uint32_t>(window_bmp[at + 1]) << 8) |
                (static_cast<std::uint32_t>(window_bmp[at + 2]) << 16) |
                (static_cast<std::uint32_t>(window_bmp[at + 3]) << 24);
        };
        const auto w = window_u32(18), h = window_u32(22);
        const auto row = (w * 3 + 3) & ~3u;
        expect(w > 0 && h > 0 && window_bmp.size() == 54 + static_cast<std::size_t>(row) * h,
            "window BMP dimensions match its exact padded byte count");
        const auto center = 54 + static_cast<std::size_t>(h / 2) * row + (w / 2) * 3;
        expect(center + 2 < window_bmp.size() && window_bmp[center] == 255 && window_bmp[center + 1] == 0 &&
                window_bmp[center + 2] == 255,
            "swapchain BMP channel conversion preserves the rendered magenta pixel");
    }
    renderer.capture_window(sandbox / "missing-directory" / "window.bmp");
    for (int i = 0; i < 3 && renderer.window_capture_pending(); ++i) {
        layer.begin_frame();
        layer.end_frame();
        renderer.present_ui(true);
    }
    expect(!renderer.window_capture_pending() && !std::filesystem::exists(sandbox / "missing-directory" / "window.bmp"),
        "failed window capture is consumed once without creating an invalid destination");
    const auto original_perf = settings::current().perf;
    const auto original_present = settings::current().present_mode;
    for (const auto mode :
        {settings::PerfDisplay::Overlay, settings::PerfDisplay::Compact, settings::PerfDisplay::CompactAndLog}) {
        settings::current().perf = mode;
        const bool compact = perf::options().compact;
        const bool immediate = mode == settings::PerfDisplay::CompactAndLog &&
            renderer.supports_present_mode(settings::PresentMode::Immediate);
        renderer.set_present_mode(immediate ? settings::PresentMode::Immediate : settings::PresentMode::Fifo);
        const std::string name = mode == settings::PerfDisplay::Overlay ? "public-overlay"
            : mode == settings::PerfDisplay::Compact                    ? "public-compact"
                                                                        : "public-compact-log";
        renderer.set_perf_overlay(false);
        const auto baseline_window = sandbox / (name + "-baseline-window.bmp");
        renderer.capture_window(baseline_window);
        for (int i = 0; i < 3 && renderer.window_capture_pending(); ++i) {
            layer.begin_frame();
            layer.end_frame();
            expect(renderer.present(0x04110000), "overlay control presents the same synthetic game scene");
        }
        const auto baseline_frame = sandbox / (name + "-baseline-frame.bmp");
        expect(renderer.capture_frame(baseline_frame), "overlay control captures the unmodified game frame");
        renderer.set_perf_overlay(true);
        const auto overlay_window = sandbox / (name + "-window.bmp");
        renderer.capture_window(overlay_window);
        for (int i = 0; i < 3 && renderer.window_capture_pending(); ++i) {
            layer.begin_frame();
            layer.end_frame();
            expect(renderer.present(0x04110000), "performance overlay is drawn during actual game presentation");
        }
        const auto overlay_frame = sandbox / (name + "-frame.bmp");
        expect(renderer.capture_frame(overlay_frame), "frame capture includes the enabled performance overlay");
        for (const auto &overlay_path : {overlay_frame, overlay_window}) {
            std::ifstream overlay_in(overlay_path, std::ios::binary);
            const std::vector<std::uint8_t> overlay{
                std::istreambuf_iterator<char>(overlay_in), std::istreambuf_iterator<char>()};
            expect(overlay.size() >= 54, "performance overlay capture exists for both framebuffer and swapchain");
            if (overlay.size() < 54) continue;
            auto dimension = [&](std::size_t at) {
                return static_cast<std::uint32_t>(overlay[at]) | (static_cast<std::uint32_t>(overlay[at + 1]) << 8) |
                    (static_cast<std::uint32_t>(overlay[at + 2]) << 16) |
                    (static_cast<std::uint32_t>(overlay[at + 3]) << 24);
            };
            const auto w = dimension(18), h = dimension(22);
            const auto row = (w * 3 + 3) & ~3u;
            std::ifstream baseline_in(
                overlay_path == overlay_frame ? baseline_frame : baseline_window, std::ios::binary);
            const std::vector<std::uint8_t> baseline{
                std::istreambuf_iterator<char>(baseline_in), std::istreambuf_iterator<char>()};
            expect(baseline.size() == overlay.size() && overlay.size() == 54 + static_cast<std::size_t>(row) * h,
                "baseline and overlay captures have the same complete image dimensions");
            if (baseline.size() != overlay.size()) continue;
            const auto scale = std::max(1u, h / 360);
            const auto inset = 4 * scale;
            const auto overlay_height = compact ? perf::kCompactOverlayHeight : perf::kOverlayHeight;
            const auto top = compact ? h - inset - overlay_height * scale : inset;
            bool outside_unchanged = true;
            for (std::uint32_t y = 0; y < h; ++y) {
                for (std::uint32_t x = 0; x < w; ++x) {
                    if (x >= inset && x < inset + perf::kOverlayWidth * scale && y >= top &&
                        y < top + overlay_height * scale)
                        continue;
                    const auto at = 54 + static_cast<std::size_t>(h - 1 - y) * row + x * 3u;
                    for (std::size_t channel = 0; channel < 3; ++channel)
                        outside_unchanged = outside_unchanged && overlay[at + channel] == baseline[at + channel];
                }
            }
            expect(outside_unchanged, "every pixel outside the overlay retains the baseline scene on this GPU");
            const auto corner = 54 + static_cast<std::size_t>(h - 1 - top) * row + inset * 3;
            const auto outside = 54 + static_cast<std::size_t>(h / 2) * row + (w / 2) * 3;
            expect(corner + 2 < overlay.size() && overlay[corner] == 16 && overlay[corner + 1] == 16 &&
                    overlay[corner + 2] == 16,
                "performance overlay paints its documented dark background in captured GPU/frame corner");
            expect(outside + 2 < overlay.size() && overlay[outside] == 255 && overlay[outside + 1] == 0 &&
                    overlay[outside + 2] == 255,
                "performance overlay leaves the scene outside its rectangle unchanged");
            if (!compact) continue;
            const auto old_corner = 54 + static_cast<std::size_t>(h - 1 - inset) * row + inset * 3;
            expect(old_corner + 2 < overlay.size() && overlay[old_corner] == baseline[old_corner] &&
                    overlay[old_corner + 1] == baseline[old_corner + 1] &&
                    overlay[old_corner + 2] == baseline[old_corner + 2],
                "compact leaves the former top-left overlay area untouched");
            const auto below = 54 + static_cast<std::size_t>(inset - 1u) * row + inset * 3;
            expect(below + 2 < overlay.size() && overlay[below] == baseline[below] &&
                    overlay[below + 1] == baseline[below + 1] && overlay[below + 2] == baseline[below + 2],
                "compact leaves the standard inset below its single text line");
            std::vector<std::uint32_t> expected(perf::kOverlayWidth * perf::kCompactOverlayHeight);
            perf::draw_compact_overlay(expected.data(), perf::last_second(), !immediate);
            bool same = true;
            for (std::uint32_t y = 0; y < overlay_height * scale; ++y) {
                for (std::uint32_t x = 0; x < perf::kOverlayWidth * scale; ++x) {
                    const auto at = 54 + static_cast<std::size_t>(h - 1 - top - y) * row + (inset + x) * 3u;
                    const auto pixel = expected[(y / scale) * perf::kOverlayWidth + x / scale];
                    same = same && at + 2 < overlay.size() && overlay[at] == ((pixel >> 16u) & 255u) &&
                        overlay[at + 1] == ((pixel >> 8u) & 255u) && overlay[at + 2] == (pixel & 255u);
                }
            }
            expect(same, "compact captures preserve every glyph, integer scale and actual Vsync state");
        }
        if (compact) {
            auto f3 = [&] {
                SDL_Event event{};
                event.type = SDL_EVENT_KEY_DOWN;
                event.key.windowID = SDL_GetWindowID(renderer.window());
                event.key.key = SDLK_F3;
                event.key.scancode = SDL_SCANCODE_F3;
                expect(SDL_PushEvent(&event), "F3 toggle event queues");
                renderer.pump_events();
                event.type = SDL_EVENT_KEY_UP;
                expect(SDL_PushEvent(&event), "F3 release event queues");
                renderer.pump_events();
            };
            auto capture_visible = [&](const char *suffix, bool visible) {
                const auto path = sandbox / (name + suffix);
                expect(renderer.capture_frame(path), "F3 state is captured in the game frame");
                std::ifstream in(path, std::ios::binary);
                const std::vector<std::uint8_t> bmp{
                    std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                if (bmp.size() < 54) {
                    expect(false, "F3 capture contains a BMP header");
                    return;
                }
                auto dimension = [&](std::size_t at) {
                    return static_cast<std::uint32_t>(bmp[at]) | (static_cast<std::uint32_t>(bmp[at + 1]) << 8) |
                        (static_cast<std::uint32_t>(bmp[at + 2]) << 16) |
                        (static_cast<std::uint32_t>(bmp[at + 3]) << 24);
                };
                const auto w = dimension(18), h = dimension(22);
                const auto row = (w * 3 + 3) & ~3u;
                const auto scale = std::max(1u, h / 360);
                const auto inset = 4u * scale;
                const auto at =
                    54 + static_cast<std::size_t>(inset + perf::kCompactOverlayHeight * scale - 1u) * row + inset * 3u;
                std::ifstream baseline_in(baseline_frame, std::ios::binary);
                const std::vector<std::uint8_t> baseline{
                    std::istreambuf_iterator<char>(baseline_in), std::istreambuf_iterator<char>()};
                expect(baseline.size() == bmp.size(), "F3 capture retains the original frame dimensions");
                if (baseline.size() != bmp.size()) return;
                expect(at + 2 < bmp.size() &&
                        (visible ? bmp[at] == 16 && bmp[at + 1] == 16 && bmp[at + 2] == 16
                                 : bmp[at] == baseline[at] && bmp[at + 1] == baseline[at + 1] &&
                                    bmp[at + 2] == baseline[at + 2]),
                    "F3 hides and restores the compact rectangle at the bottom-left inset");
                if (!visible)
                    expect(bmp == baseline, "F3 hides the entire compact display without altering any scene pixel");
            };
            f3();
            capture_visible("-hidden.bmp", false);
            expect(settings::current().perf == mode, "F3 preserves the selected compact style and logging mode");
            f3();
            layer.begin_frame();
            layer.end_frame();
            expect(renderer.present(0x04110000), "F3 restores compact during actual presentation");
            capture_visible("-restored.bmp", true);
            SDL_Event repeat{};
            repeat.type = SDL_EVENT_KEY_DOWN;
            repeat.key.windowID = SDL_GetWindowID(renderer.window());
            repeat.key.key = SDLK_F3;
            repeat.key.scancode = SDL_SCANCODE_F3;
            repeat.key.repeat = true;
            expect(SDL_PushEvent(&repeat), "repeated F3 key-down queues");
            renderer.pump_events();
            capture_visible("-repeat.bmp", true);
        }
    }
    settings::current().perf = original_perf;
    renderer.set_present_mode(original_present);
    renderer.set_perf_overlay(false);
    layer.begin_frame();
    layer.end_frame();
    renderer.present_ui(true);
}

void held_frame_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto window_pixel = [&](const std::filesystem::path &path) {
        renderer.capture_window(path);
        expect(renderer.present(0x04110000), "held-frame contract presents actual guest framebuffer");
        std::ifstream in(path, std::ios::binary);
        const std::vector<std::uint8_t> bmp{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (bmp.size() < 54) {
            expect(false, "held-frame window capture exists");
            return std::uint32_t{0};
        }
        auto u32 = [&](std::size_t at) {
            return static_cast<std::uint32_t>(bmp[at]) | (static_cast<std::uint32_t>(bmp[at + 1]) << 8) |
                (static_cast<std::uint32_t>(bmp[at + 2]) << 16) | (static_cast<std::uint32_t>(bmp[at + 3]) << 24);
        };
        const auto w = u32(18), h = u32(22), row = (w * 3 + 3) & ~3u;
        const auto at = 54 + static_cast<std::size_t>(h / 2) * row + (w / 2) * 3;
        if (at + 2 >= bmp.size()) {
            expect(false, "held-frame BMP dimensions describe its pixels");
            return std::uint32_t{0};
        }
        return static_cast<std::uint32_t>(bmp[at + 2]) | (static_cast<std::uint32_t>(bmp[at + 1]) << 8) |
            (static_cast<std::uint32_t>(bmp[at]) << 16);
    };
    const std::array<std::uint8_t, 4> green{0, 255, 0, 255}, magenta{255, 0, 255, 255};
    renderer.hold_frame(true);
    renderer.hold_frame(true);
    renderer.upload_frame(0x04110000, green.data(), 1, 1, 1);
    expect(window_pixel(sandbox / "held-magenta.bmp") == 0xff00ff,
        "holding frame preserves original magenta window after guest framebuffer becomes green");
    std::vector<std::uint8_t> pixels;
    std::uint32_t w = 0, h = 0;
    expect(
        renderer.read_frame(pixels, w, h) && pixels.size() >= 4 && pixels[0] == 0 && pixels[1] == 255 && pixels[2] == 0,
        "held presentation does not prevent guest target update/readback");
    renderer.hold_frame(false);
    renderer.hold_frame(false);
    expect(window_pixel(sandbox / "released-green.bmp") == 0x00ff00,
        "releasing held frame displays the current guest framebuffer");
    const auto original = settings::current();
    settings::current().color_correction = true;
    settings::current().color_preset = settings::ColorPreset::Deutan;
    settings::current().color_strength = 100;
    expect(window_pixel(sandbox / "assisted-green.bmp") == 0xffff00, "the presented game image includes color assist");
    settings::current() = original;
    expect(window_pixel(sandbox / "unmodified-green.bmp") == 0x00ff00,
        "switching off color assist restores the guest image without a redraw");
    renderer.upload_frame(0x04110000, magenta.data(), 1, 1, 1);
    expect(renderer.present(0x04110000), "held-frame contract restores original synthetic scene");
    renderer.set_window_scale(1);
    expect(SDL_SyncWindow(renderer.window()), "window-size control establishes native scale before comparison");
    int initial_w = 0, initial_h = 0;
    SDL_GetWindowSize(renderer.window(), &initial_w, &initial_h);
    expect(initial_w == 480 && initial_h == 272, "window-size control uses documented native logical dimensions");
    renderer.set_window_scale(2);
    // SDL window resize requests are asynchronous on window systems such as X11.
    expect(SDL_SyncWindow(renderer.window()), "window scale request reaches its final native state");
    int large_w = 0, large_h = 0;
    SDL_GetWindowSize(renderer.window(), &large_w, &large_h);
    expect(large_w == 960 && large_h == 544, "window scale applies documented PSP logical dimensions");
    renderer.set_window_scale(1);
    expect(SDL_SyncWindow(renderer.window()), "window scale restoration reaches its final native state");
    int restored_w = 0, restored_h = 0;
    SDL_GetWindowSize(renderer.window(), &restored_w, &restored_h);
    expect(restored_w == initial_w && restored_h == initial_h, "window scale round trip restores initial logical size");
    renderer.set_fullscreen(false);
    expect((SDL_GetWindowFlags(renderer.window()) & SDL_WINDOW_FULLSCREEN) == 0,
        "windowed display setting preserves normal window state");
    renderer.set_present_mode(settings::PresentMode::Fifo);
    expect(renderer.display_refresh() >= 0 && renderer.draws_submitted() > 0 && !renderer.quit_requested(),
        "live renderer reports nonnegative refresh, actual draws and no quit request");
    renderer.pump_events();
}

class MediaFixture {
public:
    psprecomp::Runtime runtime{64u * 1024u * 1024u};
    MediaFixture() {
        auto &kernel = mhp3rd::kernel();
        kernel = mhp3rd::Kernel{};
        kernel.install(runtime, 0x08801000, 0x08820000);
        runtime.nids().load_csv(PSPRECOMP_TEST_NIDS_CSV);
        HleRegistrar hle(runtime);
        register_media(hle);
        kernel.start_loader_thread(runtime.cpu(), 0x08820000, 0);
    }
    ~MediaFixture() {
        mhp3rd::kernel() = mhp3rd::Kernel{};
        psprecomp::set_runtime_starvation_hook(nullptr, 0);
    }
    std::uint32_t call(
        const std::string &library, const std::string &name, std::initializer_list<std::uint32_t> values) {
        auto &cpu = runtime.cpu();
        for (unsigned i = 0; i < 8; ++i) cpu.set_gpr(i + 4, 0);
        unsigned i = 0;
        for (auto value : values) cpu.set_gpr(i++ + 4, value);
        cpu.set_gpr(31, 0x08822000);
        for (const auto &symbol : runtime.nids().all())
            if (symbol.library == library && symbol.name == name) {
                runtime.invoke_import(library, symbol.nid, cpu);
                expect(!runtime.stopped(), "renderer-backed media import keeps guest running");
                return cpu.gpr[2];
            }
        expect(false, "media import exists in public NID table");
        return 0xffffffff;
    }
};
void enqueue_ge_clear(MediaFixture &fixture) {
    auto &memory = fixture.runtime.memory();
    constexpr std::uint32_t list = 0x08810000, vertices = 0x08830000;
    const auto command = [](std::uint32_t op, std::uint32_t data = 0) { return (op << 24) | (data & 0xffffff); };
    const std::vector<std::uint32_t> commands{command(0x10, 0x080000),
        command(0x12, (1u << 23) | (3u << 7) | (7u << 2)), command(1, vertices & 0xffffff), command(0x9c, 0),
        command(0x9d, 0x040200), command(0x9e, 0x088000), command(0x9f, 0x040200), command(0xd2, 3),
        command(0xd3, 0x701), command(4, (6u << 16) | 2), command(0x0f), command(0x0c)};
    for (std::size_t i = 0; i < commands.size(); ++i)
        memory.store32(list + static_cast<std::uint32_t>(i) * 4, commands[i]);
    for (std::uint32_t i = 0; i < 2; ++i) {
        memory.store32(vertices + i * 16, 0xff665544);
        memory.store32(vertices + i * 16 + 4, std::bit_cast<std::uint32_t>(i ? 480.f : 0.f));
        memory.store32(vertices + i * 16 + 8, std::bit_cast<std::uint32_t>(i ? 272.f : 0.f));
        memory.store32(vertices + i * 16 + 12, std::bit_cast<std::uint32_t>(i ? 65535.f : 0.f));
    }
    auto id = fixture.call("sceGe_user", "sceGeListEnQueue", {list, 0, 0xffffffff, 0});
    expect(id > 0 && id < 0xffff, "renderer-backed GE list enqueues");
    expect(fixture.call("sceGe_user", "sceGeListSync", {id, 0}) == 0, "GE list sink completes actual GPU commands");
}

void paused_hud_menu_contracts(MediaFixture &fixture, gpu::VulkanRenderer &renderer) {
    auto &layer = ui::Layer::get();
    expect(layer.attach(renderer), "HUD preview attaches the real menu");
    if (!layer.attached()) return;
    renderer.set_frame_rate(settings::FrameRate::Fps60);
    enqueue_ge_clear(fixture);
    struct Edits {
        std::uint64_t before;
        int count{};
    } edits{renderer.frames_presented()};
    // The flip draws the gameplay overlay first. Only edit once the paused
    // menu has taken over and the synthetic display list is held.
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePost;
    hook.UserData = &edits;
    hook.Callback = [](ImGuiContext *, ImGuiContextHook *entry) {
        auto &state = *static_cast<Edits *>(entry->UserData);
        auto &menu = ui::Layer::get();
        if (menu.renderer().frames_presented() == state.before) return;
        settings::current().hud.blocks[0].x = 0.01f * ++state.count;
        if (state.count >= 3) menu.request_menu_close();
    };
    const auto id = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
    const auto submitted = renderer.draws_submitted();
    layer.request_menu_close();
    fixture.call("sceDisplay", "sceDisplaySetFrameBuf", {0x04000000, 512, 3, 1});
    ImGui::RemoveContextHook(ImGui::GetCurrentContext(), id);
    expect(edits.count == 3 && renderer.draws_submitted() == submitted + 3,
        "each paused HUD change redraws the held GE list exactly once");
    const auto counts = renderer.replay_counts();
    expect(counts.newer_draws == 1 && !counts.pending_draws && !counts.pending_groups,
        "the paused menu keeps only the original GE clear in interpolation history");
}

void media_renderer_contracts(MediaFixture &fixture, gpu::VulkanRenderer &renderer) {
    clear_environment("MHP3RD_HUD_LAYOUT");
    auto &memory = fixture.runtime.memory();
    constexpr std::uint32_t frame = 0x08840000;
    expect(fixture.call("sceDisplay", "sceDisplaySetMode", {0, 480, 272}) == 0, "renderer-backed display mode import");
    for (std::uint32_t i = 0; i < 480 * 272; ++i) memory.store32(frame + i * 4, 0xff443322);
    expect(fixture.call("sceDisplay", "sceDisplaySetFrameBuf", {frame, 480, 3, 1}) == 0,
        "RAM movie frame HLE flip succeeds");
    std::vector<std::uint8_t> pixels;
    std::uint32_t width{}, height{};
    expect(renderer.read_frame(pixels, width, height), "HLE movie frame reaches renderer");
    expect(pixels.size() == 480 * 272 * 4 && pixels[0] == 0x22 && pixels[1] == 0x33 && pixels[2] == 0x44,
        "HLE movie upload preserves guest RGBA bytes");
    enqueue_ge_clear(fixture);
    expect(fixture.call("sceDisplay", "sceDisplaySetFrameBuf", {0x04000000, 512, 3, 1}) == 0,
        "GE framebuffer HLE flip succeeds");
    expect(ge_replay_run_count() == 1, "rendered flip keeps its list for HUD and photo replay");
    expect(renderer.read_frame(pixels, width, height), "HLE GE framebuffer reads back");
    expect(pixels.size() == 480 * 272 * 4 && pixels[0] == 0x44 && pixels[1] == 0x55 && pixels[2] == 0x66,
        "HLE GE parsing and Vulkan submission retain vertex color");
}
void audio_device_contracts() {
    auto &sink = audio::AudioSink::instance();
    const auto saved = settings::current();
    auto &player = settings::current();
    player.volume = 60;
    player.mute = false;
    player.background_mute = true;
    sink.set_window_focused(false);
    expect(sink.output_gain() == 0.0f, "unfocused background mute applies before device initialization");
    sink.initialize();
    expect(sink.has_device(), "SDL dummy audio device opens");
    expect(sink.output_gain() == 0.0f, "device initialization retains background mute");
    player.volume = 30;
    sink.refresh_settings();
    expect(sink.output_gain() == 0.0f, "volume change cannot unmute an unfocused window");
    sink.set_volume(0.9f);
    expect(sink.output_gain() == 0.0f, "direct gain updates also retain background mute");
    player.background_mute = false;
    sink.refresh_settings();
    expect(std::abs(sink.output_gain() - 0.3f) < 0.0001f, "disabling background mute applies immediately");
    player.background_mute = true;
    sink.refresh_settings();
    expect(sink.output_gain() == 0.0f, "enabling background mute applies immediately");
    sink.set_window_focused(true);
    expect(std::abs(sink.output_gain() - 0.3f) < 0.0001f, "focus regain restores current volume");
    player.mute = true;
    sink.refresh_settings();
    sink.set_window_focused(false);
    sink.set_window_focused(true);
    expect(sink.output_gain() == 0.0f, "focus regain preserves explicit mute");
    player = settings::defaults();
    sink.refresh_settings();
    expect(sink.output_gain() == 1.0f, "restoring audio defaults updates effective gain");
    sink.initialize();
    expect(sink.has_device(), "audio initialize is idempotent");
    sink.set_paused(true);
    sink.set_volume(-1);
    expect(sink.output_gain() == 0.0f, "negative gain clamps to silence");
    sink.set_volume(0.5f);
    expect(sink.output_gain() == 0.5f, "ordinary output gain reaches the device");
    sink.set_volume(2);
    expect(sink.output_gain() == 1.0f, "excess gain clamps to unity");
    player = saved;
    const std::array<std::int16_t, 8> pcm{1000, -1000, 2000, -2000, 3000, -3000, 4000, -4000};
    std::uint64_t cursor = 0;
    sink.mix(cursor, pcm.data(), 4, 0x8000, 0x8000);
    const auto first = cursor;
    expect(first >= 4, "dummy playback producer advances cursor");
    sink.mix(cursor, pcm.data(), 4, 0x4000, 0x8000);
    expect(cursor == first + 4, "paused dummy device retains producer timeline");
    sink.set_paused(false);
    SDL_Delay(50);
    expect(sink.has_device(), "resuming dummy playback keeps device open");
    sink.shutdown();
    sink.shutdown();
    expect(!sink.has_device(), "audio shutdown idempotently closes playback");
}
void input_capture_contracts(gpu::VulkanRenderer &renderer) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    renderer.pump_events();
    auto key = [&](SDL_Scancode scan, bool down) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        event.key.windowID = SDL_GetWindowID(renderer.window());
        event.key.scancode = scan;
        event.key.key = SDL_GetKeyFromScancode(scan, SDL_KMOD_NONE, false);
        event.key.down = down;
        expect(SDL_PushEvent(&event), "synthetic SDL keyboard event queued");
        renderer.pump_events();
    };
    layer.begin_binding_capture();
    expect(layer.capturing_binding(), "binding capture starts");
    key(SDL_SCANCODE_LCTRL, true);
    key(SDL_SCANCODE_A, true);
    key(SDL_SCANCODE_A, false);
    expect(layer.capturing_binding(), "capture waits for last held input");
    key(SDL_SCANCODE_LCTRL, false);
    auto captured = layer.take_captured_binding();
    expect(captured && captured->inputs[0] == input::key(SDL_SCANCODE_LCTRL) &&
            captured->inputs[1] == input::key(SDL_SCANCODE_A),
        "capture returns complete chord in pressed order");
    expect(!layer.capturing_binding() && !layer.take_captured_binding(), "completed capture consumed exactly once");
    layer.begin_binding_capture();
    key(SDL_SCANCODE_ESCAPE, true);
    key(SDL_SCANCODE_ESCAPE, false);
    captured = layer.take_captured_binding();
    expect(captured && captured->inputs[0] == input::kNone, "escape cancels key capture");
    for (const auto direction : {SDL_MOUSEWHEEL_NORMAL, SDL_MOUSEWHEEL_FLIPPED}) {
        layer.begin_binding_capture();
        key(SDL_SCANCODE_LCTRL, true);
        SDL_Event wheel{};
        wheel.type = SDL_EVENT_MOUSE_WHEEL;
        wheel.wheel.windowID = SDL_GetWindowID(renderer.window());
        wheel.wheel.which = 1;
        wheel.wheel.y = 1;
        wheel.wheel.direction = direction;
        expect(SDL_PushEvent(&wheel), "wheel capture event queues");
        renderer.pump_events();
        captured = layer.take_captured_binding();
        expect(captured && captured->inputs[0] == input::key(SDL_SCANCODE_LCTRL) &&
                captured->inputs[1] == (direction == SDL_MOUSEWHEEL_NORMAL ? input::kWheelUp : input::kWheelDown),
            "wheel capture respects direction and keyboard modifiers");
        key(SDL_SCANCODE_LCTRL, false);
    }
    layer.begin_binding_capture(ui::Layer::Capture::Pad);
    expect(
        layer.capture_seconds_left() <= 6 && layer.capture_seconds_left() > 0 && layer.capture_cancel_progress() == 0,
        "new pad capture countdown and hold progress");
    key(SDL_SCANCODE_ESCAPE, true);
    key(SDL_SCANCODE_ESCAPE, false);
    captured = layer.take_captured_binding();
    expect(captured && captured->inputs[0] == 0, "escape cancels pad capture");
    layer.set_interactive(false);
}
void widget_and_browser_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    int selected = 0, value = 5;
    bool activated = false;
    ImVec2 click{};
    ScriptedUiMouse mouse(renderer.window());
    auto frame = [&](bool disabled) {
        mouse.prepare_frame();
        layer.begin_frame();
        ui::begin_panel("##contract", "Public widget contracts", "", true);
        const char *labels[] = {"One", "Two", "Three"};
        ui::tab_bar(labels, 3, selected);
        ui::begin_content();
        activated = ui::button_row("Activate", {disabled, "", "Contract action"});
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        click = {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f};
        ui::slider_row("Bounded", value, 0, 10, 1, "%d", {true});
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    frame(false);
    frame(false);
    ImGui::GetIO().AddMousePosEvent(click.x, click.y);
    frame(false); // Let ImGui process pointer motion before the independent press/release frames.
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame(false);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame(false);
    expect(activated, "button activates on completed pointer click");
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame(true);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame(true);
    expect(!activated && value == 5, "disabled action and slider ignore input");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
    frame(false);
    expect(selected == 1, "tabs advance with W");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
    frame(false);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Q, true);
    frame(false);
    expect(selected == 0, "tabs retreat with Q");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Q, false);
    frame(false);
    const auto folder = sandbox / "browser";
    std::filesystem::create_directories(folder / "Child");
    std::ofstream(folder / "visible.ISO") << "synthetic disc label";
    std::ofstream(folder / "hidden.txt") << "other";
    std::ofstream(folder / ".dot.iso") << "hidden";
    ui::FileBrowser browser(folder);
    expect(browser.folder() == folder, "browser starts in specified directory");
    auto browse = [&](bool back) {
        layer.begin_frame();
        ui::begin_panel("##browser", "Public file browser", "", false);
        ui::begin_content();
        auto result = browser.frame(back);
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
        return result;
    };
    expect(browse(false) == ui::FileBrowser::Result::Browsing, "browser waits for selection");
    expect(browse(true) == ui::FileBrowser::Result::Browsing && browser.folder() == sandbox,
        "browser back navigates to parent rather than cancels");
    ui::FileBrowser root(folder.root_path());
    layer.begin_frame();
    ui::begin_panel("##root", "Root", "", false);
    ui::begin_content();
    expect(root.frame(true) == ui::FileBrowser::Result::Cancelled, "browser back at filesystem root cancels");
    ui::begin_footer();
    ui::hints({{ui::Control::Confirm, "Choose"}});
    ui::end_panel();
    layer.end_frame();
    renderer.present_ui(false);
    expect(ui::human_size(0) == "0 bytes" && ui::human_size(1000) == "1 KB" && ui::human_size(1000000) == "1 MB",
        "file sizes use displayed decimal units at boundaries");
    layer.set_interactive(false);
}
void file_browser_boundary_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    const auto base = sandbox / "browser-boundaries";
    std::filesystem::create_directories(base / "Child");
    std::ofstream(base / "visible.ISO") << "PUBLIC";
    std::ofstream(base / "other.txt") << "OTHER";
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    auto frame = [&](ui::FileBrowser &browser, const char *focus = nullptr, int index = -1, bool back = false) {
        layer.begin_frame();
        ui::begin_panel("##browser-cases", "Public browser boundaries", "", false);
        ui::begin_content();
        if (focus) {
            ImGuiWindow *target = ImGui::GetCurrentWindow();
            if ((index >= 0 && std::string_view(focus) != "##place") || std::string_view(focus) == "##parent" ||
                std::string_view(focus) == "##choose") {
                for (auto *window : ImGui::GetCurrentContext()->Windows)
                    if (std::string_view(window->Name).find("##browser-cases") != std::string_view::npos &&
                        std::string_view(window->Name).find("/entries") != std::string_view::npos)
                        target = window;
            }
            const auto id = index < 0 ? target->GetID(focus) : ImHashStr(focus, 0, target->GetID(index));
            ImGui::FocusWindow(target);
            ImGui::SetFocusID(id, target);
            ImGui::SetNavCursorVisible(true);
        }
        const auto result = browser.frame(back);
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
        return result;
    };
    auto pick = [&](ui::FileBrowser &browser, const char *id, int index = -1) {
        frame(browser, id, index);
        frame(browser, id, index);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        const auto pressed = frame(browser, id, index);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        const auto released = frame(browser);
        return pressed == ui::FileBrowser::Result::Chosen ? pressed : released;
    };
    ui::FileBrowser file(base);
    frame(file);
    expect(pick(file, "##entry", 1) == ui::FileBrowser::Result::Chosen && file.chosen() == base / "visible.ISO",
        "browser case-insensitive ISO filter selects exact public file through actual row");
    ui::FileBrowser::Options folders;
    folders.choose_folder = "Choose this public directory";
    folders.choose_on_open = [](const auto &path) { return path.filename() == "Child"; };
    ui::FileBrowser directory(base, folders);
    frame(directory);
    expect(pick(directory, "##entry", 0) == ui::FileBrowser::Result::Chosen && directory.chosen() == base / "Child" &&
            directory.folder() == base,
        "choosable directory returns its path without entering it");
    ui::FileBrowser choose_here(base, folders);
    frame(choose_here);
    expect(pick(choose_here, "##choose") == ui::FileBrowser::Result::Chosen && choose_here.chosen() == base,
        "choose-current-folder row returns exact current directory");
    ui::FileBrowser removed(base);
    frame(removed);
    std::filesystem::remove(base / "Child");
    pick(removed, "##entry", 0);
    expect(removed.folder() == base / "Child" && removed.chosen().empty(),
        "directory removed after listing reports navigation failure without choosing nonexistent data");
    expect(frame(removed) == ui::FileBrowser::Result::Browsing &&
            frame(removed, nullptr, -1, true) == ui::FileBrowser::Result::Browsing && removed.folder() == base,
        "browser error state remains usable and Back recovers to existing parent");
    ui::FileBrowser all_files(base);
    frame(all_files);
    pick(all_files, "##all");
    expect(pick(all_files, "##entry", 0) == ui::FileBrowser::Result::Chosen && all_files.chosen() == base / "other.txt",
        "all-files switch permits choosing a normally filtered file");
    ui::FileBrowser gamepad_filter(base);
    frame(gamepad_filter);
    SDL_VirtualJoystickDesc filter_pad_desc{};
    SDL_INIT_INTERFACE(&filter_pad_desc);
    filter_pad_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    filter_pad_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    filter_pad_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    filter_pad_desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    filter_pad_desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    filter_pad_desc.name = "Yakumo public browser test gamepad";
    const auto filter_pad_id = SDL_AttachVirtualJoystick(&filter_pad_desc);
    auto *filter_pad = filter_pad_id ? SDL_OpenGamepad(filter_pad_id) : nullptr;
    expect(filter_pad != nullptr, "browser shortcut fixture opens a real virtual SDL gamepad");
    if (filter_pad) {
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, &filter_pad, 1);
        SDL_UpdateJoysticks();
        renderer.pump_events();
        frame(gamepad_filter);
        frame(gamepad_filter);
        auto *filter_joystick = SDL_GetGamepadJoystick(filter_pad);
        expect(SDL_SetJoystickVirtualButton(filter_joystick, SDL_GAMEPAD_BUTTON_NORTH, true),
            "browser shortcut presses actual virtual north button");
        SDL_UpdateJoysticks();
        renderer.pump_events();
        frame(gamepad_filter);
        expect(SDL_SetJoystickVirtualButton(filter_joystick, SDL_GAMEPAD_BUTTON_NORTH, false),
            "browser shortcut releases virtual north button");
        SDL_UpdateJoysticks();
        renderer.pump_events();
        frame(gamepad_filter);
        expect(pick(gamepad_filter, "##entry", 0) == ui::FileBrowser::Result::Chosen &&
                gamepad_filter.chosen() == base / "other.txt",
            "gamepad filter shortcut also exposes a normally hidden file");
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
        SDL_CloseGamepad(filter_pad);
    }
    if (filter_pad_id) SDL_DetachVirtualJoystick(filter_pad_id);
    renderer.pump_events();
    ui::FileBrowser home_place(base);
    frame(home_place);
    pick(home_place, "##place", 0);
    expect(home_place.folder() == ui::FileBrowser::home() && home_place.chosen().empty(),
        "Home place navigates to the existing home folder without choosing it");
    ui::FileBrowser missing(base / "does-not-exist");
    expect(missing.folder() == ui::FileBrowser::home(), "missing initial folder safely falls back to home");
    ui::FileBrowser trailing(std::filesystem::path(base.string() + "/"));
    expect(trailing.folder() == base, "initial trailing separator normalizes without changing the directory");
    ui::FileBrowser root(base.root_path());
    expect(frame(root, nullptr, -1, true) == ui::FileBrowser::Result::Cancelled,
        "Back at filesystem root cancels instead of reopening the same directory");
    expect(ui::human_size(1'000'000'000) == "1.0 GB", "file size GB threshold uses documented display unit");
    layer.set_interactive(false);
}

template <class Fn> auto with_escape(gpu::VulkanRenderer &renderer, Fn work) {
    const auto window = SDL_GetWindowID(renderer.window());
    std::jthread input([window] {
        SDL_Delay(180);
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = window;
        event.key.key = SDLK_ESCAPE;
        event.key.scancode = SDL_SCANCODE_ESCAPE;
        event.key.down = true;
        SDL_PushEvent(&event);
        SDL_Delay(120);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        SDL_PushEvent(&event);
    });
    return work();
}

void translation_screen_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    const auto folder = install::user_data_directory() / "translations";
    text::set_language("original", {folder});
    ui::refresh_text_languages();
    expect(ui::text_languages().codes == std::vector<std::string>{"original"}, "translation list starts with original");
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    const auto frame = [&](const char *focus = nullptr, bool back = false) {
        layer.begin_frame();
        ui::begin_panel("##translation-contract", "Synthetic translations", "", false);
        ui::begin_content();
        if (focus) {
            auto *window = ImGui::GetCurrentWindow();
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(window->GetID(focus), window);
            ImGui::SetNavCursorVisible(true);
        }
        if (ui::translation_screen_open())
            ui::translation_screen(back);
        else
            ui::translation_rows();
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    const auto activate = [&](const char *label) {
        frame(label);
        frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        frame();
    };
    const auto drop = [&](const std::filesystem::path &path) {
        const auto chosen = path.string();
        SDL_Event event{};
        event.type = SDL_EVENT_DROP_FILE;
        event.drop.windowID = SDL_GetWindowID(renderer.window());
        event.drop.data = chosen.c_str();
        expect(SDL_PushEvent(&event), "synthetic translation drop queues");
        renderer.pump_events();
        frame();
        frame();
    };
    frame();
    activate("Import Translation…");
    expect(ui::translation_screen_open(), "translation import opens browser");
    for (unsigned i = 0; i < 32 && ui::translation_screen_open(); ++i) frame(nullptr, true);
    expect(!ui::translation_screen_open(), "back at the root cancels the browser");
    const auto source = sandbox / "synthetic.lang";
    {
        std::ofstream out(source);
        out << "language = ui-test\nname = Synthetic UI\n2:1 = Text\n";
    }
    activate("Import Translation…");
    drop(source);
    expect(std::filesystem::is_regular_file(folder / "ui-test.lang"), "UI imports the validated synthetic file");
    const auto &languages = ui::text_languages();
    expect(std::find(languages.codes.begin(), languages.codes.end(), "ui-test") != languages.codes.end(),
        "successful import refreshes the cached language list");
    activate("Done");
    expect(!ui::translation_screen_open(), "Done closes the result");
    const auto invalid = sandbox / "invalid.lang";
    {
        std::ofstream out(invalid);
        out << "not a translation";
    }
    activate("Import Translation…");
    drop(invalid);
    expect(ui::translation_screen_open() && !std::filesystem::exists(folder / "invalid.lang"),
        "invalid UI imports show a result without creating a translation");
    frame(nullptr, true);
    expect(!ui::translation_screen_open(), "Back closes the failure result");
    text::set_language("original", {});
    ui::refresh_text_languages();
    layer.set_interactive(false);
}

void save_screen_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    namespace sd = savedata;
    const auto previous = sd::memory_stick();
    const auto target = sandbox / "PublicMemoryStick";
    const auto source = sandbox / "PublicSaveSource";
    sd::set_memory_stick(target);
    sd::Block key{};
    for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(i + 1);
    sd::remember_game_key("ULJM05800", key);
    sd::SaveFiles files{"ULJM05800", "", "MHP3RD.BIN", key};
    sd::SaveContents content;
    content.data.assign(2048, 0x5a);
    content.title = "Public synthetic save";
    std::string error;
    expect(sd::write_save(source, files, content, error), "synthetic encrypted public save writes");
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    auto frame = [&](const char *focused = nullptr, bool back = false) {
        layer.begin_frame();
        ui::begin_panel("##save-contract", "Public saves", "", false);
        ui::begin_content();
        if (focused) {
            auto *window = ImGui::GetCurrentWindow();
            const auto focus = window->GetID(focused);
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(focus, window);
            ImGui::SetNavCursorVisible(true);
        }
        if (ui::save_screen_open())
            ui::save_screen(back);
        else
            ui::save_rows();
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto activate = [&](const char *label) {
        frame(label);
        frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        frame();
    };
    auto drop = [&](const std::filesystem::path &path) {
        const std::string chosen = path.string();
        SDL_Event event{};
        event.type = SDL_EVENT_DROP_FILE;
        event.drop.windowID = SDL_GetWindowID(renderer.window());
        event.drop.data = chosen.c_str();
        expect(SDL_PushEvent(&event), "public save folder drop queues");
        renderer.pump_events();
        frame();
        frame();
    };
    frame();
    activate("Import Save…");
    expect(ui::save_screen_open(), "save import opens folder browser");
    drop(source);
    activate("Import this save");
    const auto imported = sd::load_save(target, files);
    expect(imported.status == sd::LoadStatus::Ok && imported.contents.data == content.data,
        "real UI import preserves exact decrypted synthetic payload");
    activate("Later");
    expect(!ui::save_screen_open() && !ui::take_restart_request(), "Later closes without restart request");
    content.data.assign(2048, 0xa5);
    expect(sd::write_save(source, files, content, error), "replacement public save writes");
    activate("Import Save…");
    drop(source);
    activate("Back up now");
    activate("Replace and import");
    expect(sd::load_save(target, files).contents.data == content.data,
        "replacement imports second exact synthetic payload");
    bool backup{};
    for (const auto &entry : std::filesystem::recursive_directory_iterator(sd::savedata_root(target) / ".backup")) {
        if (entry.path().filename() == "MHP3RD.BIN") backup = true;
    }
    expect(backup, "replacement keeps prior encrypted public save in backup");
    activate("Restart now");
    expect(ui::take_restart_request() && !ui::take_restart_request(), "restart request is delivered exactly once");
    const auto destination = sandbox / "PublicSaveExport";
    std::filesystem::create_directories(destination);
    activate("Export Save…");
    drop(destination);
    bool exported{};
    for (const auto &entry : std::filesystem::recursive_directory_iterator(destination)) {
        if (entry.path().filename() == "MHP3RD.BIN") exported = true;
    }
    expect(exported, "real export UI creates portable encrypted save");
    frame(nullptr, true);
    expect(!ui::save_screen_open(), "Back closes save export result");
    activate("Back Up Saves…");
    activate("Back up to the backups folder");
    activate("Done");
    expect(!ui::save_screen_open(), "backup UI completes and returns to menu");
    const bool timestamp = settings::current().backup_timestamp;
    settings::current().backup_timestamp = false;
    const auto backup_target = sandbox / "PublicExplicitBackup";
    std::filesystem::create_directories(backup_target);
    activate("Back Up Saves…");
    activate("Back up to another folder…");
    drop(backup_target);
    activate("Done");
    expect(std::filesystem::is_regular_file(backup_target / "ULJM05800" / "MHP3RD.BIN"),
        "explicit backup contains encrypted save without timestamp");
    activate("Back Up Saves…");
    activate("Back up to another folder…");
    drop(backup_target);
    activate("Cancel");
    expect(ui::save_screen_open(), "conflicting backup cancellation returns to backup options");
    activate("Back up to another folder…");
    drop(backup_target);
    activate("Replace the backup");
    activate("Done");
    expect(!ui::save_screen_open(), "confirmed conflicting backup replacement completes");
    settings::current().backup_timestamp = timestamp;

    const auto invalid = sandbox / "PublicInvalidSave";
    std::filesystem::create_directories(invalid);
    std::ofstream(invalid / "PARAM.SFO") << "public invalid metadata";
    activate("Import Save…");
    drop(invalid);
    activate("Cancel");
    expect(!ui::save_screen_open() && sd::load_save(target, files).contents.data == content.data,
        "invalid save review cancellation preserves exact current payload");
    ui::request_backup_reminder("Public deterministic reminder contract");
    expect(ui::backup_reminder_due(), "explicit reminder becomes due after presented frames");
    expect(with_escape(renderer, [&] { return ui::run_backup_reminder(); }),
        "bounded Escape closes actual backup reminder without closing SDL window");
    expect(!ui::backup_reminder_due(), "closed requested reminder is consumed once");
    sd::set_memory_stick(previous);
    layer.set_interactive(false);
}

void tall_texture_pack_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &pack) {
    psprecomp::GuestMemory memory;
    gpu::DrawCall clear{};
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.through = true;
    clear.clear_mode = true;
    clear.clear_flags = 7;
    clear.has_vertex_color = true;
    clear.target.color_address = 0x04000000;
    clear.target.color_stride = 512;
    clear.target.color_format = 3;
    clear.target.depth_address = 0x04088000;
    gpu::Vertex low{}, high{};
    low.position = {0, 0, 0, 1};
    high.position = {480, 272, 65535, 1};
    low.color = high.color = 0xff000000;
    clear.vertices = {low, high};
    auto draw = clear;
    draw.clear_mode = false;
    draw.texture.enabled = true;
    draw.texture.address = 0x08040000;
    draw.texture.buffer_width = draw.texture.width = 4;
    draw.texture.height = 512;
    draw.texture.format = gpu::TextureFormat::Rgba8888;
    draw.texture.function = 3; // Replace, independently observable RGBA texels.
    for (unsigned y = 0; y < 512; ++y)
        for (unsigned x = 0; x < 4; ++x)
            memory.store32(draw.texture.address + (y * 4 + x) * 4, y < 272 ? 0xffff00ff : 0xffffff00);
    gpu::TexturePackOptions options;
    gpu::TexturePackKey upper{}, whole{};
    std::uint32_t width{}, height{};
    expect(gpu::compute_texture_pack_key(memory, draw.texture, 272, options, upper, width, height) &&
            gpu::compute_texture_pack_key(memory, draw.texture, 512, options, whole, width, height) &&
            !(upper == whole),
        "public tall texture fixture has distinct top-272 and complete hashes");
    std::ofstream(pack / "textures.ini") << "[games]\nNPJB40001 = true\n[options]\nhash = xxh64\n[hashes]\n"
                                         << gpu::format_texture_pack_key(upper) << " = red.png\n";
    renderer.reload_texture_pack();
    auto picture = [&] {
        renderer.begin_frame();
        renderer.submit(clear, memory);
        renderer.submit(draw, memory);
        renderer.present(0x04000000);
        std::vector<std::uint8_t> pixels;
        std::uint32_t w{}, h{};
        if (!renderer.read_frame(pixels, w, h) || pixels.size() < (h / 2 * w + w / 2) * 4 + 4) return 0u;
        const auto at = (h / 2 * w + w / 2) * 4;
        return std::uint32_t(pixels[at]) | std::uint32_t(pixels[at + 1]) << 8 | std::uint32_t(pixels[at + 2]) << 16 |
            std::uint32_t(pixels[at + 3]) << 24;
    };
    auto through = [&](float max_v) {
        draw.through = true;
        draw.primitive = gpu::PrimitiveType::Sprites;
        low.position = {50, 50, 0, 1};
        high.position = {430, 230, 0, 1};
        low.color = high.color = 0xffffffff;
        low.texcoord = {0, 0};
        high.texcoord = {4, max_v};
        draw.vertices = {low, high};
    };
    through(100);
    unsigned color = 0;
    for (int wait = 0; wait < 60 && color != 0xff0000ff; ++wait) {
        color = picture();
        SDL_Delay(5);
    }
    expect(color == 0xff0000ff, "initial through draw hashes at least 272 rows and loads its red replacement");
    through(200);
    expect(picture() == 0xff0000ff, "a smaller cached V extent retains the top-row replacement");
    through(400);
    expect(picture() == 0xffff00ff, "growing cached V extent rehashes all 512 rows and restores original magenta");
    through(200);
    expect(picture() == 0xffff00ff, "a later smaller draw keeps the complete-height cache identity");
    renderer.reload_texture_pack();
    for (int wait = 0; wait < 60 && picture() != 0xff0000ff; ++wait) SDL_Delay(5);
    expect(picture() == 0xff0000ff, "pack reload resets seen-height tracking and reselects the top-row image");
    draw.through = false;
    draw.primitive = gpu::PrimitiveType::Triangles;
    low.position = {-0.8f, -0.8f, 0, 1};
    high.position = {0.8f, -0.8f, 0, 1};
    auto top = low;
    top.position = {0, 0.8f, 0, 1};
    top.texcoord = {2, 100};
    draw.vertices = {low, high, top};
    for (auto matrix : {&draw.world, &draw.view, &draw.projection, &draw.texture_matrix}) {
        matrix->fill(0);
        (*matrix)[0] = (*matrix)[5] = (*matrix)[10] = (*matrix)[15] = 1;
    }
    draw.viewport.x_scale = 240;
    draw.viewport.y_scale = -136;
    draw.viewport.x_offset = 240;
    draw.viewport.y_offset = 136;
    expect(picture() == 0xffff00ff, "transformed draw treats a tall texture as complete regardless of its UV maximum");
}

void texture_menu_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    std::filesystem::create_directories(sandbox / "Downloads");
    set_environment("HOME", install::path_to_utf8(sandbox).c_str());
    set_environment("USERPROFILE", install::path_to_utf8(sandbox).c_str());
    auto &layer = ui::Layer::get();
    auto &io = ImGui::GetIO();
    ScriptedUiMouse mouse(renderer.window());
    auto frame = [&] {
        mouse.prepare_frame();
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    auto press_key = [&](ImGuiKey key) {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
        frame();
    };
    auto focus = [&](const char *label) {
        for (auto *w : GImGui->Windows) {
            if (std::string_view(w->Name).find("##menu/content") == std::string_view::npos) continue;
            ImGui::FocusWindow(w);
            ImGui::SetFocusID(w->GetID(label), w);
            frame();
            return GImGui->NavId == w->GetID(label) && GImGui->NavIdIsAlive;
        }
        return false;
    };
    ui::open_menu_over_game();
    frame();
    frame();
    const auto active_tab = [] {
        for (auto *window : GImGui->Windows)
            if (std::string_view(window->Name).find("##menu/tab_strip") != std::string_view::npos)
                return window->StateStorage.GetInt(window->GetID("previous_tab"), -1);
        return -1;
    };
    auto back = [&] {
        layer.request_back();
        frame();
    };
    auto resume_from_tab = [&](int tab) {
        expect(active_tab() == tab && ui::texture_pack_screen_open() && !ui::texture_pack_import_busy(),
            "an idle texture screen stays open behind the selected tab");
        back();
        expect(
            !ui::menu_over_game() && !ui::take_quit_request(), "Back resumes from a tab with a hidden texture screen");
        ui::open_menu_over_game();
        frame();
        frame();
    };
    expect(focus("Import Texture Pack…"), "Video offers the texture browser");
    press_key(ImGuiKey_Space);
    expect(ui::texture_pack_screen_path() == "Import Textures › Choose Folder", "Video opens the idle browser");
    for (int tab = 1; tab <= 5; ++tab) {
        press_key(ImGuiKey_W);
        resume_from_tab(tab);
    }
    press_key(ImGuiKey_W);
    press_key(ImGuiKey_W);
    expect(active_tab() == 0 && ui::texture_pack_screen_open(), "returning to Video restores the browser");
    back();
    expect(ui::menu_over_game() && ui::texture_pack_screen_open(), "Back from Downloads stays inside the browser");
    // Ascend one directory at a time, then leave the browser at the root.
    for (auto dir = sandbox; dir.has_relative_path() && ui::texture_pack_screen_open(); dir = dir.parent_path()) back();
    back();
    expect(ui::menu_over_game() && !ui::texture_pack_screen_open(), "browser Back returns to Video");

    const auto installed = sandbox / "textures" / "NPJB40001";
    std::filesystem::create_directories(installed);
    std::ofstream(installed / "marker") << "synthetic";
    press_key(ImGuiKey_Q);
    expect(focus("Remove Installed Texture Pack…"), "System offers installed pack removal");
    press_key(ImGuiKey_Space);
    expect(ui::texture_pack_screen_path() == "Remove Texture Pack", "System opens the removal confirmation");
    press_key(ImGuiKey_W);
    press_key(ImGuiKey_W);
    resume_from_tab(1);
    press_key(ImGuiKey_Q);
    press_key(ImGuiKey_Q);
    back();
    expect(ui::menu_over_game() && !ui::texture_pack_screen_open() && std::filesystem::exists(installed / "marker"),
        "Back on the visible confirmation keeps the installed pack and returns to System");
    frame();
    expect(focus("Remove Installed Texture Pack…"), "System can reopen removal");
    press_key(ImGuiKey_Space);
    expect(focus("Remove Installed Texture Pack"), "confirmation offers removal");
    io.AddKeyEvent(ImGuiKey_Space, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Space, false);
    expect(ui::texture_pack_import_busy(), "confirmed removal starts a protected transfer");
    // The first removal tick can start the worker but cannot collect its result yet.
    layer.request_menu_close();
    io.AddKeyEvent(ImGuiKey_Q, true);
    back();
    expect(ui::menu_over_game() && ui::texture_pack_import_busy(), "busy removal blocks closing the menu");
    io.AddKeyEvent(ImGuiKey_Q, false);
    for (int i = 0; i < 100 && ui::texture_pack_import_busy(); ++i) {
        SDL_Delay(5);
        frame();
    }
    frame();
    expect(active_tab() == 6 && !ui::texture_pack_import_busy() && !std::filesystem::exists(installed),
        "removal blocks switching tabs until the worker finishes");
    back();
    expect(ui::menu_over_game() && !ui::texture_pack_screen_open(), "Back dismisses the result on System");
    back();
    expect(!ui::menu_over_game(), "Back closes System once the removal result is dismissed");
}

void texture_pack_screen_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    const auto pack = sandbox / "PublicTextures";
    std::filesystem::create_directories(pack);
    std::ofstream(pack / "textures.ini")
        << "[games]\nNPJB40001 = true\n[options]\nhash = xxh64\n[hashes]\n000000000000000000000001 = red.png\n";
    // Independently generated PNG chunks for a single public red RGBA pixel.
    const std::array<std::uint8_t, 70> png{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49,
        0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15,
        0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0, 0x1f,
        0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
        0x42, 0x60, 0x82};
    {
        std::ofstream out(pack / "red.png", std::ios::binary);
        out.write(reinterpret_cast<const char *>(png.data()), png.size());
    }
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    auto frame = [&](bool back = false, const char *focused_row = nullptr) {
        layer.begin_frame();
        ui::begin_panel("##texture-import-contract", "Public texture import", "", false);
        ui::begin_content();
        ImGuiID focus{};
        if (focused_row) {
            auto *window = ImGui::GetCurrentWindow();
            focus = window->GetID(focused_row);
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(focus, window);
            ImGui::SetNavCursorVisible(true);
        }
        ui::texture_pack_import_tick();
        if (ui::texture_pack_screen_open())
            ui::texture_pack_screen(back);
        else {
            ui::texture_pack_rows();
            ui::texture_pack_data_rows();
        }
        const bool found = focus && GImGui->NavId == focus && GImGui->NavIdIsAlive;
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
        return found;
    };
    auto press = [&](ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        frame();
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    frame();
    frame(false, "Import Texture Pack…");
    press(ImGuiKey_Space);
    expect(ui::texture_pack_screen_open(), "texture import row opens actual folder browser");
    const std::string path = pack.string();
    SDL_Event drop{};
    drop.type = SDL_EVENT_DROP_FILE;
    drop.drop.windowID = SDL_GetWindowID(renderer.window());
    drop.drop.data = path.c_str();
    expect(SDL_PushEvent(&drop), "public texture pack drop queues");
    renderer.pump_events();
    frame();
    bool review{};
    for (int settle = 0; settle < 100 && !review; ++settle) {
        SDL_Delay(5);
        review = frame(false, "Copy into Yakumo's data folder");
    }
    expect(review, "asynchronous texture check reaches valid-copy review");
    press(ImGuiKey_Space);
    for (int settle = 0; settle < 100 && ui::texture_pack_import_busy(); ++settle) {
        SDL_Delay(5);
        frame();
    }
    frame();
    expect(!ui::texture_pack_import_busy() &&
            std::filesystem::is_regular_file(sandbox / "textures" / "NPJB40001" / "red.png"),
        "confirmed texture import installs the public PNG through real copy worker");
    expect(settings::current().texture_pack && settings::current().texture_pack_folder.empty(),
        "successful copy enables installed texture pack");
    frame(true);
    expect(!ui::texture_pack_screen_open(), "back closes texture import result");
    auto choose = [&](const std::filesystem::path &source, const char *action) {
        frame(false, "Import Texture Pack…");
        press(ImGuiKey_Space);
        const std::string chosen = source.string();
        drop.drop.data = chosen.c_str();
        expect(SDL_PushEvent(&drop), "additional texture source drop queues");
        renderer.pump_events();
        frame();
        bool ready{};
        for (int settle = 0; settle < 100 && !ready; ++settle) {
            SDL_Delay(5);
            ready = frame(false, action);
        }
        expect(ready, "texture review offers the requested public action");
        frame(false, action); // Apply explicit focus after review's default-focus request.
    };
    choose(pack, "Use it where it is");
    press(ImGuiKey_Space);
    frame();
    expect(settings::current().texture_pack_folder == pack.string(),
        "in-place import selects source without changing installed copy");
    expect(std::filesystem::is_regular_file(sandbox / "textures" / "NPJB40001" / "red.png"),
        "in-place import preserves installed PNG");
    expect(renderer.texture_pack_folder() == pack.string(), "renderer reports the actual in-place pack source");
    tall_texture_pack_contracts(renderer, pack);
    frame(true);

    choose(pack, "Copy and replace");
    press(ImGuiKey_Space);
    for (int settle = 0; settle < 100 && ui::texture_pack_import_busy(); ++settle) {
        SDL_Delay(5);
        frame();
    }
    frame();
    expect(!ui::texture_pack_import_busy() && settings::current().texture_pack_folder.empty(),
        "replacement restores installed source after copying");
    bool backed_up{};
    for (const auto &entry : std::filesystem::recursive_directory_iterator(sandbox / "textures" / ".backup")) {
        if (entry.path().filename() == "red.png") backed_up = true;
    }
    expect(backed_up, "replacement retains old public PNG in backup");
    frame(true);

    const auto invalid = sandbox / "InvalidTextures";
    std::filesystem::create_directories(invalid);
    std::ofstream(invalid / "textures.ini") << "[options]\nhash = unsupported\n";
    choose(invalid, "Choose another folder");
    press(ImGuiKey_Space);
    expect(ui::texture_pack_screen_open() && !ui::texture_pack_import_busy(),
        "rejected pack returns to browser without starting copy");
    // Back ascends folders first; finish with the review's explicit Cancel row.
    const std::string rejected = invalid.string();
    drop.drop.data = rejected.c_str();
    expect(SDL_PushEvent(&drop), "rejected pack can be selected again");
    renderer.pump_events();
    frame();
    bool can_cancel{};
    for (int settle = 0; settle < 100 && !can_cancel; ++settle) {
        SDL_Delay(5);
        can_cancel = frame(false, "Cancel");
    }
    expect(can_cancel, "invalid texture review provides Cancel");
    frame(false, "Cancel");
    press(ImGuiKey_Space);
    expect(!ui::texture_pack_screen_open(), "cancel closes rejected texture review");
    expect(settings::current().texture_pack_folder.empty() && settings::current().texture_pack,
        "invalid import leaves successful installed selection intact");
    auto removal = [&] {
        frame(false, "Remove Installed Texture Pack…");
        press(ImGuiKey_Space);
        frame();
        expect(ui::texture_pack_screen_open() && !ui::texture_pack_import_busy(),
            "pack removal requires confirmation before doing work");
    };
    removal();
    frame(false, "Cancel");
    press(ImGuiKey_Space);
    expect(!ui::texture_pack_screen_open() && std::filesystem::exists(sandbox / "textures" / "NPJB40001" / "red.png"),
        "cancelling removal preserves installed files");
    settings::current().texture_pack_folder = pack.string();
    renderer.reload_texture_pack();
    removal();
    frame(false, "Remove Installed Texture Pack");
    press(ImGuiKey_Space);
    for (int settle = 0; settle < 100 && ui::texture_pack_import_busy(); ++settle) {
        SDL_Delay(5);
        frame();
    }
    frame();
    expect(!ui::texture_pack_import_busy() && !std::filesystem::exists(sandbox / "textures" / "NPJB40001") &&
            !renderer.texture_pack_held(),
        "confirmed removal completes and releases the renderer hold");
    expect(std::filesystem::is_regular_file(pack / "red.png") &&
            std::filesystem::is_directory(sandbox / "textures" / ".backup") &&
            settings::current().texture_pack_folder == pack.string() && renderer.texture_pack_folder() == pack.string(),
        "removal keeps external pack selected and preserves backups");
    frame(true);
    settings::current().texture_pack_folder.clear();
    settings::current().texture_pack = false;
    renderer.set_texture_pack(false);
    layer.set_interactive(false);
}

void mods_screen_contracts(
    gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox, psprecomp::Runtime &runtime) {
    // Construct a tiny ISO9660 image and archive entirely from public bytes.
    // It contains two eight-byte entries and no game executable or assets.
    constexpr std::size_t block = 2048;
    std::vector<std::uint8_t> image(26 * block);
    auto store = [&](std::size_t offset, std::uint32_t value) {
        for (int byte = 0; byte < 4; ++byte) image[offset + byte] = value >> (byte * 8);
    };
    auto record = [&](std::size_t offset, const std::string &name, std::uint32_t lba, std::uint32_t size,
                      bool directory) {
        image[offset] = static_cast<std::uint8_t>((33 + name.size() + 1) & ~1u);
        store(offset + 2, lba);
        store(offset + 10, size);
        image[offset + 25] = directory ? 2 : 0;
        image[offset + 32] = static_cast<std::uint8_t>(name.size());
        std::copy(name.begin(), name.end(), image.begin() + offset + 33);
    };
    image[16 * block] = 1;
    std::copy_n("CD001", 5, image.begin() + 16 * block + 1);
    image[16 * block + 6] = 1;
    record(16 * block + 156, std::string(1, '\0'), 20, block, true);
    record(20 * block, "PSP_GAME", 21, block, true);
    record(21 * block, "USRDIR", 22, block, true);
    record(22 * block, "DATA.BIN;1", 23, block * 3, false);
    mods::p3rd::Directory directory;
    directory.directory_blocks = 1;
    directory.blocks = {1, 2, 3};
    directory.sizes = {{0, 8}, {1, 8}};
    directory.trailer.resize(block - 28);
    mods::p3rd::encrypt(directory.trailer, 0, 28);
    const auto header = directory.encode();
    expect(header.size() == block, "synthetic archive directory fills exactly one block");
    std::copy(header.begin(), header.end(), image.begin() + 23 * block);
    std::vector<std::uint8_t> entry(block);
    std::copy_n("PUBLIC!!", 8, entry.begin());
    mods::p3rd::encrypt(entry, 1, 0);
    std::copy(entry.begin(), entry.end(), image.begin() + 24 * block);
    std::fill(entry.begin(), entry.end(), 0);
    std::copy_n("SECOND!!", 8, entry.begin());
    mods::p3rd::encrypt(entry, 2, 0);
    std::copy(entry.begin(), entry.end(), image.begin() + 25 * block);
    const auto iso_path = sandbox / "public-mod-fixture.iso";
    {
        std::ofstream out(iso_path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(image.data()), image.size());
    }
    const auto folder = sandbox / "mods" / "Public";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "mod.ini")
        << "[MOD INFO]\nName=Public contract\nAuthor=Test fixture\nDescription=Synthetic eight-byte replacement\nType=File\nVersion=HD\nFiles=replacement.bin\nTarget=0000\n";
    std::ofstream(folder / "replacement.bin", std::ios::binary) << "CHANGED!";
    IsoImage disc(iso_path);
    mods::attach_disc(&disc);
    auto *session = mods::session();
    expect(session && session->library().mods().size() == 1, "public synthetic archive creates a real mod session");
    if (!session || session->library().mods().empty()) {
        mods::attach_disc(nullptr);
        return;
    }
    const auto id = session->library().mods().front().id;
    expect(!session->library().enabled(id), "new public mod starts disabled");
    auto check_entry = [&](std::uint64_t offset, std::uint32_t expected, std::uint64_t into, std::uint64_t size) {
        const auto at = mods::entry_at_offset(offset);
        expect(at && at->entry == expected && at->into == into && at->size == size,
            "archive lookup agrees with the active entry boundaries and exact sizes");
    };
    check_entry(2 * block + 7, 1, 7, 8);
    expect(!mods::read_archive_entry(2, block) && !mods::read_archive_entry(1, 7),
        "archive inspection rejects unknown entries and oversized allocations");
    const auto original_entry = mods::read_archive_entry(1, 8);
    expect(original_entry && original_entry->offset == 2 * block && original_entry->bytes.size() == 8,
        "archive inspection reads the complete original entry within its bound");
    expect(!mods::entry_at_offset(0) && !mods::entry_at_offset(2 * block + 8),
        "archive lookup rejects directory bytes and exact-size padding");
    {
        std::ofstream out(folder / "replacement.bin", std::ios::binary);
        out << std::string(block + 17, 'G');
    }
    session->library().set_enabled(id, true);
    session->commit();
    expect(session->restart_pending() && !mods::serving(), "growing mod waits for restart");
    check_entry(2 * block, 1, 0, 8);
    mods::attach_disc(&disc);
    session = mods::session();
    expect(session && mods::serving(), "restart activates grown archive layout");
    check_entry(2 * block + 16, 0, block + 16, block + 17);
    check_entry(3 * block, 1, 0, 8);
    if (auto inspected = mods::read_archive_entry(1, 8)) {
        expect(inspected->offset == 3 * block, "archive inspection uses the active virtual layout");
        mods::p3rd::decrypt(inspected->bytes, 3, 0);
        expect(std::string(inspected->bytes.begin(), inspected->bytes.end()) == "SECOND!!",
            "archive inspection preserves moved entry data");
    } else {
        expect(false, "archive inspection can read a moved entry");
    }
    expect(!mods::entry_at_offset(2 * block + 17) && !mods::entry_at_offset(4 * block),
        "grown archive lookup rejects padding and archive end");
    std::array<std::uint8_t, 8> moved{};
    expect(mods::read_data_bin(3 * block, moved) == moved.size(), "moved entry is readable");
    mods::p3rd::decrypt(moved, 3, 0);
    expect(std::string(moved.begin(), moved.end()) == "SECOND!!", "moved entry is re-keyed for its new offset");
    session->library().set_enabled(id, false);
    session->commit();
    check_entry(3 * block, 1, 0, 8);
    mods::attach_disc(&disc);
    session = mods::session();
    check_entry(2 * block, 1, 0, 8);
    std::ofstream(folder / "replacement.bin", std::ios::binary) << "CHANGED!";

    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    ImVec2 click{};
    ScriptedUiMouse mouse(renderer.window());
    auto frame = [&](bool back = false, bool scroll = false, const char *focused_row = nullptr) {
        mouse.prepare_frame();
        layer.begin_frame();
        ui::begin_panel("##mods-contract", "Mod contract", "", false);
        ui::begin_content();
        if (focused_row) {
            auto *window = ImGui::GetCurrentWindow();
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(window->GetID(focused_row), window);
            ImGui::SetNavCursorVisible(true);
        }
        ui::mods_page(back);
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        click = {(min.x + max.x) * .5f, (min.y + max.y) * .5f};
        if (scroll) ImGui::SetScrollHereY(1);
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        if (ui::text_input_open()) ui::text_input_frame();
        layer.end_frame();
        renderer.present_ui(false);
    };
    frame(false, true);
    frame(false, true);
    frame();
    // Reproduce a touch scenario's remaining source deterministically. The
    // next synthetic mouse click must still press/release in its two frames.
    ImGui::GetIO().AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
    mouse.move(click);
    mouse.button(true);
    frame();
    expect(ImGui::GetIO().MouseSource == ImGuiMouseSource_Mouse && ImGui::GetIO().MouseClicked[0],
        "synthetic mod mouse press is not deferred by a previous touch source");
    mouse.button(false);
    frame();
    expect(ImGui::GetIO().MouseReleased[0], "synthetic mod mouse release is processed in its own frame");
    expect(ui::mods_screen_open(), "selecting installed mod opens real details screen");
    frame();
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, true);
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, false);
    frame();
    expect(session->library().enabled(id) && mods::serving(),
        "details toggle activates public replacement through real session");
    std::array<std::uint8_t, 8> bytes{};
    expect(mods::read_data_bin(block, bytes) == bytes.size(), "active UI mod serves replacement bytes");
    mods::p3rd::decrypt(bytes, 1, 0);
    expect(std::string(bytes.begin(), bytes.end()) == "CHANGED!", "replacement selected in UI reaches archive reads");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, true);
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, false);
    frame();
    expect(!session->library().enabled(id) && !mods::serving(), "details toggle restores original archive");
    frame(true);
    expect(!ui::mods_screen_open() && !ui::take_mods_restart_request(),
        "back closes mod details without requesting restart");
    const auto incoming = sandbox / "Incoming";
    std::filesystem::create_directories(incoming);
    std::ofstream(incoming / "mod.ini")
        << "[MOD INFO]\nName=Imported public contract\nType=File\nVersion=HD\nFiles=replacement.bin\nTarget=0000\n";
    std::ofstream(incoming / "replacement.bin", std::ios::binary) << "IMPORT!!";
    auto press = [&](ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        frame();
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    frame();
    frame();
    frame(false, false, "Import Mod…");
    press(ImGuiKey_Space);
    for (int settle = 0; settle < 4 && !ui::mods_screen_open(); ++settle) frame();
    expect(ui::mods_screen_open(), "import row opens mod folder browser");
    const std::string dropped_path = incoming.string();
    SDL_Event drop{};
    drop.type = SDL_EVENT_DROP_FILE;
    drop.drop.windowID = SDL_GetWindowID(renderer.window());
    drop.drop.data = dropped_path.c_str();
    expect(SDL_PushEvent(&drop), "synthetic mod folder drop queues");
    renderer.pump_events();
    frame();
    frame();
    frame();
    frame(false, false, "Import This Mod");
    press(ImGuiKey_Space);
    for (int settle = 0; settle < 5 && session->library().mods().size() != 2; ++settle) frame();
    frame();
    expect(session->library().mods().size() == 2 &&
            std::filesystem::is_regular_file(sandbox / "mods" / "Incoming" / "replacement.bin"),
        "review confirmation imports public mod and refreshes real library");
    expect(std::all_of(session->library().mods().begin(), session->library().mods().end(),
               [&](const auto &mod) { return !session->library().enabled(mod.id); }),
        "imported mods stay disabled");
    frame(true);
    expect(!ui::mods_screen_open(), "back closes import result");
    frame(false, false, "Import Mod…");
    frame(false, false, "Import Mod…");
    press(ImGuiKey_Space);
    std::ofstream(incoming / "replacement.bin", std::ios::binary) << "SECOND!!";
    expect(SDL_PushEvent(&drop), "replacement mod drop queues");
    renderer.pump_events();
    frame();
    frame();
    frame(false, false, "Import This Mod");
    frame(false, false, "Import This Mod");
    press(ImGuiKey_Space);
    frame();
    bool mod_backup{};
    for (const auto &backup : std::filesystem::recursive_directory_iterator(sandbox / "mods" / ".backup")) {
        if (backup.path().filename() == "replacement.bin") mod_backup = true;
    }
    expect(mod_backup && session->library().mods().size() == 2,
        "reimport replaces existing mod while preserving old public bytes in backup");
    frame(true);
    for (const auto &mod : session->library().mods()) session->library().set_enabled(mod.id, true);
    session->commit();
    frame();
    expect(!session->wanted().conflicts.empty(), "two enabled public file mods expose actual same-file conflict");
    frame(false, false, "Use Mods");
    press(ImGuiKey_Space);
    expect(!session->library().master() && !mods::serving(),
        "master off restores unmodified archive despite enabled mods");
    frame(false, false, "Use Mods");
    press(ImGuiKey_Space);
    expect(session->library().master(), "master toggle restores enabled mod policy");
    for (const auto &mod : session->library().mods()) session->library().set_enabled(mod.id, false);
    session->commit();
    const auto gear_folder = sandbox / "mods" / "ZEquipment";
    std::filesystem::create_directories(gear_folder);
    std::ofstream(gear_folder / "mod.ini") << "[MOD INFO]\nName=Public equipment\nType=EquipHEAD\nFiles=helmet.bin\n";
    std::ofstream(gear_folder / "helmet.bin", std::ios::binary) << "PUBLIC!!";
    session->rescan();
    const auto gear = std::find_if(session->library().mods().begin(), session->library().mods().end(),
        [](const auto &mod) { return mod.name == "Public equipment"; });
    expect(gear != session->library().mods().end() && gear->slots.size() == 1,
        "public equipment mod exposes one real armor slot");
    if (gear != session->library().mods().end()) {
        const auto gear_id = gear->id;
        for (int move = 0; move < 3; ++move) session->library().move(gear_id, -1);
        session->commit();
        frame(false, true);
        frame(false, true);
        frame();
        ImGui::GetIO().AddMousePosEvent(click.x, click.y);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        expect(ui::mods_screen_open(), "equipment row opens details");
        frame(false, false, "Replaces (Head armour)");
        frame(false, false, "Replaces (Head armour)");
        press(ImGuiKey_Space);
        expect(ui::text_input_open(), "equipment replacement opens filtered hex editor");
        ImGui::GetIO().AddInputCharactersUTF8("0000");
        press(ImGuiKey_Enter);
        frame();
        const auto chosen = session->library().choice(gear_id);
        expect(chosen.slots.size() == 1 && chosen.slots[0] == mods::FileId{0},
            "equipment hex editor stores exact public file id");
        frame(false, false, "Use My Current Armor");
        press(ImGuiKey_Space);
        expect(session->library().choice(gear_id).slots[0] == mods::FileId{0},
            "absent game hunter leaves configured armor slot unchanged");
        frame(false, false, "No Armor");
        press(ImGuiKey_Space);
        auto &ram = runtime.memory();
        ram.store16(game::kCharacter, 0xff34); // Public one-letter hunter.
        ram.store8(game::kCharacter + game::kCharacterSex, 0);
        ram.store8(game::kCharacter + game::kCharacterInnerWear, 0);
        const auto worn = game::kCharacter + game::kCharacterArmor + 4 * game::kEquipmentRecord;
        ram.store8(worn, 1);
        ram.store8(worn + 1, 4);
        ram.store16(worn + 2, 1);
        ram.store16(game::kArmorFileBase + 8, 10);
        ram.store16(game::kArmorFileBase + 10, 20);
        ram.store16(game::kHeadData + game::kArmorRecord, 3);
        ram.store8(game::kHeadData + game::kArmorRecord + 4, 0x0f);
        frame(false, false, "Use My Current Armor");
        press(ImGuiKey_Space);
        expect(session->library().choice(gear_id).slots[0] == mods::FileId{13} && session->library().enabled(gear_id),
            "loaded synthetic hunter selects exact worn head model and enables mod");
        frame(false, false, "No Armor");
        press(ImGuiKey_Space);
        expect(session->library().choice(gear_id).slots[0] == mods::FileId{10},
            "No armor selects synthetic bare head base model");
        ram.store16(game::kCharacter, 0);
        frame(true);
        expect(!ui::mods_screen_open(), "Back closes equipment details");
    }
    layer.set_interactive(false);
    mods::attach_disc(nullptr);
}

void camera_probe_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    psprecomp::Runtime runtime(32u * 1024u * 1024u);
    auto &memory = runtime.memory();
    gpu::DrawCall scene{};
    scene.primitive = gpu::PrimitiveType::Triangles;
    scene.has_vertex_color = true;
    scene.target.color_address = 0x04000000;
    scene.target.color_stride = 512;
    scene.target.color_format = 3;
    scene.viewport.x_scale = 240;
    scene.viewport.y_scale = -136;
    scene.viewport.x_offset = 240;
    scene.viewport.y_offset = 136;
    for (auto matrix : {&scene.world, &scene.view, &scene.projection, &scene.texture_matrix}) {
        matrix->fill(0);
        (*matrix)[0] = (*matrix)[5] = (*matrix)[10] = (*matrix)[15] = 1;
    }
    for (auto position : {std::array<float, 4>{-.2f, -.2f, 0, 1}, {.2f, -.2f, 0, 1}, {0, .2f, 0, 1}}) {
        gpu::Vertex vertex{};
        vertex.position = position;
        vertex.color = 0xffffffff;
        scene.vertices.push_back(vertex);
    }
    std::ostringstream detector_trace;
    struct RestoreOutput {
        std::streambuf *previous;
        ~RestoreOutput() { std::cout.rdbuf(previous); }
    } restore{std::cout.rdbuf(detector_trace.rdbuf())};
    float previous{};
    const std::array<float, 9> yaws{0, 5, 10, 18, 26, 34, 42, 50, 58};
    for (std::size_t frame = 0; frame < yaws.size(); ++frame) {
        const float yaw = yaws[frame];
        const float radians = yaw * 0.017453292519943295f;
        scene.view[0] = scene.view[10] = std::cos(radians);
        scene.view[2] = std::sin(radians);
        scene.view[8] = -std::sin(radians);
        memory.store32(0x08000020, std::bit_cast<std::uint32_t>(yaw));
        memory.store32(0x08000024, std::bit_cast<std::uint32_t>(yaw - previous));
        memory.store32(0x08000028, std::bit_cast<std::uint32_t>(static_cast<float>(frame)));
        memory.store32(0x08000040, 30000 + static_cast<int>(yaw * 100));
        memory.store32(0x08000080, std::bit_cast<std::uint32_t>(scene.view[2]));
        memory.store16(0x08000180, static_cast<std::uint16_t>(30000 + frame * 1150));
        memory.store16(
            0x08000182, static_cast<std::uint16_t>(frame < 3 ? 100 + frame * 1150 : 2400 + (frame - 2) * 333));

        renderer.begin_frame();
        renderer.submit(scene, memory);
        expect(renderer.present(0x04000000), "synthetic camera scene presents");
        const auto measured = renderer.camera();
        expect(measured.valid && std::fabs(measured.yaw - yaw) < .01f &&
                std::fabs(measured.turn - (yaw - previous)) < .01f,
            "camera measurement recovers known view yaw and per-frame turn");
        probe::camera_frame(runtime, 0);
        previous = yaw;
    }
    expect(memory.load32(0x08000120) == std::bit_cast<std::uint32_t>(1.25f) &&
            memory.load32(0x08000124) == std::bit_cast<std::uint32_t>(-2.5f),
        "diagnostic float poke parses and writes multiple values");
    expect(memory.load32(0x08000140) == std::bit_cast<std::uint32_t>(6.5f) &&
            memory.load32(0x08000144) == std::bit_cast<std::uint32_t>(6.5f),
        "diagnostic float finder writes explicitly selected matching copies");
    expect(memory.load32(0x08000160) == static_cast<std::uint32_t>(-7) &&
            memory.load32(0x08000164) == static_cast<std::uint32_t>(-7),
        "diagnostic integer finder writes signed replacement to selected copies");
    expect(detector_trace.str().find("[find-step] 2 fields moved by exactly 1150") != std::string::npos &&
            detector_trace.str().find("[find-step] 1 left") != std::string::npos,
        "step detector retains wrapped fixed-step angle and rejects inconsistent field");
    std::ifstream output(sandbox / "camera-candidates.txt");
    const std::string text{std::istreambuf_iterator<char>(output), {}};
    expect(text.find("yaw float angle 0x8000020") != std::string::npos,
        "camera detector retains a float angle that tracks measured turn");
    expect(text.find("yaw float rate 0x8000024") != std::string::npos,
        "camera detector retains a rate proportional to measured turn");
    expect(text.find("yaw float angle 0x8000028") == std::string::npos,
        "camera detector rejects a counter that stops tracking changed turn rate");
}

void bindings_editor_contracts(gpu::VulkanRenderer &renderer) {
    auto &player = settings::current();
    const auto saved = player;
    player.controls = input::layout(input::Preset::Default);
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    std::string notice;
    constexpr auto action = input::Action::StickUp;
    constexpr auto index = static_cast<int>(action);
    auto frame = [&](const char *kind = nullptr, int slot = 0) {
        layer.begin_frame();
        ui::begin_panel("##binding-edit-contract", "Public bindings", "", false);
        ui::begin_content();
        if (kind) {
            auto *window = ImGui::GetCurrentWindow();
            const std::string target(kind);
            const bool combo =
                target == "new" || target == "button" || target == "done" || target == "remove" || target == "name";
            const bool picker = target == "button" || target == "done";
            const bool conflict = target == "keep" || target == "fix";
            ImGui::PushID("bindings");
            if (combo) ImGui::PushID("combos");
            if (target != "new") ImGui::PushID(combo ? static_cast<int>(input::kActions) : index);
            if (picker) ImGui::PushID("picker");
            if (conflict) ImGui::PushID(0);
            if (target == "button") ImGui::PushID(slot);
            if (target == "chip") {
                ImGui::PushID("keys");
                ImGui::PushID(slot);
            }
            const auto id = window->GetID(kind);
            if (target == "chip") {
                ImGui::PopID();
                ImGui::PopID();
            }
            if (target == "button") ImGui::PopID();
            if (picker) ImGui::PopID();
            if (conflict) ImGui::PopID();
            if (target != "new") ImGui::PopID();
            if (combo) ImGui::PopID();
            ImGui::PopID();
            if (combo) ImGui::SetScrollY(window->ScrollMax.y);
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(id, window);
            ImGui::SetNavCursorVisible(true);
        }
        ui::bindings_editor(notice);
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Rebind"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        ui::bindings_capture_prompt();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto activate = [&](const char *kind, int slot, ImGuiKey key) {
        frame(kind, slot);
        frame(kind, slot);
        ImGui::GetIO().AddKeyEvent(key, true);
        frame(kind, slot);
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    auto captured_key = [&](SDL_Scancode scan) {
        SDL_Event event{};
        event.key.windowID = SDL_GetWindowID(renderer.window());
        event.key.scancode = scan;
        event.key.key = SDL_GetKeyFromScancode(scan, SDL_KMOD_NONE, false);
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.down = true;
        expect(SDL_PushEvent(&event), "editor binding key-down queues");
        renderer.pump_events();
        frame();
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        expect(SDL_PushEvent(&event), "editor binding key-up queues");
        renderer.pump_events();
        frame();
    };
    frame();
    activate("chip", 0, ImGuiKey_Delete);
    expect(input::count(player.controls.keys[index]) == 0 && !notice.empty(),
        "Delete clears focused movement binding and creates editable preset notice");
    activate("chip", 0, ImGuiKey_Space);
    expect(layer.capturing_binding(), "Add chip starts actual keyboard capture");
    captured_key(SDL_SCANCODE_F10);
    expect(!layer.capturing_binding() && player.controls.keys[index][0].inputs[0] == input::key(SDL_SCANCODE_F10),
        "editor capture stores exact F10 physical input");
    activate("chip", 1, ImGuiKey_Space);
    expect(layer.capturing_binding(), "second Add chip starts capture");
    captured_key(SDL_SCANCODE_F10);
    expect(input::count(player.controls.keys[index]) == 1, "duplicate captured binding does not add another slot");
    activate("chip", 0, ImGuiKey_Space);
    captured_key(SDL_SCANCODE_ESCAPE);
    expect(!layer.capturing_binding() && player.controls.keys[index][0].inputs[0] == input::key(SDL_SCANCODE_F10),
        "Escape cancels rebind and preserves existing physical input");
    frame("reset");
    expect(ui::bindings_focus_resettable(), "edited action exposes resettable focus");
    activate("reset", 0, ImGuiKey_Space);
    expect(player.controls.keys[index] == input::layout(input::Preset::Default).keys[index],
        "reset chip restores shipped movement bindings exactly");
    expect(!ui::bindings_summary(action).empty(), "restored action has meaningful binding summary");
    activate("new", 0, ImGuiKey_Space);
    expect(player.controls.combos.size() == 1 && player.controls.combos[0].buttons == 0,
        "New combination creates exactly one empty custom action");
    activate("button", 0x1000, ImGuiKey_Space);
    activate("button", 0x2000, ImGuiKey_Space);
    expect(player.controls.combos.size() == 1 && player.controls.combos[0].buttons == 0x3000,
        "combination picker selects exact Triangle plus Circle PSP bits");
    activate("done", 0, ImGuiKey_Space);
    activate("name", 0, ImGuiKey_Space);
    activate("button", 0x2000, ImGuiKey_Space);
    expect(player.controls.combos.size() == 1 && player.controls.combos[0].buttons == 0x1000,
        "reopened combination picker toggles one PSP bit independently");
    activate("done", 0, ImGuiKey_Space);
    activate("remove", 0, ImGuiKey_Space);
    expect(player.controls.combos.empty(), "remove chip deletes custom combination and its bindings");
    player.background_gamepad = true;
    player.controls.keys = {};
    player.controls.pad = {};
    const auto other = static_cast<int>(input::Action::StickDown);
    player.controls.keys[index][0].inputs[0] = input::key(SDL_SCANCODE_F9);
    player.controls.keys[other][0] = player.controls.keys[index][0];
    frame();
    expect(ui::bindings_conflicts() > 0, "identical physical inputs expose conflict warnings");
    activate("fix", 0, ImGuiKey_Space);
    expect(input::count(player.controls.keys[other]) == 0 && input::count(player.controls.keys[index]) == 1,
        "Fix removes conflicting action binding while preserving focused action");
    player.controls.keys[index][0].inputs[0] = input::key(SDL_SCANCODE_F8);
    player.controls.keys[other][0] = player.controls.keys[index][0];
    frame();
    const auto before_keep = ui::bindings_conflicts();
    activate("keep", 0, ImGuiKey_Space);
    expect(input::count(player.controls.keys[other]) == 1 && input::count(player.controls.keys[index]) == 1 &&
            ui::bindings_conflicts() < before_keep,
        "Keep both preserves both bindings and acknowledges conflict warning");
    player = saved;
    settings::save();
    layer.set_interactive(false);
}

void hud_editor_contracts(gpu::VulkanRenderer &renderer) {
    namespace hud = gpu::hud;
    auto &player = settings::current();
    const auto saved = player.hud;
    const auto saved_aspect = player.aspect;
    player.hud = {};
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    ScriptedUiMouse mouse(renderer.window());
    ui::open_hud_editor();
    const auto frame = [&](const char *focused = nullptr, bool back = false) {
        mouse.prepare_frame();
        layer.begin_frame();
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        if (focused) {
            if (auto *window = ImGui::FindWindowByName("##hud_editor")) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(focused), window);
                ImGui::SetNavCursorVisible(true);
            }
        }
        ui::hud_editor_frame(back);
        layer.end_frame();
        renderer.present_ui(true);
    };
    const auto activate = [&](const char *label, ImGuiKey key = ImGuiKey_Space) {
        frame(label);
        frame(label);
        ImGui::GetIO().AddKeyEvent(key, true);
        frame(label);
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    frame();
    frame();
    expect(ui::hud_editor_open(), "HUD editor opens without requiring private game data");
    activate("Block Scale", ImGuiKey_LeftArrow);
    expect(std::abs(player.hud.blocks[0].scale - 0.95f) < 0.001f, "HUD editor changes only the selected status scale");
    expect(player.hud.blocks[0].x == 0 && player.hud.blocks[0].y == 0 && player.hud.blocks[1] == hud::Placement{},
        "resizing preserves positions without coordinate sliders");
    activate("Block", ImGuiKey_RightArrow);
    activate("Block Scale", ImGuiKey_LeftArrow);
    expect(player.hud.blocks[1].scale < 1, "map can be resized independently");
    activate("Reset This Block");
    expect(player.hud.blocks[1] == hud::Placement{} && player.hud.blocks[0].scale < 1,
        "resetting one HUD block preserves another block's edits");
    activate("Block", ImGuiKey_RightArrow);
    activate("Block Scale", ImGuiKey_RightArrow);
    expect(player.hud.blocks[2].scale > 1, "items can be enlarged independently");
    activate("Restore HUD Defaults");
    expect(player.hud == hud::Layout{}, "HUD editor restores every position and scale");

    // Growing or shrinking a centred block used to move the panel to the
    // other side during the same slider interaction, stealing the pointer.
    for (const bool growing : {true, false}) {
        frame(nullptr, true);
        player.hud = {};
        player.hud.blocks[2].scale = growing ? 0.5f : 0.55f;
        gpu::hud::move_to(player.hud, gpu::hud::Part::Items, growing ? 198.0f : 190.0f, 150.0f);
        ui::open_hud_editor();
        frame();
        activate("Block", ImGuiKey_RightArrow);
        activate("Block", ImGuiKey_RightArrow);
        frame();
        auto *panel = ImGui::FindWindowByName("##hud_editor");
        const auto before = panel->Pos;
        const auto placement = player.hud.blocks[2];
        activate("Block Scale", growing ? ImGuiKey_RightArrow : ImGuiKey_LeftArrow);
        expect(panel->Pos.x == before.x && panel->Pos.y == before.y && player.hud.blocks[2].x == placement.x &&
                player.hud.blocks[2].y == placement.y && player.hud.blocks[2].scale != placement.scale,
            "scaling across screen centre keeps the panel and stored position stable on either side");
    }
    activate("Restore HUD Defaults");
    activate("Block", ImGuiKey_RightArrow); // Items -> Status; put the panel on the right.
    // Select the status at a point outside the opposite-side editor panel.
    const auto picture = renderer.game_picture();
    const auto display = ImGui::GetIO().DisplaySize;
    const ImVec2 at{(picture[0] + picture[2] * 0.15f) * display.x, (picture[1] + picture[3] * 0.2f) * display.y};
    ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    frame();
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMousePosEvent(at.x + 2, at.y + 1);
    frame();
    expect(player.hud == hud::Layout{}, "a HUD selection or sub-threshold motion leaves exact placement alone");
    ImGui::GetIO().AddMousePosEvent(at.x + 20, at.y + 16);
    frame();
    auto *drag_panel = ImGui::FindWindowByName("##hud_editor");
    const auto panel_at = drag_panel->Pos;
    // Continue across the floating panel. It must become transparent to
    // input and must not interpret the held pointer as a slider/reset click.
    ImGui::GetIO().AddMousePosEvent(
        drag_panel->Pos.x + drag_panel->Size.x * 0.8f, drag_panel->Pos.y + drag_panel->Size.y * 0.4f);
    frame();
    unsigned maximum_alpha = 0;
    for (const auto &vertex : drag_panel->DrawList->VtxBuffer)
        maximum_alpha = std::max(maximum_alpha, (vertex.col >> IM_COL32_A_SHIFT) & 255u);
    expect((drag_panel->Flags & ImGuiWindowFlags_NoInputs) == ImGuiWindowFlags_NoInputs && maximum_alpha > 0 &&
            maximum_alpha <= 64 && drag_panel->Pos.x == panel_at.x && player.hud.blocks[0].scale == 1 &&
            player.hud.blocks[1] == hud::Placement{},
        "HUD dragging through the panel fades it, disables its input and never changes unrelated settings");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    expect(player.hud.blocks[0].x > 0 && player.hud.blocks[0].y > 0,
        "mouse drag moves the status block in game-picture coordinates");
    expect((drag_panel->Flags & ImGuiWindowFlags_NoInputs) == 0,
        "releasing the HUD drag restores normal panel interaction");

    // The explicit movement mode owns all directional input until confirm.
    player.hud.blocks[0].scale = 0.5f;
    hud::move_to(player.hud, hud::Part::Status, 80, 70);
    frame();
    frame("Move Block");
    frame("Move Block");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
    frame("Move Block");
    frame();
    frame();
    auto *move_panel = ImGui::FindWindowByName("##hud_editor");
    expect((move_panel->Flags & ImGuiWindowFlags_NoInputs) == ImGuiWindowFlags_NoInputs,
        "holding the activation button cannot immediately confirm Move Block");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
    frame();
    unsigned move_alpha = 0;
    for (const auto &vertex : move_panel->DrawList->VtxBuffer)
        move_alpha = std::max(move_alpha, (vertex.col >> IM_COL32_A_SHIFT) & 255u);
    expect(move_alpha > 0 && move_alpha <= 64, "Move Block fades the entire options panel");
    const auto move_start = player.hud;
    const auto press_direction = [&](std::initializer_list<ImGuiKey> keys) {
        for (const auto key : keys) ImGui::GetIO().AddKeyEvent(key, true);
        frame();
        frame();
        for (const auto key : keys) ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    press_direction({ImGuiKey_RightArrow});
    const float right_offset = player.hud.blocks[0].x - move_start.blocks[0].x;
    expect(right_offset > 0 && player.hud.blocks[0].y == move_start.blocks[0].y,
        "arrow input moves the selected HUD block");
    player.hud = move_start;
    press_direction({ImGuiKey_D});
    expect(std::abs(player.hud.blocks[0].x - move_start.blocks[0].x - right_offset) < 0.0001f,
        "D duplicates the right arrow at the same speed");
    player.hud = move_start;
    press_direction({ImGuiKey_D, ImGuiKey_RightArrow});
    expect(std::abs(player.hud.blocks[0].x - move_start.blocks[0].x - right_offset) < 0.0001f,
        "duplicate directional sources never add their speeds");
    player.hud = move_start;
    press_direction({ImGuiKey_LeftArrow, ImGuiKey_D});
    expect(player.hud == move_start, "opposite directions cancel instead of drifting");
    for (const auto key : {ImGuiKey_LeftArrow, ImGuiKey_A}) {
        player.hud = move_start;
        press_direction({key});
        expect(player.hud.blocks[0].x < move_start.blocks[0].x, "left arrow and A move left");
    }
    for (const auto key : {ImGuiKey_UpArrow, ImGuiKey_W, ImGuiKey_DownArrow, ImGuiKey_S}) {
        player.hud = move_start;
        press_direction({key});
        const bool up = key == ImGuiKey_UpArrow || key == ImGuiKey_W;
        expect(up ? player.hud.blocks[0].y < move_start.blocks[0].y : player.hud.blocks[0].y > move_start.blocks[0].y,
            "WASD and vertical arrows move the selected block in the matching direction");
    }
    const auto before_pointer = player.hud;
    for (const auto source : {ImGuiMouseSource_Mouse, ImGuiMouseSource_TouchScreen}) {
        ImGui::GetIO().AddMouseSourceEvent(source);
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMousePosEvent(at.x + 100, at.y + 100);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
        expect(player.hud == before_pointer, "mouse and touch cannot drag or select blocks during Move Block");
    }
    ImGui::GetIO().AddMouseSourceEvent(ImGuiMouseSource_Mouse);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    frame();
    expect(ui::hud_editor_open() && (move_panel->Flags & ImGuiWindowFlags_NoInputs) == 0,
        "confirm returns from movement to the open HUD editor");
    expect(GImGui->NavWindow == move_panel && GImGui->NavId == move_panel->GetID("Move Block"),
        "confirm returns focus to Move Block in the options panel");
    expect(player.hud == before_pointer, "confirm keeps the exact in-memory placement");
    const auto persisted_hud = settings::from_entries(settings::to_entries(player)).hud;
    for (std::size_t i = 0; i < hud::kParts.size(); ++i)
        expect(persisted_hud.blocks[i].scale == player.hud.blocks[i].scale &&
                std::abs(persisted_hud.blocks[i].x - player.hud.blocks[i].x) <= 0.000051f &&
                std::abs(persisted_hud.blocks[i].y - player.hud.blocks[i].y) <= 0.000051f,
            "confirmed positions persist within half the four-decimal settings unit");
    activate("Move Block");
    press_direction({ImGuiKey_LeftArrow});
    frame(nullptr, true);
    frame();
    expect(
        ui::hud_editor_open() && player.hud == before_pointer && (move_panel->Flags & ImGuiWindowFlags_NoInputs) == 0,
        "Back cancels only the current move and leaves the HUD editor open");
    activate("Restore HUD Defaults");
    player.aspect = settings::Aspect::Fill;
    frame();
    activate("Block", ImGuiKey_LeftArrow);
    activate("Done");
    expect(!ui::hud_editor_open(), "Done returns from HUD editing");
    ui::open_hud_editor();
    frame();
    frame(nullptr, true);
    expect(!ui::hud_editor_open(), "Back closes HUD editing");
    player.hud = saved;
    player.aspect = saved_aspect;
    layer.set_interactive(false);
}

void hud_gamepad_contracts(gpu::VulkanRenderer &renderer) {
    namespace hud = gpu::hud;
    auto &player = settings::current();
    const auto saved = player;
    auto &layer = ui::Layer::get();
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    desc.name = "Public HUD positioning gamepad";
    const auto id = SDL_AttachVirtualJoystick(&desc);
    auto *pad = id ? SDL_OpenGamepad(id) : nullptr;
    expect(pad != nullptr, "HUD positioning opens a real SDL virtual gamepad");
    if (!pad) {
        if (id) SDL_DetachVirtualJoystick(id);
        return;
    }
    auto *joystick = SDL_GetGamepadJoystick(pad);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, &pad, 1);
    layer.set_interactive(true);
    ScriptedUiMouse mouse(renderer.window());
    bool focus_other = false;
    const auto frame = [&](const char *focused = nullptr, bool back = false) {
        SDL_UpdateJoysticks();
        renderer.pump_events();
        mouse.prepare_frame();
        layer.begin_frame();
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::SetNextWindowPos({1, 1});
        ImGui::SetNextWindowSize({80, 40});
        ImGui::Begin("##hud_other", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        ImGui::Button("Other");
        if (focus_other) {
            auto *window = ImGui::GetCurrentWindow();
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(window->GetID("Other"), window);
        }
        ImGui::End();
        if (focused) {
            if (auto *window = ImGui::FindWindowByName("##hud_editor")) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(focused), window);
                ImGui::SetNavCursorVisible(true);
            }
        }
        if (ui::hud_editor_open()) ui::hud_editor_frame(back);
        layer.end_frame();
        renderer.present_ui(true);
    };
    const auto button = [&](SDL_GamepadButton key, bool down) {
        expect(SDL_SetJoystickVirtualButton(joystick, key, down), "HUD virtual gamepad button state updates");
    };
    const auto axis = [&](SDL_GamepadAxis key, Sint16 value) {
        expect(SDL_SetJoystickVirtualAxis(joystick, key, value), "HUD virtual stick state updates");
    };
    const auto press = [&](SDL_GamepadButton key) {
        button(key, true);
        frame();
        frame();
        button(key, false);
        frame();
        frame();
    };
    for (const bool south : {false, true}) {
        player.confirm_south = south;
        player.hud = {};
        player.hud.blocks[0].scale = 0.5f;
        hud::move_to(player.hud, hud::Part::Status, 80, 70);
        ui::open_hud_editor();
        frame();
        frame();
        expect(layer.gamepad_armed(), "HUD controller input arms after all buttons are released");
        focus_other = true;
        frame();
        auto *panel = ImGui::FindWindowByName("##hud_editor");
        expect(GImGui->NavWindow != panel, "the HUD focus test starts outside the options panel");
        focus_other = false;
        button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
        frame();
        expect(GImGui->NavWindow == panel && GImGui->NavCursorVisible,
            "gamepad input immediately returns focus to the HUD options panel");
        button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
        frame();
        frame("Move Block");
        frame("Move Block");
        const auto confirm = south ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST;
        const auto cancel = south ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH;
        button(confirm, true);
        frame("Move Block");
        frame();
        expect((panel->Flags & ImGuiWindowFlags_NoInputs) == ImGuiWindowFlags_NoInputs,
            "the configured gamepad confirm button enters Move Block and a hold cannot finish it");
        button(confirm, false);
        frame();
        const auto start = player.hud;
        float right_distance = 0;
        for (const auto key : {SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_UP,
                 SDL_GAMEPAD_BUTTON_DPAD_DOWN}) {
            player.hud = start;
            button(key, true);
            frame();
            frame();
            button(key, false);
            frame();
            const auto &p = player.hud.blocks[0];
            if (key == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) {
                right_distance = p.x - start.blocks[0].x;
                expect(right_distance > 0, "D-pad right moves right");
            } else if (key == SDL_GAMEPAD_BUTTON_DPAD_LEFT)
                expect(p.x < start.blocks[0].x, "D-pad left moves left");
            else if (key == SDL_GAMEPAD_BUTTON_DPAD_UP)
                expect(p.y < start.blocks[0].y, "D-pad up moves up");
            else
                expect(p.y > start.blocks[0].y, "D-pad down moves down");
            expect(player.hud.blocks[1] == start.blocks[1] && player.hud.blocks[2] == start.blocks[2],
                "controller movement leaves unselected HUD blocks untouched");
        }
        player.hud = start;
        axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
        frame();
        frame();
        axis(SDL_GAMEPAD_AXIS_LEFTX, 0);
        frame();
        expect(std::abs(player.hud.blocks[0].x - start.blocks[0].x - right_distance) < 0.0001f,
            "full left-stick input matches D-pad movement speed");
        player.hud = start;
        axis(SDL_GAMEPAD_AXIS_LEFTX, 32767);
        button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true);
        frame();
        frame();
        axis(SDL_GAMEPAD_AXIS_LEFTX, 0);
        button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
        frame();
        expect(std::abs(player.hud.blocks[0].x - start.blocks[0].x - right_distance) < 0.0001f,
            "simultaneous stick and D-pad input cannot double movement speed");
        for (const auto value : {Sint16{-32767}, Sint16{32767}}) {
            player.hud = start;
            axis(SDL_GAMEPAD_AXIS_LEFTY, value);
            frame();
            frame();
            axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
            frame();
            expect(value < 0 ? player.hud.blocks[0].y < start.blocks[0].y : player.hud.blocks[0].y > start.blocks[0].y,
                "the left stick moves vertically in both directions");
        }
        const auto final = player.hud;
        press(confirm);
        expect(ui::hud_editor_open() && (panel->Flags & ImGuiWindowFlags_NoInputs) == 0 && GImGui->NavWindow == panel &&
                GImGui->NavId == panel->GetID("Move Block") && player.hud == final,
            "either configured gamepad confirm convention keeps the move and returns to options");
        frame("Move Block");
        frame("Move Block");
        press(confirm);
        press(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        press(cancel);
        expect(ui::hud_editor_open() && player.hud == final && (panel->Flags & ImGuiWindowFlags_NoInputs) == 0,
            "gamepad Back cancels a move without leaving the HUD editor");
        frame(nullptr, true);
    }
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    SDL_CloseGamepad(pad);
    SDL_DetachVirtualJoystick(id);
    renderer.pump_events();
    player = saved;
    layer.set_interactive(false);
}
void touch_editor_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &player = settings::current();
    const auto saved_layout = player.touch_action;
    const auto saved_opacity = player.touch_opacity;
    const auto saved_size = player.touch_size;
    const auto saved_haptics = player.touch_haptics;
    player.touch_action = input::touch::default_action_layout();
    player.touch_opacity = 0.5f;
    player.touch_size = 1;
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    const auto saved_touch_mode = player.touch_layout;
    player.touch_layout = settings::TouchLayout::Action;
    ui::open_touch_editor();
    ScriptedUiMouse mouse(renderer.window());
    auto frame = [&](const char *focused = nullptr) {
        mouse.prepare_frame();
        layer.begin_frame();
        if (focused) {
            if (auto *window = ImGui::FindWindowByName("##touch_editor")) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(focused), window);
                ImGui::SetNavCursorVisible(true);
            }
        }
        ui::touch_editor_frame(false);
        layer.end_frame();
        renderer.present_ui(true);
    };
    auto activate = [&](const char *label, ImGuiKey key = ImGuiKey_Space) {
        frame(label);
        frame(label);
        ImGui::GetIO().AddKeyEvent(key, true);
        frame(label);
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    frame();
    activate("Opacity", ImGuiKey_RightArrow);
    expect(std::abs(player.touch_opacity - 0.55f) < 0.001f, "touch editor opacity advances exactly five percent");
    activate("Size of all", ImGuiKey_RightArrow);
    expect(std::abs(player.touch_size - 1.05f) < 0.001f, "touch editor global size advances exactly five percent");
    const auto before_haptic = player.touch_haptics;
    activate("Haptic Feedback");
    expect(player.touch_haptics != before_haptic, "touch editor haptic option toggles");
    activate("Panel", ImGuiKey_RightArrow);
    activate("Panel", ImGuiKey_LeftArrow);
    const auto &controls = renderer.action_touch_controls();
    const auto at = controls.placed(input::touch::Element::Attack).centre;
    const auto before = player.touch_action.at(input::touch::Element::Attack);
    ImGui::GetIO().AddMousePosEvent(at.x, at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMousePosEvent(at.x + 2, at.y + 1);
    frame();
    expect(player.touch_action.at(input::touch::Element::Attack) == before,
        "a click or sub-threshold movement preserves exact Action placement");
    ImGui::GetIO().AddMousePosEvent(at.x - 20, at.y - 15);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    const auto moved = player.touch_action.at(input::touch::Element::Attack);
    expect(moved.x != before.x && moved.y != before.y,
        "mouse drag moves selected attack placement in safe-area coordinates");
    activate("Size", ImGuiKey_RightArrow);
    expect(player.touch_action.at(input::touch::Element::Attack).size > moved.size,
        "selected touch element size increases");
    activate("Presses", ImGuiKey_RightArrow);
    expect(player.touch_action.at(input::touch::Element::Attack).buttons != moved.buttons,
        "selected touch element rebinds to a different PSP chord");
    activate("Shown");
    expect(!player.touch_action.at(input::touch::Element::Attack).shown, "selected touch element can be hidden");
    activate("Reset this element");
    expect(player.touch_action.at(input::touch::Element::Attack) ==
            input::touch::default_action_layout().at(input::touch::Element::Attack),
        "element reset restores complete default placement and binding");
    activate("Choose another");
    const auto pause_at = controls.placed(input::touch::Element::Pause).centre;
    ImGui::GetIO().AddMousePosEvent(pause_at.x, pause_at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    const auto pause_before = player.touch_action.at(input::touch::Element::Pause).shown;
    activate("Shown");
    expect(pause_before && player.touch_action.at(input::touch::Element::Pause).shown == pause_before,
        "Pause element cannot be hidden because it opens the editor itself");
    activate("Choose another");
    activate("Reset the whole layout");
    expect(player.touch_action == input::touch::default_action_layout(), "whole layout reset restores every element");
    activate("Done");
    expect(!ui::touch_editor_open(), "Done closes touch editor");
    const auto saved_psp = player.touch_psp;
    const auto saved_dpad = player.touch_dpad;
    player.touch_layout = settings::TouchLayout::Psp;
    player.touch_psp = input::touch::default_psp_layout();
    player.touch_dpad = true;
    ui::open_touch_editor();
    frame();
    frame();
    activate("Floating Stick");
    expect(!player.touch_psp.floating_stick, "PSP editor switches to a fixed stick");
    activate("Floating Stick");
    expect(player.touch_psp.floating_stick, "PSP editor restores the floating stick");
    const auto psp_haptics = player.touch_haptics;
    activate("Haptic Feedback");
    expect(player.touch_haptics != psp_haptics, "haptic feedback is editable in the PSP layout too");
    activate("Add Combination");
    expect(player.touch_psp.at(input::touch::PspElement::Combo1).shown &&
            player.touch_psp.at(input::touch::PspElement::Combo1).buttons == 0x2200,
        "PSP editor adds a visible R plus Circle combination");
    activate("Size", ImGuiKey_RightArrow);
    activate("Presses", ImGuiKey_RightArrow);
    expect(player.touch_psp.at(input::touch::PspElement::Combo1).size > 0.055f &&
            player.touch_psp.at(input::touch::PspElement::Combo1).buttons != 0x2200,
        "new PSP combination can be resized and rebound in the shared editor");
    const auto before_picker = player.touch_psp.at(input::touch::PspElement::Combo1).buttons;
    activate("Choose Buttons…");
    activate("L##touch_button_256");
    activate("Done Choosing");
    expect(player.touch_psp.at(input::touch::PspElement::Combo1).buttons == (before_picker ^ 0x100),
        "PSP combination picker toggles an individual button without losing the others");
    const auto configured = player.touch_psp.at(input::touch::PspElement::Combo1);
    activate("Shown");
    auto hidden = configured;
    hidden.shown = false;
    expect(player.touch_psp.at(input::touch::PspElement::Combo1) == hidden,
        "hiding a PSP combination preserves its size, position and binding");
    activate("Choose another");
    activate("Add Combination");
    expect(player.touch_psp.at(input::touch::PspElement::Combo1) == hidden &&
            player.touch_psp.at(input::touch::PspElement::Combo2).shown,
        "adding another button never overwrites a hidden PSP combination");
    activate("Remove Combination");
    expect(player.touch_psp.at(input::touch::PspElement::Combo2) ==
            input::touch::default_psp_layout().at(input::touch::PspElement::Combo2),
        "only removal releases a PSP combination slot");
    const auto hidden_at =
        input::touch::psp_element_circle(renderer.touch_controls().layout(), input::touch::PspElement::Combo1).centre;
    ImGui::GetIO().AddMousePosEvent(hidden_at.x, hidden_at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMousePosEvent(hidden_at.x + 2, hidden_at.y + 1);
    frame();
    expect(player.touch_psp.at(input::touch::PspElement::Combo1) == hidden,
        "a click or sub-threshold movement preserves exact hidden PSP placement");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    activate("Shown");
    expect(player.touch_psp.at(input::touch::PspElement::Combo1) == configured,
        "a hidden combination can be selected and restored without losing its configuration");
    activate("Reset this element");
    expect(player.touch_psp.at(input::touch::PspElement::Combo1).shown &&
            player.touch_psp.at(input::touch::PspElement::Combo1).buttons == 0x2200,
        "resetting one combination restores its default chord without deleting it");
    activate("Remove Combination");
    expect(!player.touch_psp.at(input::touch::PspElement::Combo1).shown,
        "removing a PSP combination frees its on-screen slot");
    activate("Panel", ImGuiKey_RightArrow);
    activate("Panel", ImGuiKey_LeftArrow);
    const auto triangle_at =
        renderer.touch_controls().layout().controls[static_cast<std::size_t>(input::touch::Control::Triangle)].centre;
    const auto triangle_before = player.touch_psp.at(input::touch::PspElement::Triangle);
    ImGui::GetIO().AddMousePosEvent(triangle_at.x, triangle_at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMousePosEvent(triangle_at.x - 25, triangle_at.y - 20);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    const auto triangle_after = player.touch_psp.at(input::touch::PspElement::Triangle);
    expect(triangle_after.x != triangle_before.x && triangle_after.y != triangle_before.y,
        "PSP face button dragging saves its new position");
    activate("Shown");
    expect(
        !player.touch_psp.at(input::touch::PspElement::Triangle).shown, "PSP face button can be hidden independently");
    activate("Reset this element");
    expect(player.touch_psp.at(input::touch::PspElement::Triangle) == triangle_before,
        "PSP element reset restores its original placement and binding");
    activate("Choose another");
    const auto menu_at =
        renderer.touch_controls().layout().controls[static_cast<std::size_t>(input::touch::Control::Menu)].centre;
    ImGui::GetIO().AddMousePosEvent(menu_at.x, menu_at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    activate("Shown");
    expect(
        player.touch_psp.at(input::touch::PspElement::Menu).shown, "the PSP editor cannot hide the only menu button");
    activate("Choose another");
    activate("Panel", ImGuiKey_RightArrow);
    const auto dpad_at = renderer.touch_controls().layout().dpad.centre;
    ImGui::GetIO().AddMousePosEvent(dpad_at.x, dpad_at.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    activate("Shown");
    expect(!player.touch_dpad && !player.touch_psp.at(input::touch::PspElement::DPad).shown &&
            !renderer.touch_controls().layout().dpad_shown,
        "editor visibility hides the same D-pad state as the screen toggle");
    const auto hidden_dpad = settings::from_entries(settings::to_entries(player));
    expect(!hidden_dpad.touch_dpad && !hidden_dpad.touch_psp.at(input::touch::PspElement::DPad).shown,
        "the editor's D-pad visibility remains consistent after saving and loading");
    activate("Shown");
    expect(player.touch_dpad && player.touch_psp.at(input::touch::PspElement::DPad).shown &&
            renderer.touch_controls().layout().dpad_shown,
        "editor visibility restores both D-pad state fields together");
    activate("Choose another");
    activate("Reset the whole layout");
    expect(player.touch_psp == input::touch::default_psp_layout(), "PSP reset restores its own whole layout");
    activate("Done");
    expect(!ui::touch_editor_open(), "Done closes the PSP editor");
    const auto saved_adaptive = player.touch_adaptive;
    const auto saved_hub = player.touch_adaptive_hub;
    const auto saved_interface = player.touch_adaptive_interface;
    touch_context(game::control_context::Scene::Quest);
    player.touch_layout = settings::TouchLayout::Adaptive;
    player.touch_adaptive = input::touch::default_adaptive_layout();
    ui::open_touch_editor();
    frame();
    frame();
    const auto preview_layout = player.touch_adaptive;
    const auto live_profile = renderer.adaptive_touch_controls().weapon_profile();
    for (int weapon = 0; weapon < 12; ++weapon) {
        activate("##Weapon Preview", ImGuiKey_RightArrow);
        expect(player.touch_adaptive == preview_layout &&
                renderer.adaptive_touch_controls().weapon_profile() == live_profile,
            "weapon preview never changes equipped weapon or saved placements");
        if (weapon == 8) { // Nine steps from the empty fixture's Long Sword preview to Light Bowgun.
            constexpr auto scope = input::touch::AdaptiveElement::Scope;
            const auto at = renderer.adaptive_touch_controls().placed(scope).centre;
            expect(!player.touch_adaptive.at(scope).shown, "the separate scope starts hidden in the editor");
            ImGui::GetIO().AddMousePosEvent(at.x, at.y);
            frame();
            ImGui::GetIO().AddMouseButtonEvent(0, true);
            frame();
            ImGui::GetIO().AddMouseButtonEvent(0, false);
            frame();
            activate("Shown");
            expect(player.touch_adaptive.at(scope).shown, "the hidden scope remains selectable in a bowgun preview");
            activate("Reset this element");
            expect(player.touch_adaptive == preview_layout, "resetting the scope restores the one-stick default");
            activate("Choose another");
        }
    }
    const auto adaptive_attack =
        renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Attack).centre;
    ImGui::GetIO().AddMousePosEvent(adaptive_attack.x, adaptive_attack.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    auto *adaptive_panel = ImGui::FindWindowByName("##touch_editor");
    const float panel_x = adaptive_panel->Pos.x;
    const float saved_alpha = ImGui::GetStyle().Alpha;
    ImGui::GetIO().AddMousePosEvent(adaptive_attack.x, adaptive_attack.y);
    frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame();
    const auto editor_area = renderer.adaptive_touch_controls().area();
    ImGui::GetIO().AddMousePosEvent(editor_area.left + editor_area.width * .3f, adaptive_attack.y);
    frame();
    frame();
    renderer.capture_window(sandbox / "adaptive-editor-drag.bmp");
    frame();
    frame();
    expect(adaptive_panel->Pos.x == panel_x && (adaptive_panel->Flags & ImGuiWindowFlags_NoInputs) != 0,
        "dragging across the centre keeps the translucent editor panel fixed and non-interactive");
    expect(ImGui::GetStyle().Alpha == saved_alpha, "drag opacity does not leak into other UI windows");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame();
    frame();
    expect((adaptive_panel->Flags & ImGuiWindowFlags_NoInputs) == 0 &&
            player.touch_adaptive.at(input::touch::AdaptiveElement::Attack) !=
                preview_layout.at(input::touch::AdaptiveElement::Attack),
        "release restores the options panel and keeps the dragged placement");
    renderer.capture_window(sandbox / "adaptive-editor-selected.bmp");
    frame();
    frame();
    const auto adaptive_size = player.touch_adaptive.at(input::touch::AdaptiveElement::Attack).size;
    activate("Size", ImGuiKey_RightArrow);
    expect(player.touch_adaptive.at(input::touch::AdaptiveElement::Attack).size > adaptive_size &&
            player.touch_action == input::touch::default_action_layout(),
        "Adaptive editor modifies only its own placements");
    activate("Choose another");
    activate("Reset the whole layout");
    expect(player.touch_adaptive == input::touch::default_adaptive_layout(),
        "Adaptive reset restores its own factory layout");
    activate("Layout", ImGuiKey_RightArrow);
    const bool hub_floating = player.touch_adaptive_hub.floating_stick;
    activate("Floating Stick");
    expect(player.touch_adaptive_hub.floating_stick != hub_floating && player.touch_adaptive.floating_stick,
        "Village editor changes its own movement setting without changing Quest");
    activate("Layout", ImGuiKey_RightArrow);
    activate("Reset the whole layout");
    expect(player.touch_adaptive_interface ==
                input::touch::default_adaptive_layout(input::touch::AdaptiveMode::Interface) &&
            player.touch_adaptive_hub.floating_stick != hub_floating,
        "interface reset leaves edited village layout alone");
    activate("Done");
    player.touch_adaptive = saved_adaptive;
    player.touch_adaptive_hub = saved_hub;
    player.touch_adaptive_interface = saved_interface;
    touch_context(game::control_context::Scene::Unknown);
    player.touch_psp = saved_psp;
    player.touch_dpad = saved_dpad;
    player.touch_layout = saved_touch_mode;
    player.touch_action = saved_layout;
    player.touch_opacity = saved_opacity;
    player.touch_size = saved_size;
    player.touch_haptics = saved_haptics;
    settings::save();
    layer.set_interactive(false);
}

void touch_event_contracts(gpu::VulkanRenderer &renderer) {
    auto &player = settings::current();
    const auto saved = player;
    player.touch_controls = true;
    player.touch_layout = settings::TouchLayout::Psp;
    player.touch_psp = input::touch::default_psp_layout();
    player.touch_dpad = true;
    renderer.set_game_input(true);
    // Drain editor/window events before deriving the first synthetic finger's coordinates.
    renderer.pump_events();
    renderer.present_ui(true);
    renderer.pump_events();
    int width{}, height{};
    expect(SDL_GetWindowSize(renderer.window(), &width, &height), "touch fixture reads real SDL window dimensions");
    auto finger = [&](SDL_EventType type, std::uint64_t id, input::touch::Point at, bool pump = true,
                      std::uint64_t timestamp = 0) {
        SDL_Event event{};
        event.type = type;
        event.tfinger.windowID = SDL_GetWindowID(renderer.window());
        event.tfinger.touchID = 1;
        event.tfinger.fingerID = id;
        event.tfinger.timestamp = timestamp ? timestamp : SDL_GetTicksNS();
        event.tfinger.x = at.x / static_cast<float>(width);
        event.tfinger.y = at.y / static_cast<float>(height);
        event.tfinger.pressure = 1;
        expect(SDL_PushEvent(&event), "synthetic normalized SDL finger event queues");
        if (pump) renderer.pump_events();
    };
    auto lifecycle = [&](SDL_EventType type, bool foreign = false) {
        SDL_Event event{};
        event.type = type;
        if (type == SDL_EVENT_WINDOW_FOCUS_LOST || type == SDL_EVENT_WINDOW_FOCUS_GAINED)
            event.window.windowID = SDL_GetWindowID(renderer.window()) + (foreign ? 1 : 0);
        expect(SDL_PushEvent(&event), "SDL touch lifecycle event queues");
    };
    auto draw_overlay = [&] {
        auto &layer = ui::Layer::get();
        layer.begin_frame();
        if (player.touch_layout == settings::TouchLayout::Psp)
            ui::draw_touch_controls(renderer.touch_controls(), 0.6f);
        else if (player.touch_layout == settings::TouchLayout::Adaptive)
            ui::draw_adaptive_controls(renderer.adaptive_touch_controls(), .6f, SDL_GetTicks());
        else
            ui::draw_action_controls(renderer.action_touch_controls(), 0.6f, SDL_GetTicks());
        layer.end_frame();
        expect(ImGui::GetDrawData() && ImGui::GetDrawData()->TotalVtxCount > 0,
            "held touch controls generate real ImGui overlay geometry");
        renderer.present_ui(true);
    };
    const auto psp = renderer.touch_controls().layout();
    const auto cross = psp.controls[static_cast<std::size_t>(input::touch::Control::Cross)].centre;
    // On Xvfb, hiding the opacity reference window leaves the main window without focus.
    // Drive both sides of the transition through SDL without raising the desktop window.
    lifecycle(SDL_EVENT_WINDOW_FOCUS_LOST);
    finger(SDL_EVENT_FINGER_DOWN, 1, cross);
    expect(!renderer.touch_controls().held(input::touch::Control::Cross), "unfocused SDL touch cannot press PSP Cross");
    finger(SDL_EVENT_FINGER_UP, 1, cross);
    lifecycle(SDL_EVENT_WINDOW_FOCUS_GAINED);
    finger(SDL_EVENT_FINGER_DOWN, 1, cross);
    expect(renderer.touch_controls_visible() && renderer.touch_controls().held(input::touch::Control::Cross),
        "SDL touch-down shows overlay and holds actual PSP cross control");
    draw_overlay();
    finger(SDL_EVENT_FINGER_CANCELED, 1, cross);
    expect(!renderer.touch_controls().held(input::touch::Control::Cross), "finger cancellation releases PSP control");
    const input::touch::Point camera{width * 0.60f, height * 0.5f};
    finger(SDL_EVENT_FINGER_DOWN, 2, camera);
    finger(SDL_EVENT_FINGER_MOTION, 2, {camera.x + width * 0.04f, camera.y + height * 0.02f});
    const auto motion = renderer.take_touch_motion();
    expect(motion.x > 0 && motion.y > 0, "SDL finger motion accumulates normalized camera drag");
    expect(renderer.take_touch_motion().x == 0, "touch drag is consumed once");
    finger(SDL_EVENT_FINGER_UP, 2, camera);
    const auto menu = psp.controls[static_cast<std::size_t>(input::touch::Control::Menu)].centre;
    finger(SDL_EVENT_FINGER_DOWN, 3, menu);
    finger(SDL_EVENT_FINGER_UP, 3, menu);
    expect(renderer.take_touch_menu() && !renderer.take_touch_menu(), "touch menu tap is delivered exactly once");
    player.lock_on = true;
    player.controls = input::layout(input::Preset::Default);
    (void)renderer.take_lock_on_press();
    const auto r3 = psp.controls[static_cast<std::size_t>(input::touch::Control::R3)].centre;
    finger(SDL_EVENT_FINGER_DOWN, 20, r3);
    expect(!renderer.take_lock_on_press(), "on-screen R3 does not lock on before release");
    finger(SDL_EVENT_FINGER_UP, 20, r3);
    expect(renderer.take_lock_on_press() && !renderer.take_lock_on_press(),
        "on-screen R3 delivers the default lock-on tap exactly once");
    finger(SDL_EVENT_FINGER_DOWN, 20, r3);
    finger(SDL_EVENT_FINGER_CANCELED, 20, r3);
    expect(!renderer.take_lock_on_press(), "a canceled R3 finger never locks on");
    finger(SDL_EVENT_FINGER_DOWN, 20, r3);
    finger(SDL_EVENT_FINGER_MOTION, 20, {r3.x + 200, r3.y});
    finger(SDL_EVENT_FINGER_UP, 20, {r3.x + 200, r3.y});
    expect(!renderer.take_lock_on_press(), "dragging away cancels the R3 tap");
    player.controls.pad = {};
    player.controls.pad[static_cast<int>(input::Action::Triangle)][0].inputs[0] =
        input::pad(input::PadInput::RightStick);
    finger(SDL_EVENT_FINGER_DOWN, 21, r3);
    expect((renderer.pad().buttons & 0x1000) != 0, "on-screen R3 follows a custom gamepad R3 assignment");
    finger(SDL_EVENT_FINGER_UP, 21, r3);
    expect((renderer.pad().buttons & 0x1000) == 0, "virtual R3 releases its custom PSP assignment");
    const auto dpad = psp.dpad;
    const input::touch::Point up{dpad.centre.x, dpad.centre.y - dpad.radius * 0.7f};
    const auto toggle = psp.controls[static_cast<std::size_t>(input::touch::Control::DpadToggle)].centre;
    finger(SDL_EVENT_FINGER_DOWN, 22, up);
    expect((renderer.pad().buttons & 0x10) != 0, "the SDL D-pad direction is held before toggling");
    finger(SDL_EVENT_FINGER_DOWN, 23, toggle);
    expect(!player.touch_dpad && !renderer.touch_controls().layout().dpad_shown && (renderer.pad().buttons & 0x10) == 0,
        "the screen toggle persists D-pad visibility and releases the old direction");
    finger(SDL_EVENT_FINGER_UP, 23, toggle);
    finger(SDL_EVENT_FINGER_DOWN, 23, toggle);
    expect(player.touch_dpad && renderer.touch_controls().layout().dpad_shown && (renderer.pad().buttons & 0x10) == 0,
        "showing the D-pad again does not resurrect the old held direction");
    finger(SDL_EVENT_FINGER_UP, 22, up);
    finger(SDL_EVENT_FINGER_UP, 23, toggle);
    player.touch_psp.at(input::touch::PspElement::DPad).shown = false;
    finger(SDL_EVENT_FINGER_DOWN, 24, toggle);
    expect(player.touch_dpad && player.touch_psp.at(input::touch::PspElement::DPad).shown &&
            renderer.touch_controls().layout().dpad_shown,
        "one screen tap can show a D-pad that was hidden in the editor");
    finger(SDL_EVENT_FINGER_UP, 24, toggle);
    const auto combo = input::touch::add_psp_combo(player.touch_psp);
    expect(combo.has_value(), "SDL fixture adds a PSP combination");
    player.touch_psp.at(*combo) = {input::touch::Anchor::Centre, 0, 0.7f, 0.06f, 0x2200, true};
    const auto combo_at = input::touch::psp_element_circle(renderer.touch_controls().layout(), *combo).centre;
    finger(SDL_EVENT_FINGER_DOWN, 25, combo_at);
    expect((renderer.pad().buttons & 0x2200) == 0x2200, "SDL touch forwards R plus Circle together to the game");
    draw_overlay();
    renderer.set_game_input(false);
    renderer.pump_events();
    expect(renderer.pad().buttons == 0 && !renderer.touch_controls().any_finger(),
        "opening a menu clears held PSP combinations and virtual R3");
    renderer.set_game_input(true);
    player.touch_layout = settings::TouchLayout::Action;
    const auto attack = renderer.action_touch_controls().placed(input::touch::Element::Attack).centre;
    finger(SDL_EVENT_FINGER_DOWN, 4, attack);
    expect(renderer.action_touch_controls().held(input::touch::Element::Attack),
        "action layout processes real SDL attack finger");
    draw_overlay();
    finger(SDL_EVENT_FINGER_UP, 4, attack);
    expect(!renderer.action_touch_controls().held(input::touch::Element::Attack), "action attack releases on up");
    const bool psp_visibility = player.touch_dpad;
    const auto action_toggle = renderer.action_touch_controls().placed(input::touch::Element::DpadToggle).centre;
    finger(SDL_EVENT_FINGER_DOWN, 50, action_toggle);
    finger(SDL_EVENT_FINGER_UP, 50, action_toggle);
    expect(player.touch_action.at(input::touch::Element::DPad).shown && player.touch_dpad == psp_visibility,
        "Action screen toggle updates only its own saved visibility");
    auto action_dpad = renderer.action_touch_controls().placed(input::touch::Element::DPad);
    const input::touch::Point right{action_dpad.centre.x + action_dpad.radius * 0.7f, action_dpad.centre.y};
    finger(SDL_EVENT_FINGER_DOWN, 51, right);
    expect((renderer.pad().buttons & 0xf0) == 0x20, "Action D-pad reaches the real PSP pad state");
    draw_overlay();
    finger(SDL_EVENT_FINGER_DOWN, 50, action_toggle);
    finger(SDL_EVENT_FINGER_UP, 50, action_toggle);
    expect(!player.touch_action.at(input::touch::Element::DPad).shown && (renderer.pad().buttons & 0xf0) == 0,
        "hiding Action D-pad releases directions immediately");
    finger(SDL_EVENT_FINGER_UP, 51, right);
    player.controls = input::layout(input::Preset::Default);
    const auto action_r3 = renderer.action_touch_controls().placed(input::touch::Element::R3).centre;
    finger(SDL_EVENT_FINGER_DOWN, 30, action_r3);
    expect(renderer.action_touch_controls().held(input::touch::Element::R3) && !renderer.take_lock_on_press(),
        "the Action crosshair is the same virtual R3 input and waits for release");
    draw_overlay();
    finger(SDL_EVENT_FINGER_UP, 30, action_r3);
    expect(
        renderer.take_lock_on_press() && !renderer.take_lock_on_press(), "Action R3 locks on exactly once on release");
    finger(SDL_EVENT_FINGER_DOWN, 30, action_r3);
    finger(SDL_EVENT_FINGER_CANCELED, 30, action_r3);
    expect(!renderer.take_lock_on_press(), "a canceled Action R3 finger never locks on");
    finger(SDL_EVENT_FINGER_DOWN, 30, action_r3);
    finger(SDL_EVENT_FINGER_MOTION, 30, {action_r3.x - 200, action_r3.y});
    finger(SDL_EVENT_FINGER_UP, 30, {action_r3.x - 200, action_r3.y});
    expect(!renderer.take_lock_on_press(), "dragging away cancels the Action crosshair tap");
    player.controls.pad = {};
    player.controls.pad[static_cast<int>(input::Action::Triangle)][0].inputs[0] =
        input::pad(input::PadInput::RightStick);
    finger(SDL_EVENT_FINGER_DOWN, 31, action_r3);
    expect((renderer.pad().buttons & 0x1000) != 0, "Action R3 follows the player's custom R3 binding");
    finger(SDL_EVENT_FINGER_UP, 31, action_r3);
    expect((renderer.pad().buttons & 0x1000) == 0, "Action R3 releases its custom PSP assignment");
    for (const auto layout : {settings::TouchLayout::Psp, settings::TouchLayout::Action}) {
        player.touch_layout = layout;
        const auto point = layout == settings::TouchLayout::Psp
            ? renderer.touch_controls().layout().controls[static_cast<std::size_t>(input::touch::Control::R3)].centre
            : renderer.action_touch_controls().placed(input::touch::Element::R3).centre;
        for (const auto direction :
            {input::Action::StickUp, input::Action::StickLeft, input::Action::StickDown, input::Action::StickRight}) {
            player.controls.pad = {};
            player.controls.pad[static_cast<int>(direction)][0].inputs[0] = input::pad(input::PadInput::RightStick);
            finger(SDL_EVENT_FINGER_DOWN, 40, point);
            const auto pad = renderer.pad();
            const bool positive = direction == input::Action::StickDown || direction == input::Action::StickRight;
            const auto value = direction == input::Action::StickLeft || direction == input::Action::StickRight
                ? pad.analog_x
                : pad.analog_y;
            expect(positive ? value > 128 : value < 128, "virtual R3 honors every mapped movement direction");
            finger(SDL_EVENT_FINGER_UP, 40, point);
            expect(renderer.pad().analog_x == 128 && renderer.pad().analog_y == 128,
                "releasing virtual R3 recenters mapped movement");
        }
        for (const auto mode : {settings::RightStick::Camera, settings::RightStick::DPad, settings::RightStick::Off})
            for (const auto direction : {input::Action::CameraUp, input::Action::CameraLeft, input::Action::CameraDown,
                     input::Action::CameraRight}) {
                player.right_stick = mode;
                player.controls.pad = {};
                player.controls.pad[static_cast<int>(direction)][0].inputs[0] = input::pad(input::PadInput::RightStick);
                finger(SDL_EVENT_FINGER_DOWN, 41, point);
                const auto pad = renderer.pad();
                const bool positive = direction == input::Action::CameraDown || direction == input::Action::CameraRight;
                const auto value = direction == input::Action::CameraLeft || direction == input::Action::CameraRight
                    ? pad.right_x
                    : pad.right_y;
                const unsigned bit = direction == input::Action::CameraUp ? 0x10u
                    : direction == input::Action::CameraRight             ? 0x20u
                    : direction == input::Action::CameraDown              ? 0x40u
                                                                          : 0x80u;
                if (mode == settings::RightStick::Camera)
                    expect((positive ? value > 128 : value < 128) && (pad.buttons & 0xF0u) == 0,
                        "virtual R3 camera assignment follows analog camera mode");
                else
                    expect(pad.right_x == 128 && pad.right_y == 128 &&
                            (pad.buttons & 0xF0u) == (mode == settings::RightStick::DPad ? bit : 0u),
                        "virtual R3 camera assignment follows D-pad or disabled camera mode");
                finger(SDL_EVENT_FINGER_CANCELED, 41, point);
                expect(renderer.pad().right_x == 128 && renderer.pad().right_y == 128 &&
                        (renderer.pad().buttons & 0xF0u) == 0,
                    "canceling virtual R3 releases mapped camera directions");
            }
    }
    player.touch_layout = settings::TouchLayout::Action;
    player.controls = input::layout(input::Preset::Default);
    player.right_stick = saved.right_stick;
    player.touch_action.at(input::touch::Element::R3).shown = false;
    finger(SDL_EVENT_FINGER_DOWN, 32, action_r3);
    expect(!renderer.action_touch_controls().held(input::touch::Element::R3) && renderer.pad().buttons == 0,
        "a hidden Action crosshair does not capture a touch or press its R3 assignment");
    finger(SDL_EVENT_FINGER_UP, 32, action_r3);
    player.touch_action.at(input::touch::Element::R3).shown = true;
    finger(SDL_EVENT_FINGER_DOWN, 5, attack);
    renderer.set_game_input(false);
    expect(!renderer.touch_controls_visible() && !renderer.action_touch_controls().held(input::touch::Element::Attack),
        "losing game input hides overlay and releases action fingers");
    renderer.set_game_input(true);
    finger(SDL_EVENT_FINGER_DOWN, 6, attack);
    SDL_Event keyboard{};
    keyboard.type = SDL_EVENT_KEY_DOWN;
    keyboard.key.windowID = SDL_GetWindowID(renderer.window());
    keyboard.key.key = SDLK_K;
    keyboard.key.scancode = SDL_SCANCODE_K;
    keyboard.key.down = true;
    expect(SDL_PushEvent(&keyboard), "keyboard takeover event queues");
    renderer.pump_events();
    expect(!renderer.touch_controls_visible() && !renderer.action_touch_controls().held(input::touch::Element::Attack),
        "keyboard takeover releases touch controls");
    keyboard.type = SDL_EVENT_KEY_UP;
    keyboard.key.down = false;
    SDL_PushEvent(&keyboard);
    renderer.pump_events();
    touch_context(game::control_context::Scene::Quest);
    player.touch_layout = settings::TouchLayout::Adaptive;
    player.touch_adaptive = input::touch::default_adaptive_layout();
    game::BufferRam equipment(0x08800000u, 0x03800000u);
    equipment.store16(game::kCharacter, 0xFF34);
    equipment.store8(game::kCharacter + game::kCharacterWeapon, 1);
    equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, 12);
    equipment.store16(game::kCharacter + game::kCharacterWeapon + 2, 7);
    game::weapon::refresh(equipment);
    const auto adaptive_at = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Attack).centre;
    expect(renderer.adaptive_touch_controls().attack_profile() == input::touch::AttackProfile::LongSword,
        "Adaptive selects Long Sword gestures from real equipment state");
    draw_overlay();
    for (const input::touch::Point delta : {input::touch::Point{0, -80}, {0, 80}, {-80, 0}, {80, 0}}) {
        // This is a quick swipe, regardless of a slow event pump on the host.
        // Queue its timestamped events together; separate pumps can accidentally
        // turn the test into a >110 ms hold and correctly select the primary hit.
        const auto swipe_start = SDL_GetTicksNS() - SDL_MS_TO_NS(2);
        finger(SDL_EVENT_FINGER_DOWN, 80, adaptive_at, false, swipe_start);
        finger(SDL_EVENT_FINGER_MOTION, 80, {adaptive_at.x + delta.x, adaptive_at.y + delta.y}, true,
            swipe_start + SDL_MS_TO_NS(1));
        const auto buttons = delta.y < 0 ? 0x2000u : 0x3000u;
        expect((renderer.pad().buttons & 0x3000u) == buttons && (renderer.pad().buttons & 0xF0u) == 0,
            "Adaptive SDL gesture forwards its chosen attack without D-pad camera commands");
        if (delta.x != 0)
            expect(delta.x < 0 ? renderer.pad().analog_x < 0x80 : renderer.pad().analog_x > 0x80,
                "lateral Adaptive gesture reaches the game's analog pad");
        draw_overlay();
        finger(SDL_EVENT_FINGER_CANCELED, 80, adaptive_at);
        expect((renderer.pad().buttons & 0x3000u) == 0, "SDL cancellation never creates an Adaptive release tap");
    }
    // Publish a synthetic local quest actor through the actual weapon reader.
    equipment.store32(0x0A05E600u, 0x336F574Du);
    equipment.store32(0x0A05E608u, 0x0A05E600u);
    const char quest_name[] = "game_task.ovl";
    for (unsigned i = 0; i < sizeof(quest_name); ++i) equipment.store8(0x0A05E620u + i, quest_name[i]);
    equipment.store32(0x088B6B68u, 0x8C420008u);
    equipment.store32(0x088E49C8u, 0x30420008u);
    equipment.store32(0x09FBE794u, 0x09000000u);
    equipment.store32(0x09000008u, 0x09100000u);
    equipment.store32(0x09100000u, 0x09200000u);
    equipment.store32(0x092000A8u, 0x088A58DCu);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.adaptive_touch_controls().weapon_posture() == input::touch::WeaponPosture::Sheathed,
        "renderer receives the local actor's sheathed state");
    // Lose the character record while the quest actor still carries the sword.
    equipment.store16(game::kCharacter, 0u);
    equipment.store32(0x09FF53B0u, 0x09500000u);
    equipment.store32(0x088A6DD0u, 0xAE020488u);
    equipment.store32(0x088A6DE0u, 0xA2020062u);
    equipment.store8(0x09100062u, 7u);
    equipment.store8(0x09100489u, 12u);
    equipment.store16(0x0910048Au, 7u);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.adaptive_touch_controls().weapon_profile() == input::touch::AttackProfile::LongSword &&
            renderer.adaptive_touch_controls().weapon_posture() == input::touch::WeaponPosture::Sheathed,
        "the quest actor keeps contextual icons instead of ordinary Triangle and R");
    draw_overlay();
    finger(SDL_EVENT_FINGER_DOWN, 80, adaptive_at);
    expect((renderer.pad().buttons & 0x1000u) != 0, "sheathed SDL press draws without gesture delay");
    equipment.store32(0x0910027Cu, 8u);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.pad().buttons == 0 &&
            renderer.adaptive_touch_controls().attack_profile() == input::touch::AttackProfile::LongSword,
        "actual posture publication releases draw contact and restores gesture profile");
    draw_overlay();
    finger(SDL_EVENT_FINGER_UP, 80, adaptive_at);
    equipment.store16(game::kCharacter, 0xFF34);
    // Later equipment tests deliberately remove both sources of identity.
    equipment.store32(0x09100488u, 0u);
    equipment.store8(0x09100062u, 0u);
    equipment.store32(0x09FF53B0u, 0u);
    equipment.store32(0x0A05E600u, 0u);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.adaptive_touch_controls().weapon_posture() == input::touch::WeaponPosture::Unknown,
        "renderer does not retain posture after the quest task unloads");
    finger(SDL_EVENT_FINGER_DOWN, 80, adaptive_at);
    equipment.store16(game::kCharacter + game::kCharacterWeapon + 2, 8);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(
        !renderer.adaptive_touch_controls().held(input::touch::AdaptiveElement::Attack) && renderer.pad().buttons == 0,
        "changing weapon ID within a class releases captured Adaptive input");
    for (const auto &[kind, profile] : {std::pair{5, input::touch::AttackProfile::GreatSword},
             std::pair{6, input::touch::AttackProfile::SwordAndShield},
             std::pair{7, input::touch::AttackProfile::Hammer},
             std::pair{16, input::touch::AttackProfile::DualBlades}}) {
        equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, kind);
        game::weapon::refresh(equipment);
        finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at);
        expect(renderer.adaptive_touch_controls().attack_profile() == profile && renderer.pad().buttons == 0,
            "SDL uses the real equipment class without pre-firing a new weapon attack");
        finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x + 100, adaptive_at.y});
        expect(renderer.pad().buttons == (kind == 6 ? 0x0001 : 0x2000),
            "weapon right flick reaches native Select spin for SnS and Circle for the other profiles through SDL");
        finger(SDL_EVENT_FINGER_CANCELED, 180, adaptive_at);
        if (kind == 5) {
            finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x - 100, adaptive_at.y});
            expect(renderer.pad().buttons == 1, "GS left flick reaches native kick through SDL");
            finger(SDL_EVENT_FINGER_CANCELED, 180, adaptive_at);
            finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x, adaptive_at.y - 100});
            expect(renderer.pad().buttons == 0x1000, "GS upward flick starts native charge through SDL");
            finger(SDL_EVENT_FINGER_UP, 180, adaptive_at);
            expect(renderer.pad().buttons == 0, "SDL GS charge release has no trailing pulse");
            const auto guard = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Special).centre;
            finger(SDL_EVENT_FINGER_DOWN, 185, guard);
            finger(SDL_EVENT_FINGER_MOTION, 185, {guard.x - 100, guard.y - 100});
            expect(renderer.pad().buttons == 0x200, "SDL GS guard survives finger drift");
            finger(SDL_EVENT_FINGER_UP, 185, guard);
            expect(renderer.pad().buttons == 0, "SDL GS guard releases immediately");
        }
        if (kind == 16) {
            const auto movement = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Stick);
            finger(SDL_EVENT_FINGER_DOWN, 181, movement.centre);
            finger(SDL_EVENT_FINGER_MOTION, 181, {movement.centre.x, movement.centre.y - movement.radius});
            for (float dx : {-100.f, 100.f}) {
                const auto swipe = SDL_GetTicksNS();
                finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at, false, swipe - SDL_MS_TO_NS(5));
                finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x + dx, adaptive_at.y}, true, swipe);
                const auto pad = renderer.pad();
                expect(pad.buttons == 0x2000 && pad.analog_x == 128 && pad.analog_y == 128 &&
                        pad.dual_blades_left == (dx < 0),
                    "both Dual Blades swipes select a side without steering the hunter");
                finger(SDL_EVENT_FINGER_CANCELED, 180, adaptive_at);
                expect(!renderer.pad().dual_blades_left && !renderer.pad().buttons && renderer.pad().analog_y < 128,
                    "canceling a Dual Blades swipe restores the held movement stick");
            }
            finger(SDL_EVENT_FINGER_CANCELED, 181, movement.centre);
        }
        if (kind == 7 || kind == 16) {
            finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x, adaptive_at.y + 100});
            expect(
                renderer.pad().buttons == 0, "unused Hammer/DB downward gesture does not reach the game as an attack");
            finger(SDL_EVENT_FINGER_UP, 180, adaptive_at);
            expect(renderer.pad().buttons == 0, "blocked downward gesture has no release attack through SDL");
            const auto secondary =
                renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Special).centre;
            finger(SDL_EVENT_FINGER_DOWN, 185, secondary);
            finger(SDL_EVENT_FINGER_MOTION, 185, {secondary.x - 100, secondary.y - 100});
            expect(renderer.pad().buttons == 0x200, "SDL charge/mode button keeps native R while its finger drifts");
            finger(SDL_EVENT_FINGER_UP, 185, secondary);
            expect(renderer.pad().buttons == (kind == 7 ? 0 : 0x200),
                "SDL Hammer release is immediate and a Dual Blades mode tap remains sampleable");
            SDL_Delay(90);
            renderer.pump_events();
            expect(renderer.pad().buttons == 0, "secondary input cannot remain held after its release interval");
        }
        if (kind == 6) {
            const auto movement = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Stick);
            finger(SDL_EVENT_FINGER_DOWN, 181, movement.centre);
            finger(SDL_EVENT_FINGER_MOTION, 181, {movement.centre.x, movement.centre.y - movement.radius});
            expect(renderer.pad().analog_y < 128, "SDL movement is active before a horizontal sword attack");
            finger(SDL_EVENT_FINGER_DOWN, 180, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 180, {adaptive_at.x, adaptive_at.y + 100});
            expect(renderer.pad().buttons == 0x2000 && renderer.pad().analog_x == 128 && renderer.pad().analog_y == 128,
                "SnS down flick reaches the game as Circle with neutral touch movement through SDL");
            finger(SDL_EVENT_FINGER_CANCELED, 180, adaptive_at);
            expect(renderer.pad().buttons == 0 && renderer.pad().analog_y < 128,
                "canceling the SDL sword gesture restores the held movement contact");
            finger(SDL_EVENT_FINGER_CANCELED, 181, movement.centre);
            equipment.store32(0x0A05E600u, 0x336F574Du);
            game::weapon::refresh(equipment);
            renderer.pump_events();
            const auto item = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::ItemBar).centre;
            expect(renderer.adaptive_touch_controls().weapon_posture() == input::touch::WeaponPosture::Drawn &&
                    renderer.adaptive_touch_controls().visible(input::touch::AdaptiveElement::Interact),
                "the real SnS posture reader exposes a separate sheath action");
            const auto shield = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Special);
            finger(SDL_EVENT_FINGER_DOWN, 184, shield.centre);
            finger(SDL_EVENT_FINGER_MOTION, 184, {shield.centre.x, shield.centre.y - shield.radius * 1.5f});
            expect(renderer.pad().buttons == 0x0200,
                "upward shield swipe retains guard and does not inject X through SDL");
            finger(SDL_EVENT_FINGER_CANCELED, 184, shield.centre);
            finger(SDL_EVENT_FINGER_DOWN, 182, item);
            finger(SDL_EVENT_FINGER_UP, 182, item);
            for (unsigned i = 0; i < 3; ++i) {
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x8200, "SDL SnS item tap supplies native R plus Square to the game");
            }
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0, "SDL item use releases its injected guard");
            const auto sheathe =
                renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Interact).centre;
            finger(SDL_EVENT_FINGER_DOWN, 183, sheathe);
            expect(renderer.pad().buttons == 0x8000, "SDL separate sheath action sends plain Square");
            finger(SDL_EVENT_FINGER_UP, 183, sheathe);
            equipment.store32(0x0A05E600u, 0u);
            game::weapon::refresh(equipment);
            renderer.pump_events();
        }
        draw_overlay();
    }
    equipment.store32(0x0A05E600u, 0x336F574Du);
    for (const auto kind : {5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17}) {
        equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, kind);
        game::weapon::refresh(equipment);
        renderer.pump_events();
        expect(renderer.adaptive_touch_controls().weapon_posture() == input::touch::WeaponPosture::Drawn &&
                renderer.adaptive_touch_controls().visible(input::touch::AdaptiveElement::Interact),
            "every implemented weapon exposes a separate sheath through the real posture reader");
        const auto sheath = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Interact).centre;
        finger(SDL_EVENT_FINGER_DOWN, 186, sheath);
        expect(renderer.pad().buttons == 0x8000,
            "dedicated sheath reaches the game as plain Square for all twelve weapons");
        finger(SDL_EVENT_FINGER_UP, 186, sheath);
        expect(renderer.pad().buttons == 0, "dedicated sheath releases through SDL without a queued item action");
    }
    // Send the pair together, as for the swipes above. A slow host must not turn
    // a synthetic tap into a 110 ms hold that releases without a shot.
    const auto tap_attack = [&](std::uint64_t id) {
        const auto up = SDL_GetTicksNS();
        finger(SDL_EVENT_FINGER_DOWN, id, adaptive_at, false, up - SDL_MS_TO_NS(5));
        finger(SDL_EVENT_FINGER_UP, id, adaptive_at, true, up);
    };
    const auto tap_weapon_button = [&](input::touch::AdaptiveElement button,
                                       std::initializer_list<std::uint16_t> samples) {
        const auto &controls = renderer.adaptive_touch_controls();
        expect(controls.visible(button), "dedicated weapon button is available");
        const auto centre = controls.placed(button).centre;
        finger(SDL_EVENT_FINGER_DOWN, 197, centre);
        finger(SDL_EVENT_FINGER_UP, 197, centre);
        for (const auto buttons : samples) {
            renderer.sample_pad();
            expect(renderer.pad().buttons == buttons, "weapon tap produces the expected native samples and release");
        }
    };
    for (const auto &[kind, profile] : {std::pair{17, input::touch::AttackProfile::HuntingHorn},
             {8, input::touch::AttackProfile::Lance}, {14, input::touch::AttackProfile::Gunlance},
             {13, input::touch::AttackProfile::SwitchAxe}, {11, input::touch::AttackProfile::LightBowgun},
             {9, input::touch::AttackProfile::HeavyBowgun}, {15, input::touch::AttackProfile::Bow}}) {
        equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, kind);
        game::weapon::refresh(equipment);
        renderer.pump_events();
        expect(renderer.adaptive_touch_controls().attack_profile() == profile,
            "the equipped weapon selects its own Adaptive profile");
        tap_attack(187);
        expect(renderer.pad().buttons == (kind == 11 || kind == 9 ? 0x2000 : 0x1000),
            "SDL primary tap reaches native shot or melee/charge request");
        SDL_Delay(90);
        renderer.pump_events();
        expect(renderer.pad().buttons == 0, "new primary pulse releases through SDL");
        if (kind == 15) {
            using E = input::touch::AdaptiveElement;
            const auto aim = renderer.adaptive_touch_controls().placed(E::Special).centre;
            finger(SDL_EVENT_FINGER_DOWN, 190, aim);
            finger(SDL_EVENT_FINGER_UP, 190, aim);
            expect(renderer.adaptive_touch_controls().bow_aiming() && renderer.pad().buttons == 0x200,
                "SDL aim toggle latches R without starting charge");
            const auto left = renderer.adaptive_touch_controls().placed(E::LeftFire).centre;
            finger(SDL_EVENT_FINGER_DOWN, 191, left);
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0x1200, "editable left duplicate charges the native Bow");
            (void)renderer.take_touch_motion();
            const auto a = renderer.adaptive_touch_controls().area();
            const input::touch::Point free{a.left + a.width * .55f, a.top + a.height * .25f};
            finger(SDL_EVENT_FINGER_DOWN, 192, free);
            finger(SDL_EVENT_FINGER_MOTION, 192, {free.x + a.height * .08f, free.y + a.height * .05f});
            const auto drag = renderer.take_touch_motion();
            expect(drag.x > 0 && drag.y > 0 && renderer.pad().buttons == 0x1200,
                "free right-hand camera drag survives while the left fire button charges");
            finger(SDL_EVENT_FINGER_UP, 192, free);
            finger(SDL_EVENT_FINGER_UP, 191, left);
            expect(renderer.pad().buttons == 0x200, "SDL release fires while keeping aim active");
            for (const auto control : {E::Attack, E::LeftFire}) {
                const auto fire = renderer.adaptive_touch_controls().placed(control).centre;
                finger(SDL_EVENT_FINGER_DOWN, 195, fire);
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x1200, "either SDL fire control begins native aimed charge");
                finger(SDL_EVENT_FINGER_MOTION, 195, {fire.x, fire.y - 80.f});
                expect(renderer.pad().buttons == 0x3200, "upward SDL fire swipe adds Circle without releasing charge");
                finger(SDL_EVENT_FINGER_UP, 195, fire);
                for (unsigned n = 0; n < 3; ++n) {
                    renderer.sample_pad();
                    expect(renderer.pad().buttons == 0x3200, "unsampled SDL Arc Shot survives lift until guest reads");
                }
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x200, "SDL Arc Shot releases face buttons while keeping aim");
            }
            finger(SDL_EVENT_FINGER_DOWN, 191, left);
            renderer.sample_pad();
            renderer.set_game_input(false);
            renderer.set_game_input(true);
            for (unsigned n = 0; n < 3; ++n) {
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x5200, "menu resume preserves cancel-before-release ordering");
            }
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0 && !renderer.adaptive_touch_controls().bow_aiming(),
                "menu recovery cannot leave charge or aim held");
            finger(SDL_EVENT_FINGER_UP, 191, left);
            for (bool sampled : {false, true}) {
                finger(SDL_EVENT_FINGER_DOWN, 190, aim);
                finger(SDL_EVENT_FINGER_UP, 190, aim);
                finger(SDL_EVENT_FINGER_DOWN, 191, left);
                finger(SDL_EVENT_FINGER_MOTION, 191, {left.x, left.y - 80});
                if (sampled) renderer.sample_pad();
                expect(renderer.pad().buttons == 0x3200, "aimed Arc Shot is held before focus loss");
                lifecycle(SDL_EVENT_WINDOW_FOCUS_LOST);
                renderer.pump_events();
                lifecycle(SDL_EVENT_WINDOW_FOCUS_GAINED);
                finger(SDL_EVENT_FINGER_UP, 191, left);
                expect(!renderer.adaptive_touch_controls().bow_aiming(), "focus loss clears the Bow aim toggle");
                for (unsigned read = 0; read < 4; ++read) {
                    renderer.sample_pad();
                    expect(renderer.pad().buttons == (sampled && read < 3 ? 0x5200u : 0u),
                        "focus loss cancels only observed Bow charges for three reads without Arc Shot");
                }
            }
            finger(SDL_EVENT_FINGER_DOWN, 193, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 193, {adaptive_at.x, adaptive_at.y - 80});
            expect(renderer.pad().buttons == 0x2000, "upward Bow melee is still reachable after exiting aim");
            finger(SDL_EVENT_FINGER_CANCELED, 193, adaptive_at);
            finger(SDL_EVENT_FINGER_DOWN, 193, adaptive_at);
            SDL_Delay(120);
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0x1000, "outside aim SDL hold starts Triangle charge");
            finger(SDL_EVENT_FINGER_MOTION, 193, {adaptive_at.x, adaptive_at.y - 80});
            expect(renderer.pad().buttons == 0x3000, "outside aim upward SDL swipe preserves charge and adds Circle");
            finger(SDL_EVENT_FINGER_UP, 193, adaptive_at);
            expect(renderer.pad().buttons == 0, "outside aim charged SDL Arc Shot releases without another pulse");
            finger(SDL_EVENT_FINGER_DOWN, 193, adaptive_at);
            finger(SDL_EVENT_FINGER_MOTION, 193, {adaptive_at.x, adaptive_at.y + 80});
            expect(renderer.pad().buttons == 0, "downward SDL Bow swipe cannot apply coating or start a shot");
            finger(SDL_EVENT_FINGER_CANCELED, 193, adaptive_at);
            finger(SDL_EVENT_FINGER_DOWN, 190, aim);
            finger(SDL_EVENT_FINGER_UP, 190, aim);
            finger(SDL_EVENT_FINGER_DOWN, 191, left);
            renderer.sample_pad();
            finger(SDL_EVENT_FINGER_MOTION, 191, {left.x, left.y - 80});
            touch_context(game::control_context::Scene::Quest, false, true);
            renderer.pump_events();
            expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Interface &&
                    renderer.pad().buttons == 0 && !renderer.adaptive_touch_controls().bow_aiming(),
                "result overlay selects Interface and discards the active Arc Shot through SDL");
            finger(SDL_EVENT_FINGER_UP, 191, left);
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0, "old result-transition contact cannot confirm a reward or save prompt");
            const auto confirm = renderer.adaptive_touch_controls().placed(E::Alternate).centre;
            finger(SDL_EVENT_FINGER_DOWN, 196, confirm);
            expect(renderer.pad().buttons == 0x2000, "result screens expose ordinary interface confirmation");
            finger(SDL_EVENT_FINGER_UP, 196, confirm);
            touch_context(game::control_context::Scene::Quest);
            renderer.pump_events();
            expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Quest &&
                    renderer.pad().buttons == 0,
                "the next active quest restores clean combat controls");
        }
        if (kind == 14) {
            using E = input::touch::AdaptiveElement;
            expect(!renderer.adaptive_touch_controls().visible(E::Scope), "Gunlance has no scope");
            tap_weapon_button(E::Reload, {0x200, 0x200});
            for (int sample = 0; sample < 15; ++sample) {
                renderer.sample_pad();
                expect(!(renderer.pad().buttons & 0x2000u), "an unconfirmed guard cannot fire a shell");
            }
            expect(renderer.pad().buttons == 0, "an unconfirmed guard times out");
        }
        if (kind == 11 || kind == 9) {
            using E = input::touch::AdaptiveElement;
            const auto &controls = renderer.adaptive_touch_controls();
            const auto previous_type = equipment.load8(0x09100062u);
            const auto previous_flags = equipment.load32(0x09100BB0u);
            equipment.store8(0x09100062u, static_cast<std::uint8_t>(kind - 5));
            tap_weapon_button(E::Reload, {0x1000, 0x1000, 0});
            expect(!controls.visible(E::Scope) && controls.visible(E::Special),
                "the default bowgun layout has a single aim control");
            const auto aim = controls.placed(E::Special).centre;
            finger(SDL_EVENT_FINGER_DOWN, 190, aim, false);
            finger(SDL_EVENT_FINGER_MOTION, 190, {aim.x, aim.y - 80}, false);
            finger(SDL_EVENT_FINGER_UP, 190, {aim.x, aim.y - 80});
            for (int n = 0; n < 3; ++n) {
                renderer.sample_pad();
                expect(renderer.pad().buttons == (n < 2 ? 0x200 : 0), "upward aim flick sends a short R press");
            }
            expect(!controls.bowgun_scoped() && !controls.bowgun_aiming(), "the flick waits for the game's scope flag");
            equipment.store32(0x09100BB0u, previous_flags | 0x1000u);
            game::weapon::refresh(equipment);
            renderer.pump_events();
            expect(controls.bowgun_scoped() && controls.visible(E::LeftFire) && controls.visible(E::Special) &&
                    !controls.visible(E::Scope),
                "the native scope exposes the second trigger and retains a single aim control");
            draw_overlay();
            tap_weapon_button(E::Reload, {0x1000, 0x1000, 0});
            tap_weapon_button(E::Special, {0x200, 0x200, 0});
            expect(controls.bowgun_scoped() && !controls.bowgun_aiming(), "tapping to exit scope never latches R");
            equipment.store32(0x09100BB0u, previous_flags);
            game::weapon::refresh(equipment);
            renderer.pump_events();
            expect(!controls.bowgun_scoped() && !controls.visible(E::LeftFire) && controls.visible(E::Special),
                "leaving the native scope keeps the aim stick and hides the duplicate trigger");
            finger(SDL_EVENT_FINGER_DOWN, 190, aim);
            finger(SDL_EVENT_FINGER_UP, 190, aim);
            expect(controls.bowgun_aiming() && renderer.pad().buttons == 0x200, "SDL bowgun quick aim holds R");
            const auto left = controls.placed(E::LeftFire).centre;
            const auto swipe = SDL_GetTicksNS();
            finger(SDL_EVENT_FINGER_DOWN, 191, left, false, swipe - SDL_MS_TO_NS(5));
            finger(SDL_EVENT_FINGER_MOTION, 191, {left.x, left.y + 80}, true, swipe);
            expect(renderer.pad().buttons == 0x200, "left trigger flick down no longer reloads");
            finger(SDL_EVENT_FINGER_CANCELED, 191, left);
            tap_weapon_button(E::Reload, {0x1200, 0x1200, 0x200});
            tap_attack(191);
            expect(renderer.pad().buttons == 0x2200, "main trigger fires Circle while aiming");
            finger(SDL_EVENT_FINGER_DOWN, 190, aim);
            finger(SDL_EVENT_FINGER_UP, 190, aim);
            expect(renderer.pad().buttons == 0, "leaving aim clears the trigger and R");
            finger(SDL_EVENT_FINGER_DOWN, 190, aim);
            finger(SDL_EVENT_FINGER_UP, 190, aim);
            expect(controls.bowgun_aiming() && renderer.pad().buttons == 0x200, "Quick Aim is active before pause");
            // A guest read can precede the next event loop, even if the app has already resumed.
            std::thread([&] {
                lifecycle(kind == 11 ? SDL_EVENT_WILL_ENTER_BACKGROUND : SDL_EVENT_DID_ENTER_BACKGROUND);
                lifecycle(SDL_EVENT_DID_ENTER_FOREGROUND);
            }).join();
            expect(controls.bowgun_aiming(), "the SDL watch leaves touch state to the renderer thread");
            renderer.sample_pad();
            expect(!controls.bowgun_aiming() && renderer.pad().buttons == 0,
                "a background transition cancels Quick Aim before the next guest read");
            renderer.pump_events();
            expect(renderer.pad().buttons == 0, "foreground does not restore Quick Aim");
            equipment.store8(0x09100062u, previous_type);
            game::weapon::refresh(equipment);
        }
        if (kind == 11 || kind == 9 || kind == 15) {
            const auto ammo =
                renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Alternate).centre;
            expect(renderer.adaptive_touch_controls().visible(input::touch::AdaptiveElement::Alternate),
                "ranged ammo surface is visible through renderer");
            finger(SDL_EVENT_FINGER_DOWN, 188, ammo);
            finger(SDL_EVENT_FINGER_MOTION, 188, {ammo.x + 80, ammo.y});
            finger(SDL_EVENT_FINGER_UP, 188, ammo);
            for (unsigned n = 0; n < 10; ++n) {
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x100, "SDL ammunition waits native L preparation");
            }
            for (unsigned n = 0; n < 3; ++n) {
                renderer.sample_pad();
                expect(renderer.pad().buttons == 0x4100, "SDL ammunition advances exactly one native next entry");
            }
            renderer.sample_pad();
            expect(renderer.pad().buttons == 0, "SDL ammo gesture releases without firing or rolling");
        }
    }
    equipment.store32(0x0A05E600u, 0u);
    equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, 10);
    game::weapon::refresh(equipment);
    finger(SDL_EVENT_FINGER_DOWN, 81, adaptive_at);
    expect(renderer.adaptive_touch_controls().attack_profile() == input::touch::AttackProfile::Off &&
            (renderer.pad().buttons & 0x1000) != 0,
        "missing weapon data retains immediate ordinary button controls");
    finger(SDL_EVENT_FINGER_UP, 81, adaptive_at);

    // Publish synthetic live action-table facts through the real reader/renderer.
    equipment.store32(0x0A05E600u, 0x336F574Du); // The previous case deliberately unloaded this task.
    equipment.store8(game::kCharacter + game::kCharacterWeapon + 1, 12);
    equipment.store8(0x09100062u, 7u);
    equipment.store32(0x09100220u, 0u);
    equipment.store32(0x088E49C8u, 0x30420008u);
    equipment.store32(0x09200044u, 0x088A687Cu);
    equipment.store32(0x088A687Cu, 0x24820F80u);
    equipment.store32(0x0A10790Cu, 0x8C620304u);
    equipment.store32(0x0A10A3CCu, 0x8C8214A8u);
    equipment.store32(0x09FF53B0u, 0x09500000u);
    equipment.store32(0x091014A8u, 0x09400000u);
    equipment.store32(0x09100F84u, std::bit_cast<std::uint32_t>(0.f));
    equipment.store32(0x09100F8Cu, std::bit_cast<std::uint32_t>(2.f));
    equipment.store32(0x09100F94u, std::bit_cast<std::uint32_t>(100.f));
    constexpr unsigned requests[] = {0, 2, 1};
    for (unsigned i = 0; i < 3; ++i) {
        const auto row = 0x09400000u + i * 22u;
        equipment.store16(row, 4u);
        equipment.store16(row + 6u, 25u);
        equipment.store16(row + 8u, static_cast<std::uint16_t>(requests[i]));
    }
    equipment.store16(0x09400000u + 3u * 22u, 0xFFu);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.adaptive_touch_controls().available() == 0x1Cu,
        "real reader publishes only idle strike/thrust/fade choices to renderer");
    finger(SDL_EVENT_FINGER_DOWN, 181, adaptive_at);
    finger(SDL_EVENT_FINGER_MOTION, 181, {adaptive_at.x - 80, adaptive_at.y});
    expect(renderer.pad().buttons == 0 && renderer.pad().analog_x == 0x80,
        "SDL idle side gesture is blocked without a fallback strike or analog override");
    finger(SDL_EVENT_FINGER_UP, 181, adaptive_at);
    finger(SDL_EVENT_FINGER_DOWN, 182, adaptive_at);
    finger(SDL_EVENT_FINGER_MOTION, 182, {adaptive_at.x, adaptive_at.y - 80});
    expect(renderer.pad().buttons == 0x2000, "available SDL thrust retains original Circle input");
    finger(SDL_EVENT_FINGER_CANCELED, 182, adaptive_at);
    // Movement shares a low flag byte with draw/evade transitions.
    equipment.store32(0x09100220u, 0x1008u);
    equipment.store16(0x0910018Cu, 1u);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    const auto run = renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::Stick);
    finger(SDL_EVENT_FINGER_DOWN, 181, run.centre);
    finger(SDL_EVENT_FINGER_MOTION, 181, {run.centre.x, run.centre.y - run.radius});
    tap_attack(182);
    expect(renderer.pad().buttons == 0x1000 && renderer.pad().analog_y < 128 &&
            renderer.adaptive_touch_controls().available() == 0x1Cu,
        "running Long Sword sends Triangle without stopping movement or enabling side fades");
    equipment.store32(0x09100220u, 8u);
    equipment.store16(0x0910018Cu, 0x0800u);
    game::weapon::refresh(equipment);
    renderer.pump_events();
    expect(renderer.pad().buttons == 0 && renderer.pad().analog_y < 128,
        "evading closes the attack window without stealing movement");
    finger(SDL_EVENT_FINGER_CANCELED, 181, run.centre);
    equipment.store32(0x0A10A3CCu, 0u);
    equipment.store16(game::kCharacter, 0);
    game::weapon::refresh(equipment);
    const auto adaptive_toggle =
        renderer.adaptive_touch_controls().placed(input::touch::AdaptiveElement::DpadToggle).centre;
    finger(SDL_EVENT_FINGER_DOWN, 82, adaptive_toggle);
    finger(SDL_EVENT_FINGER_UP, 82, adaptive_toggle);
    expect(!player.touch_adaptive.at(input::touch::AdaptiveElement::DPad).shown &&
            !player.touch_action.at(input::touch::Element::DPad).shown,
        "Adaptive D-pad toggle persists independently from Action");
    // Real SDL item gestures must reach pad reads, not just the pure model.
    using E = input::touch::AdaptiveElement;
    const auto item_at = renderer.adaptive_touch_controls().placed(E::ItemBar).centre;
    const auto step = renderer.adaptive_touch_controls().area().height * .07f;
    finger(SDL_EVENT_FINGER_DOWN, 83, item_at);
    finger(SDL_EVENT_FINGER_MOTION, 83, {item_at.x + step, item_at.y});
    finger(SDL_EVENT_FINGER_UP, 83, {item_at.x + step, item_at.y});
    lifecycle(SDL_EVENT_WINDOW_FOCUS_LOST, true);
    renderer.pump_events();
    expect(renderer.pad().buttons == 0x100, "another window losing focus leaves the completed swipe queued");
    lifecycle(SDL_EVENT_WINDOW_FOCUS_LOST);
    renderer.pump_events();
    expect(renderer.pad().buttons == 0, "focus loss immediately clears the queued L lead-in");
    for (unsigned read = 0; read < 15; ++read) {
        renderer.sample_pad();
        expect(renderer.pad().buttons == 0, "no queued Items selection reaches guest reads after focus loss");
    }
    lifecycle(SDL_EVENT_WINDOW_FOCUS_GAINED, true);
    finger(SDL_EVENT_FINGER_DOWN, 84, item_at);
    finger(SDL_EVENT_FINGER_MOTION, 84, {item_at.x + step, item_at.y});
    lifecycle(SDL_EVENT_WINDOW_FOCUS_GAINED);
    finger(SDL_EVENT_FINGER_UP, 84, item_at);
    expect(renderer.pad().buttons == 0, "a swipe begun without focus cannot leak into the focused window");
    // Fresh swipes after regain must still reach the game in order.
    lifecycle(SDL_EVENT_WINDOW_FOCUS_LOST);
    lifecycle(SDL_EVENT_WINDOW_FOCUS_GAINED);
    for (int side : {-1, 1}) {
        finger(SDL_EVENT_FINGER_DOWN, 83, item_at);
        finger(SDL_EVENT_FINGER_MOTION, 83, {item_at.x + side * step, item_at.y});
        finger(SDL_EVENT_FINGER_UP, 83, {item_at.x + side * step, item_at.y});
    }
    for (unsigned read = 0; read < 10; ++read) {
        renderer.sample_pad();
        expect(renderer.pad().buttons == 0x100, "SDL item swipe sends L alone for actual game preparation");
        if (read < 9)
            for (unsigned poll = 0; poll < 3; ++poll) {
                renderer.pump_events();
                expect(renderer.pad().buttons == 0x100, "extra renderer polls do not advance item preparation");
            }
    }
    for (auto expected : {0x8100u, 0x2100u}) {
        for (unsigned read = 0; read < 3; ++read) {
            renderer.sample_pad();
            expect(renderer.pad().buttons == expected, "queued SDL swipe selects with L plus one face button");
        }
        renderer.sample_pad();
        expect((renderer.pad().buttons & 0xA000) == 0, "SDL item selection releases before the next queued press");
    }
    renderer.sample_pad();
    expect(renderer.pad().buttons == 0, "SDL quick swipes finish without an item-use pulse or held L");
    finger(SDL_EVENT_FINGER_DOWN, 84, item_at);
    finger(SDL_EVENT_FINGER_MOTION, 84, {item_at.x + step, item_at.y});
    renderer.set_game_input(false);
    renderer.set_game_input(true);
    for (unsigned read = 0; read < 15; ++read) renderer.sample_pad();
    expect(renderer.pad().buttons == 0, "opening the menu cancels queued Adaptive item input");
    finger(SDL_EVENT_FINGER_DOWN, 90, renderer.adaptive_touch_controls().placed(E::Special).centre);
    touch_context(game::control_context::Scene::Hub);
    renderer.sample_pad();
    expect(renderer.pad().buttons == 0 && renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Hub,
        "automatic context transition releases held input before exposing hub buttons");
    const auto &hub_controls = renderer.adaptive_touch_controls();
    expect(hub_controls.hub_prompt() == input::touch::HubPrompt::Hall && !hub_controls.visible(E::Alternate) &&
            hub_controls.visible(E::Interact) && hub_controls.visible(E::Evade),
        "the live layout exposes both hall choices without an unrelated talk action");
    const auto online = hub_controls.placed(E::Interact).centre;
    const auto offline = hub_controls.placed(E::Evade).centre;
    finger(SDL_EVENT_FINGER_DOWN, 1031, online);
    expect(renderer.pad().buttons == 0x4000, "online Wi-Fi sends Cross through the SDL pad path");
    finger(SDL_EVENT_FINGER_UP, 1031, online);
    finger(SDL_EVENT_FINGER_DOWN, 1032, offline);
    expect(renderer.pad().buttons == 0x8000, "offline Wi-Fi sends Square through the SDL pad path");
    finger(SDL_EVENT_FINGER_UP, 1032, offline);
    draw_overlay();

    const auto sprint = hub_controls.placed(E::Special).centre;
    finger(SDL_EVENT_FINGER_DOWN, 1033, sprint);
    expect(renderer.pad().buttons == 0x0200, "village sprint holds R before sitting down");
    touch_context(game::control_context::Scene::Hub, false, false, true);
    renderer.sample_pad();
    expect(hub_controls.mode() == input::touch::AdaptiveMode::Gestures && renderer.pad().buttons == 0 &&
            hub_controls.visible(E::DPad) && hub_controls.visible(E::LeftShoulder) && !hub_controls.visible(E::Stick),
        "sitting in the hot spring releases sprint and exposes gesture controls");
    finger(SDL_EVENT_FINGER_UP, 1033, sprint);
    const auto gesture_triangle = hub_controls.placed(E::Attack).centre;
    finger(SDL_EVENT_FINGER_DOWN, 1034, gesture_triangle);
    expect(renderer.pad().buttons == 0x1000, "seated gestures send raw Triangle through SDL");
    draw_overlay();
    touch_context(game::control_context::Scene::Hub);
    renderer.sample_pad();
    expect(hub_controls.mode() == input::touch::AdaptiveMode::Hub && renderer.pad().buttons == 0 &&
            hub_controls.hub_prompt() == input::touch::HubPrompt::Hall,
        "standing up clears a held gesture before restoring village interactions");
    finger(SDL_EVENT_FINGER_UP, 1034, gesture_triangle);

    const auto commands = renderer.adaptive_touch_controls().placed(E::Pause).centre;
    finger(SDL_EVENT_FINGER_DOWN, 1001, commands);
    finger(SDL_EVENT_FINGER_UP, 1001, commands);
    const auto interface_toggle = renderer.adaptive_touch_controls().placed(E::InterfaceToggle).centre;
    finger(SDL_EVENT_FINGER_DOWN, 91, interface_toggle);
    finger(SDL_EVENT_FINGER_UP, 91, interface_toggle);
    expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Interface,
        "manual interface button overrides hub detection");
    finger(SDL_EVENT_FINGER_DOWN, 1002, commands);
    finger(SDL_EVENT_FINGER_UP, 1002, commands);
    const auto second_toggle = renderer.adaptive_touch_controls().placed(E::InterfaceToggle).centre;
    finger(SDL_EVENT_FINGER_DOWN, 92, second_toggle);
    finger(SDL_EVENT_FINGER_UP, 92, second_toggle);
    expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Hub,
        "second interface tap returns to automatic detection");
    touch_context(game::control_context::Scene::Quest, true);
    renderer.sample_pad();
    expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Interface &&
            renderer.adaptive_touch_controls().attack_profile() == input::touch::AttackProfile::Off,
        "quest menus take priority over equipped weapon gestures");
    touch_context(game::control_context::Scene::Unknown);
    renderer.sample_pad();
    expect(renderer.adaptive_touch_controls().mode() == input::touch::AdaptiveMode::Interface,
        "before loading a character, interface controls remain available");
    player = saved;
    settings::save();
}

void scripted_mouse_contracts(gpu::VulkanRenderer &renderer) {
    const auto saved = settings::current();
    auto &player = settings::current();
    player.mouse = true;
    player.background_gamepad = true;
    player.controls.keys = {};
    player.controls.pad = {};
    player.controls.keys[static_cast<int>(input::Action::Triangle)][0].inputs[0] = input::mouse_button(1);
    ui::Layer::get().set_interactive(false);
    renderer.set_scripted_input(true);
    renderer.set_pointer_free(false);
    renderer.set_game_input(true);
    renderer.pump_events();
    expect(renderer.mouse_captured(), "scripted game captures logical mouse without taking the physical pointer");
    static_cast<void>(renderer.take_mouse_motion());
    auto motion = [&](std::uint32_t device, float x, float y) {
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.windowID = SDL_GetWindowID(renderer.window());
        event.motion.which = device;
        event.motion.xrel = x;
        event.motion.yrel = y;
        expect(SDL_PushEvent(&event), "mouse motion event queues");
        renderer.pump_events();
    };
    motion(0, 90, 80);
    const auto ignored = renderer.take_mouse_motion();
    expect(ignored.x == 0 && ignored.y == 0, "scripted run rejects unrelated physical-device mouse motion");
    motion(gpu::kScriptedMouse, 7, -3);
    const auto moved = renderer.take_mouse_motion();
    expect(moved.x == 7 && moved.y == -3, "scripted captured mouse retains exact relative counts");
    const auto consumed = renderer.take_mouse_motion();
    expect(consumed.x == 0 && consumed.y == 0, "mouse motion is consumed once");
    auto button = [&](std::uint32_t device, bool down) {
        SDL_Event event{};
        event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.windowID = SDL_GetWindowID(renderer.window());
        event.button.which = device;
        event.button.button = 1;
        event.button.down = down;
        expect(SDL_PushEvent(&event), "mouse button event queues");
        renderer.pump_events();
        renderer.sample_pad();
    };
    button(0, true);
    expect((renderer.pad().buttons & 0x1000) == 0, "unrelated device cannot press scripted PSP mouse binding");
    button(gpu::kScriptedMouse, true);
    expect((renderer.pad().buttons & 0x1000) != 0, "scripted mouse button drives exact PSP Triangle binding");
    button(0, false);
    expect((renderer.pad().buttons & 0x1000) == 0, "mouse release clears held state across device identity");
    button(gpu::kScriptedMouse, true);
    motion(gpu::kScriptedMouse, 2, 4);
    renderer.set_pointer_free(true);
    renderer.pump_events();
    renderer.sample_pad();
    const auto freed = renderer.take_mouse_motion();
    expect(!renderer.mouse_captured() && (renderer.pad().buttons & 0x1000) == 0 && freed.x == 0 && freed.y == 0,
        "freeing pointer drops held buttons and accumulated motion without a camera jump");
    motion(gpu::kScriptedMouse, 50, 60);
    const auto ungrabbed = renderer.take_mouse_motion();
    expect(ungrabbed.x == 0 && ungrabbed.y == 0, "uncaptured scripted mouse motion does not reach game");
    renderer.set_pointer_free(false);
    renderer.pump_events();
    player.controls.keys[static_cast<int>(input::Action::Circle)][0].inputs[0] = input::kWheelUp;
    player.controls.keys[static_cast<int>(input::Action::Cross)][0].inputs[0] = input::kWheelDown;
    auto wheel = [&](std::uint32_t device, float delta) {
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.windowID = SDL_GetWindowID(renderer.window());
        event.wheel.which = device;
        event.wheel.y = delta;
        SDL_PushEvent(&event);
        renderer.pump_events();
        renderer.sample_pad();
    };
    wheel(0, 1);
    expect((renderer.pad().buttons & 0x6000) == 0, "scripted input ignores physical wheel events");
    wheel(gpu::kScriptedMouse, 1);
    expect((renderer.pad().buttons & 0x6000) == 0x2000, "wheel up reaches its PSP Circle binding");
    SDL_Delay(60);
    renderer.sample_pad();
    expect((renderer.pad().buttons & 0x6000) == 0, "wheel pulse releases without another event");
    SDL_Delay(40);
    wheel(gpu::kScriptedMouse, -1);
    expect((renderer.pad().buttons & 0x6000) == 0x4000, "wheel down reaches its PSP Cross binding");
    renderer.set_pointer_free(true);
    renderer.pump_events();
    renderer.sample_pad();
    expect((renderer.pad().buttons & 0x6000) == 0, "releasing pointer clears wheel bindings");
    player.controls.keys = {};
    player.controls.keys[static_cast<int>(input::Action::ItemLeft)][0] = input::single(input::kWheelUp);
    player.controls.keys[static_cast<int>(input::Action::ItemRight)][0] = input::single(input::kWheelDown);
    renderer.set_pointer_free(false);
    renderer.pump_events();
    const auto read_items = [&] {
        renderer.sample_pad();
        return renderer.pad().buttons & 0xA100u;
    };
    wheel(gpu::kScriptedMouse, -2);
    wheel(gpu::kScriptedMouse, 1);
    // Let both wheel timers elapse between game reads. Pumps cannot finish the lead or release.
    const auto expire_pulse = [&] {
        SDL_Delay(60);
        renderer.pump_events();
        SDL_Delay(40);
        renderer.pump_events();
    };
    expire_pulse();
    for (unsigned i = 2; i < input::kLeadReads; ++i)
        expect(read_items() == input::kLeadButton, "wheel item lead counts pad reads only");
    for (const auto press : {0x2100u, 0x2100u, 0x8100u}) {
        expect(read_items() == press, "wheel item steps arrive separately and in order");
        expire_pulse();
        for (unsigned i = 1; i < input::kMinReads; ++i)
            expect(read_items() == press, "each wheel selection lasts the minimum pad reads");
        renderer.pump_events();
        expect(read_items() == (press == 0x8100u ? 0u : input::kLeadButton),
            "a pad read releases the face button and keeps L only between steps");
    }
    wheel(gpu::kScriptedMouse, 2);
    expect(renderer.pad().buttons & input::kLeadButton, "a fresh wheel step starts preparing L");
    renderer.set_pointer_free(true);
    renderer.pump_events();
    renderer.set_pointer_free(false);
    renderer.pump_events();
    for (unsigned i = 0; i < input::kLeadReads + input::kMinReads; ++i)
        expect(read_items() == 0, "capture loss cancels the pending item and queued wheel steps");
    renderer.set_game_input(false);
    renderer.set_scripted_input(false);
    renderer.set_pointer_free(false);
    player = saved;
    settings::save();
}

void virtual_gamepad_contracts(gpu::VulkanRenderer &renderer) {
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    desc.name = "Yakumo synthetic test gamepad";
    const auto id = SDL_AttachVirtualJoystick(&desc);
    expect(id != 0, "synthetic SDL gamepad attaches");
    if (!id) return;
    auto *pad = SDL_OpenGamepad(id);
    expect(pad != nullptr, "virtual joystick is recognized as a gamepad");
    if (!pad) {
        SDL_DetachVirtualJoystick(id);
        return;
    }
    auto *joystick = SDL_GetGamepadJoystick(pad);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, &pad, 1);
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    auto frame = [&] {
        SDL_UpdateJoysticks();
        renderer.pump_events();
        layer.begin_frame();
        ui::text_input_frame();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto press = [&](SDL_GamepadButton button) {
        expect(SDL_SetJoystickVirtualButton(joystick, button, true), "virtual gamepad button presses");
        frame();
        expect(SDL_GetGamepadButton(pad, button), "SDL gamepad observes virtual pressed state");
        expect(SDL_SetJoystickVirtualButton(joystick, button, false), "virtual gamepad button releases");
        frame();
    };
    frame();
    frame();
    std::optional<std::string> result;
    ui::TextInputRequest request;
    request.title = "Gamepad keyboard contract";
    request.max_length = 16;
    ui::open_text_input(request, [&](auto text) { result = std::move(text); });
    frame();
    frame();
    expect(layer.gamepad_armed(), "released virtual gamepad arms keyboard input");
    const auto confirm = layer.confirm_south() ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST;
    const auto back = layer.confirm_south() ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH;
    press(confirm);                 // q
    press(SDL_GAMEPAD_BUTTON_WEST); // Shift once
    press(confirm);                 // Q, resets shift
    press(SDL_GAMEPAD_BUTTON_WEST);
    press(SDL_GAMEPAD_BUTTON_WEST);  // Caps lock
    press(confirm);                  // Q
    press(SDL_GAMEPAD_BUTTON_WEST);  // Shift off
    press(back);                     // delete last Q
    press(SDL_GAMEPAD_BUTTON_NORTH); // space
    press(SDL_GAMEPAD_BUTTON_BACK);  // symbol page
    press(confirm);                  // !
    press(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    press(SDL_GAMEPAD_BUTTON_DPAD_UP);
    press(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    press(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    press(SDL_GAMEPAD_BUTTON_START);
    if (result != "qQ !" || ui::text_input_open())
        std::cerr << "virtual result=" << result.value_or("<empty>") << " open=" << ui::text_input_open() << "\n";
    expect(result == "qQ !" && !ui::text_input_open(),
        "gamepad keyboard shift/caps/delete/space/symbols/cursor/accept contract");
    layer.begin_binding_capture(ui::Layer::Capture::Pad);
    press(SDL_GAMEPAD_BUTTON_SOUTH);
    auto captured = layer.take_captured_binding();
    expect(captured && captured->inputs[0] == input::pad(input::PadInput::South),
        "real SDL pad capture records released button");
    auto controller_frame = [&](const char *focused = nullptr, bool back = false) {
        SDL_UpdateJoysticks();
        renderer.pump_events();
        layer.begin_frame();
        ui::begin_panel("##controller-contract", "Public controller", "", false);
        ui::begin_content();
        if (focused) {
            auto *window = ImGui::GetCurrentWindow();
            const auto focus = window->GetID(focused);
            ImGui::FocusWindow(window);
            ImGui::SetFocusID(focus, window);
            ImGui::SetNavCursorVisible(true);
        }
        if (ui::controllers_screen_open())
            ui::controllers_screen(back);
        else
            ui::controllers_rows();
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto activate = [&](const char *label) {
        controller_frame(label);
        controller_frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        controller_frame(label);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        controller_frame();
    };
    controller_frame();
    activate("Connected Controllers");
    expect(ui::controllers_screen_open(), "controller row opens actual connected device screen");
    expect(SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 24000), "live controller axis changes");
    expect(SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true), "live controller button changes");
    controller_frame();
    expect(input::devices::snapshot(id).axes[SDL_GAMEPAD_AXIS_LEFTX] == 24000,
        "controller live snapshot reads actual virtual SDL axis");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    controller_frame();
    activate("Set Up This Controller Again");
    controller_frame();
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    controller_frame();
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    controller_frame();
    // Reusing the same physical button is rejected for the next face control.
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    controller_frame();
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    controller_frame();
    activate("Back One Step");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    controller_frame();
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    controller_frame();
    // One real answer, then deliberately skip controls absent from this fixture.
    for (int step = 1; step < 20; ++step) activate("Skip This One");
    activate("Save and Use This Layout");
    const auto info = input::devices::info(id);
    expect(info && info->saved, "controller wizard saves actual first button answer for virtual device");
    const auto file = input::devices::mappings_file();
    std::ifstream mappings(file);
    const std::string saved{std::istreambuf_iterator<char>(mappings), std::istreambuf_iterator<char>()};
    expect(saved.find("a:b0") != std::string::npos && saved.find("Yakumo synthetic test gamepad") != std::string::npos,
        "saved SDL mapping contains exact virtual device name and recorded bottom button");
    mappings.close(); // Windows needs readers closed before the mapping file is replaced.
    activate("Set Up This Controller Again");
    controller_frame(nullptr, true); // Back cancels the wizard, leaving its list open.
    expect(ui::controllers_screen_open() && input::devices::info(id)->saved,
        "cancelled setup keeps controller screen and previous mapping");
    activate("Remove My Layout");
    expect(input::devices::info(id) && !input::devices::info(id)->saved,
        "removing virtual controller layout clears saved mapping");
    std::ifstream removed(file);
    const std::string remaining{std::istreambuf_iterator<char>(removed), std::istreambuf_iterator<char>()};
    expect(remaining.find("Yakumo synthetic test gamepad") == std::string::npos,
        "removed mapping no longer appears in sandbox database");
    removed.close();
    controller_frame(nullptr, true);
    expect(!ui::controllers_screen_open(), "back closes controller screen after successful wizard");
    const auto saved_settings = settings::current();
    auto &player = settings::current();
    player.background_gamepad = true;
    player.controls.keys = {};
    player.controls.pad = {};
    player.controls.swap_sticks = false;
    player.confirm_south = false;
    player.dead_zone = 0.2f;
    player.trigger = 0.5f;
    player.right_stick = settings::RightStick::Camera;
    player.invert_camera_x = player.invert_camera_y = false;
    player.controls.pad[static_cast<int>(input::Action::Triangle)][0].inputs[0] = input::pad(input::PadInput::South);
    player.controls.pad[static_cast<int>(input::Action::Cross)][0].inputs[0] = input::pad(input::PadInput::LeftTrigger);
    layer.set_interactive(false);
    renderer.set_game_input(true);
    auto sample = [&] {
        SDL_UpdateJoysticks();
        renderer.pump_events();
        renderer.sample_pad();
        return renderer.pad();
    };
    for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis) SDL_SetJoystickVirtualAxis(joystick, axis, 0);
    for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button)
        SDL_SetJoystickVirtualButton(joystick, button, false);
    sample();
    expect(SDL_HideWindow(renderer.window()), "focus fixture hides its own test window");
    sample();
    expect((SDL_GetWindowFlags(renderer.window()) & SDL_WINDOW_INPUT_FOCUS) == 0,
        "hidden test window has no keyboard focus");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767);
    expect((sample().buttons & 0x1000) != 0 && sample().analog_x == 255,
        "explicit background option admits held controller buttons and analog motion");
    player.background_gamepad = false;
    expect(sample().buttons == 0 && sample().analog_x == 128 && sample().right_x == 128,
        "disabling background input immediately neutralizes held buttons and analog axes");
    expect(!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, true),
        "disabling background input also updates the SDL event policy");
    player.background_gamepad = true;
    expect((sample().buttons & 0x1000) != 0 && sample().analog_x == 255,
        "reenabling background input samples current physical state without stale resolver state");
    expect(SDL_GetHintBoolean(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, false),
        "reenabling background input restores SDL background events");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    player.lock_on = true;
    player.controls.pad[static_cast<int>(input::Action::LockOn)][0].inputs[0] = input::pad(input::PadInput::RightStick);
    sample();
    static_cast<void>(renderer.take_lock_on_press());
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
    sample();
    expect(!renderer.take_lock_on_press(), "held background lock-on waits for a real release");
    player.background_gamepad = false;
    sample();
    expect(!renderer.take_lock_on_press(), "blocking background controller input does not synthesize a lock-on tap");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
    player.background_gamepad = true;
    sample();
    expect(!renderer.take_lock_on_press(), "reenabling a released controller does not replay the cancelled tap");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    sample();
    expect(sample().buttons == 0 && sample().analog_x == 128, "background controller releases return to neutral");
    player.background_mute = true;
    player.mute = false;
    player.volume = 70;
    SDL_Event foreign_focus{};
    foreign_focus.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    foreign_focus.window.windowID = SDL_GetWindowID(renderer.window()) + 1000;
    SDL_PushEvent(&foreign_focus);
    sample();
    expect(
        audio::AudioSink::instance().output_gain() == 0.0f, "foreign focus event cannot unmute this unfocused window");
    player.background_mute = false;
    sample();
    expect(std::abs(audio::AudioSink::instance().output_gain() - 0.7f) < 0.0001f,
        "renderer refreshes changed audio settings without waiting for another focus event");
    expect(SDL_ShowWindow(renderer.window()), "focus fixture restores its test window");
    sample();
    player.controls.keys[static_cast<int>(input::Action::FrameStep)][0].inputs[0] = input::key(SDL_SCANCODE_F13);
    renderer.set_scripted_key(SDL_SCANCODE_F13, true);
    sample();
    expect(renderer.frame_step_held(), "frame-step binding becomes held while game input is enabled");
    sample();
    expect(renderer.frame_step_held(), "frame step remains held across subsequent samples");
    renderer.set_game_input(false);
    sample();
    expect(!renderer.frame_step_held(), "disabled game input gates a physically held frame-step binding");
    renderer.set_game_input(true);
    renderer.set_scripted_key(SDL_SCANCODE_F13, false);
    sample();
    expect(!renderer.frame_step_held(), "releasing frame-step restores the unheld state");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    expect((sample().buttons & 0x1000) != 0, "physical virtual South button drives exact custom PSP Triangle bit");
    player.confirm_south = true;
    expect((sample().buttons & 0x1000) == 0, "confirm swap changes physical custom face-button source");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, true);
    expect((sample().buttons & 0x1000) != 0, "swapped virtual East button drives same PSP Triangle binding");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_EAST, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -24000);
    expect((sample().buttons & 0x4000) == 0, "trigger below configured threshold leaves PSP Cross released");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
    expect((sample().buttons & 0x4000) != 0, "trigger above configured threshold presses exact PSP Cross bit");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 1000);
    expect(sample().analog_x == 128, "movement dead zone leaves centered PSP analog value");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767);
    expect(sample().analog_x == 255, "full virtual movement axis reaches PSP analog endpoint");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
    expect(sample().right_x == 255, "full virtual camera axis reaches HD analog endpoint");
    player.invert_camera_x = true;
    expect(sample().right_x == 1, "camera inversion reverses normalized virtual axis endpoint");
    player.right_stick = settings::RightStick::DPad;
    expect((sample().buttons & 0x20) != 0 && sample().right_x == 128,
        "D-pad camera mode emits PSP Right without also turning HD analog camera");
    player.right_stick = settings::RightStick::Off;
    expect((sample().buttons & 0xf0) == 0 && sample().right_x == 128,
        "disabled camera mode leaves both PSP directions and HD camera centered");
    player.controls.swap_sticks = true;
    expect(sample().analog_x == 255, "swapped sticks move PSP analog from virtual right axis");
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    sample();
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    player.free_camera = true;
    renderer.set_scripted_key(SDL_SCANCODE_F6, true);
    sample();
    expect(renderer.take_free_camera_controls().toggle, "scripted F6 requests one free-camera toggle");
    sample();
    expect(!renderer.take_free_camera_controls().toggle, "held free-camera toggle does not repeat");
    renderer.set_scripted_key(SDL_SCANCODE_F6, false);
    renderer.set_free_camera(true);
    for (const auto key : {SDL_SCANCODE_D, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_P,
             SDL_SCANCODE_R, SDL_SCANCODE_EQUALS})
        renderer.set_scripted_key(key, true);
    sample();
    const auto flying = renderer.take_free_camera_controls();
    expect(flying.right == 1 && flying.forward == 1 && flying.up == 1 && flying.fast && !flying.slow && flying.pause &&
            flying.reset && flying.speed_steps == 1,
        "flying free camera receives held motion plus independent pause/reset/speed press edges");
    sample();
    const auto held = renderer.take_free_camera_controls();
    expect(held.right == 1 && held.forward == 1 && held.up == 1 && !held.pause && !held.reset && held.speed_steps == 0,
        "taking camera controls consumes press edges while preserving held movement");
    for (const auto key : {SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_Q, SDL_SCANCODE_LCTRL})
        renderer.set_scripted_key(key, true);
    sample();
    const auto opposing = renderer.take_free_camera_controls();
    expect(opposing.right == 0 && opposing.forward == 0 && opposing.up == 0 && opposing.fast && opposing.slow,
        "opposing camera motion keys cancel while fast and slow modifiers stay independent");
    for (const auto key : {SDL_SCANCODE_D, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_P,
             SDL_SCANCODE_R, SDL_SCANCODE_EQUALS, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_Q, SDL_SCANCODE_LCTRL})
        renderer.set_scripted_key(key, false);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 32767);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, 32767);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    sample();
    const auto pad_flying = renderer.take_free_camera_controls();
    expect(pad_flying.right == 1 && pad_flying.up == 1 && pad_flying.look_x == -1,
        "virtual gamepad supplies shaped free-camera movement, shoulder elevation and inverted look");
    SDL_HideWindow(renderer.window());
    player.background_gamepad = false;
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_BACK, true);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
    sample();
    const auto blocked_flying = renderer.take_free_camera_controls();
    expect(blocked_flying.right == 0 && blocked_flying.up == 0 && blocked_flying.look_x == 0 && !blocked_flying.toggle,
        "unfocused controller cannot move or toggle the free camera when background input is disabled");
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_BACK, false);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
    player.background_gamepad = true;
    SDL_ShowWindow(renderer.window());
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    player.free_camera = false;
    renderer.set_free_camera(false);
    sample();
    const auto off = renderer.take_free_camera_controls();
    expect(!off.toggle && off.right == 0 && off.look_x == 0 && !off.fast,
        "disabled free camera clears all held and pressed control state");
    player.lock_on = true;
    player.controls.keys[static_cast<int>(input::Action::Screenshot)][0].inputs[0] = input::key(SDL_SCANCODE_F12);
    player.controls.keys[static_cast<int>(input::Action::HideHud)][0].inputs[0] = input::key(SDL_SCANCODE_F11);
    player.controls.keys[static_cast<int>(input::Action::LockOn)][0].inputs[0] = input::key(SDL_SCANCODE_F7);
    static_cast<void>(renderer.take_screenshot_request());
    static_cast<void>(renderer.take_hide_hud_toggle());
    static_cast<void>(renderer.take_lock_on_press());
    renderer.set_scripted_key(SDL_SCANCODE_F12, true);
    renderer.set_scripted_key(SDL_SCANCODE_F11, true);
    sample();
    expect(renderer.take_screenshot_request() && renderer.take_hide_hud_toggle(),
        "custom screenshot and HUD bindings each produce one host request");
    sample();
    expect(!renderer.take_screenshot_request() && !renderer.take_hide_hud_toggle(),
        "holding host request keys does not repeat consumed presses");
    renderer.set_scripted_key(SDL_SCANCODE_F12, false);
    renderer.set_scripted_key(SDL_SCANCODE_F11, false);
    renderer.set_scripted_key(SDL_SCANCODE_F7, true);
    sample();
    expect(!renderer.take_lock_on_press(), "lock-on tap is not emitted before physical release");
    renderer.set_scripted_key(SDL_SCANCODE_F7, false);
    sample();
    expect(renderer.take_lock_on_press() && !renderer.take_lock_on_press(),
        "released lock-on binding produces a single consumable tap");
    auto secondary_desc = desc;
    secondary_desc.name = "Public secondary test gamepad";
    const auto secondary_id = SDL_AttachVirtualJoystick(&secondary_desc);
    auto *secondary = secondary_id ? SDL_OpenJoystick(secondary_id) : nullptr;
    expect(secondary != nullptr, "second actual virtual gamepad connects independently");
    renderer.pump_events();
    expect(renderer.gamepad() && SDL_GetGamepadID(renderer.gamepad()) == id,
        "connecting a second ordinary pad does not steal the first player's input");
    if (secondary) {
        const char *follow = std::getenv("MHP3RD_PAD_FOLLOW");
        const bool follows = !follow || std::string_view(follow) != "0";
        SDL_SetJoystickVirtualButton(secondary, SDL_GAMEPAD_BUTTON_SOUTH, true);
        sample();
        expect(renderer.gamepad() && SDL_GetGamepadID(renderer.gamepad()) == (follows ? secondary_id : id),
            "ordinary pad button follows documented active-controller or fixed-first policy");
        SDL_SetJoystickVirtualButton(secondary, SDL_GAMEPAD_BUTTON_SOUTH, false);
        sample();
        SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true);
        sample();
        expect(renderer.gamepad() && SDL_GetGamepadID(renderer.gamepad()) == id,
            "pressing the first pad returns game input to its original owner");
        SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, false);
        sample();
        SDL_CloseJoystick(secondary);
        SDL_DetachVirtualJoystick(secondary_id);
        renderer.pump_events();
        expect(renderer.gamepad() && SDL_GetGamepadID(renderer.gamepad()) == id,
            "disconnecting the secondary pad preserves the connected first pad");
    }
    player = saved_settings;
    settings::save();
    renderer.set_game_input(false);
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
    SDL_CloseGamepad(pad);
    expect(SDL_DetachVirtualJoystick(id), "virtual test device detaches");
    renderer.pump_events();
    layer.set_interactive(false);
}

void focused_widget_contracts(gpu::VulkanRenderer &renderer) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    int value = 9, mode = 0, delta{};
    bool on{};
    auto frame = [&](bool disabled = false) {
        layer.begin_frame();
        ui::begin_panel("##focused-contract", "Focused contracts", "", false);
        ui::begin_content();
        ui::focus_next_row();
        if (mode == 0)
            ui::slider_row("Bounded slider", value, 0, 10, 3, "%d", {disabled, "", "Slider contract", true});
        else if (mode == 1) {
            if (ui::toggle_row("Toggle", on, {disabled})) on = !on;
        } else
            delta = ui::choice_row("Choice", "Public choice", {disabled});
        ui::info_row("Information", "Public fixture");
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto press = [&](ImGuiKey key, bool disabled = false) {
        ImGui::GetIO().AddKeyEvent(key, true);
        frame(disabled);
        ImGui::GetIO().AddKeyEvent(key, false);
        frame(disabled);
    };
    frame();
    frame();
    press(ImGuiKey_RightArrow);
    expect(value == 10, "slider step clamps at upper bound");
    press(ImGuiKey_LeftArrow);
    expect(value == 7, "slider keyboard uses configured step");
    value = 1;
    press(ImGuiKey_LeftArrow);
    expect(value == 0, "slider step clamps at lower bound");
    press(ImGuiKey_RightArrow, true);
    expect(value == 0, "disabled focused slider ignores keyboard changes");
    mode = 1;
    frame();
    press(ImGuiKey_RightArrow);
    expect(on, "right enables focused toggle");
    press(ImGuiKey_RightArrow);
    expect(on, "right on enabled toggle is idempotent");
    press(ImGuiKey_LeftArrow);
    expect(!on, "left disables focused toggle");
    press(ImGuiKey_RightArrow, true);
    expect(!on, "disabled toggle ignores keyboard changes");
    mode = 2;
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, true);
    frame();
    expect(delta == 1, "choice keyboard right returns next delta");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, false);
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, true);
    frame();
    expect(delta == -1, "choice keyboard left returns previous delta");
    ImGui::GetIO().AddKeyEvent(ImGuiKey_LeftArrow, false);
    frame();
    layer.set_interactive(false);
}

// One finite key gesture terminates each modal. The enclosing CTest timeout
// bounds the real UI event loop if a regression ignores this gesture.
void setup_screen_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    auto setup = ui::make_setup_screens();
    expect(setup != nullptr, "setup uses the actual in-window installer interface");
    expect(!with_escape(renderer, [&] { return setup->introduce(sandbox); }), "welcome back cancels installation");
    expect(!with_escape(renderer, [&] { return setup->offer_retry("Synthetic invalid image"); }),
        "invalid-image retry screen permits quitting");
    expect(!with_escape(renderer, [&] { return setup->offer_retry("Not enough free space for the synthetic image"); }),
        "insufficient-space retry screen permits quitting");
    expect(!with_escape(renderer, [&] { return setup->choose_storage(sandbox / "synthetic.iso", {1024}, sandbox); }),
        "storage selection cancels without choosing copy or in-place");
    expect(
        !with_escape(renderer, [&] { return setup->choose_storage(sandbox / "synthetic.iso", {1ULL << 60}, sandbox); }),
        "storage selection handles insufficient capacity and cancels");
    const auto previous_folder = settings::current().last_folder;
    settings::current().last_folder = "/";
    expect(!with_escape(renderer, [&] { return setup->choose_image(); }),
        "image browser at filesystem root cancels without selecting a disc");
    settings::current().last_folder = previous_folder;
    std::atomic<int> stages{};
    setup->run_task("Synthetic preparation", [&] {
        setup->progress("Checking", 0, 0);
        ++stages;
        SDL_Delay(70);
        setup->progress("Copying", 500'000, 2'000'000);
        ++stages;
        SDL_Delay(70);
        setup->progress("Finishing", 1, 2);
        ++stages;
        SDL_Delay(70);
    });
    expect(stages == 3, "progress work completes all stages exactly once");
    bool rethrown{};
    try {
        setup->run_task("Synthetic failing task", [] {
            SDL_Delay(70);
            throw install::InstallError("synthetic worker failure");
        });
    } catch (const install::InstallError &error) {
        rethrown = std::string(error.what()) == "synthetic worker failure";
    }
    expect(rethrown, "worker exception reaches installer caller unchanged");
    bool cancelled{};
    with_escape(renderer, [&] {
        try {
            setup->run_task("Synthetic cancellable task", [&] {
                // Two seconds maximum even if cancellation regresses.
                for (int step = 0; step < 40; ++step) {
                    setup->progress("Bounded synthetic work", step, 40);
                    SDL_Delay(50);
                }
            });
        } catch (const install::InstallCancelled &) {
            cancelled = true;
        }
        return 0;
    });
    expect(cancelled, "back requests cancellation and progress throws InstallCancelled");
    expect(with_escape(renderer, [&] { return ui::show_problem("Synthetic problem", "Public fixture", false); }) ==
            ui::ProblemAnswer::Quit,
        "plain problem back chooses quit");
    expect(with_escape(renderer, [&] { return ui::show_problem("Synthetic problem", "Public fixture", true); }) ==
            ui::ProblemAnswer::Quit,
        "setup problem back chooses quit without requesting setup");
    expect(with_escape(
               renderer, [&] { return ui::ask_choice("Synthetic choice", "Public fixture", "First", "Second"); }) ==
            ui::ChoiceAnswer::Closed,
        "choice back reports closed instead of selecting an option");
    int wrapper_calls{};
    expect(ui::run_with_progress("Public work",
               [&](const ui::ReportProgress &progress) {
                   progress("Public stage", 1, 2);
                   ++wrapper_calls;
                   SDL_Delay(70);
               }) &&
            wrapper_calls == 1,
        "public progress wrapper invokes worker exactly once");
    bool wrapper_error{};
    try {
        ui::run_with_progress(
            "Public failure", [](const ui::ReportProgress &) { throw install::InstallError("public worker error"); });
    } catch (const install::InstallError &error) {
        wrapper_error = std::string(error.what()) == "public worker error";
    }
    expect(wrapper_error, "public progress wrapper preserves failure and restores interaction mode");
    renderer.pump_events();
    layer.set_interactive(false);
}

void menu_touch_widget_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    expect(std::abs(ui::menu_touch_scale(3.f, 1.f, 1224.f) - 1.53f) < .001f,
        "phone touch sizes are bounded by usable height instead of raw display DPI");
    expect(ui::menu_touch_scale(2.f, 2.f, 900.f) == 1.f,
        "logical high-DPI windows do not apply framebuffer density twice");
    expect(ui::menu_touch_scale(1.f, 1.f, 544.f) == 1.f && ui::menu_touch_scale(4.f, 1.f, 800.f) == 1.f &&
            ui::menu_touch_scale(4.f, 1.f, 1600.f) == 2.f && ui::menu_touch_scale(20.f, 1.f, 4000.f) == 4.f,
        "touch geometry keeps desktop minimums and bounded scaling across viewport sizes");
    for (const float invalid :
        {0.f, -1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        expect(ui::menu_touch_scale(invalid, 1.f, 1224.f) == 1.f && ui::menu_touch_scale(1.f, invalid, 1224.f) == 1.f &&
                ui::menu_touch_scale(3.f, 1.f, invalid) == 1.f,
            "invalid scale and viewport observations retain finite minimum touch geometry");
    }
    auto &layer = ui::Layer::get();
    auto &io = ImGui::GetIO();
    const auto flags = io.ConfigFlags;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    renderer.pump_events();
    IsolatedTouchPointer isolate;
    ScriptedUiMouse mouse(renderer.window());
    layer.set_interactive(true);
    ui::enable_context_help(true);
    int value = 40, activations = 0;
    bool reset_scroll = false;
    ImRect slider_rect;
    ImGuiWindow *content{};
    auto frame = [&] {
        mouse.prepare_frame();
        layer.begin_frame();
        io.DeltaTime = 1.f / 60.f;
        ImGui::SetNextWindowPos({10, 10}, ImGuiCond_Always);
        // Keep both ends of the slider visible even in the initial 480x272 viewport.
        ImGui::SetNextWindowSize(
            {std::min(640.f, io.DisplaySize.x - 20.f), std::min(490.f, io.DisplaySize.y - 20.f)}, ImGuiCond_Always);
        ImGui::Begin("##touch-widget-improvements", nullptr, ImGuiWindowFlags_NoDecoration);
        ui::begin_content(true);
        content = ImGui::GetCurrentWindow();
        if (reset_scroll) {
            ui::stop_scroll_motion();
            ImGui::SetScrollY(0);
        }
        const auto at = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ui::slider_row("Touch Volume", value, 0, 100, 5, "%d%%", {false, {}, "Public volume help."});
        slider_rect = {at, {at.x + width, at.y + std::max(layer.font_size() * 1.9f, layer.touch_target())}};
        for (int i = 0; i < 16; ++i) {
            const auto label = "Public row " + std::to_string(i);
            if (ui::button_row(label.c_str())) ++activations;
        }
        ui::begin_footer();
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto settle = [&] {
        for (int i = 0; i < 16; ++i) {
            frame();
            if (GImGui->InputEventsQueue.empty()) break;
        }
        frame();
    };
    SDL_Event touch{};
    touch.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    touch.button.windowID = SDL_GetWindowID(renderer.window());
    touch.button.which = SDL_TOUCH_MOUSEID;
    touch.button.button = SDL_BUTTON_LEFT;
    touch.button.down = true;
    touch.button.x = touch.button.y = -100;
    SDL_PushEvent(&touch);
    touch.type = SDL_EVENT_MOUSE_BUTTON_UP;
    touch.button.down = false;
    SDL_PushEvent(&touch);
    renderer.pump_events();
    settle();
    expect(layer.comfortable() && ImGui::GetStyle().ScrollbarSize >= 20.f &&
            slider_rect.GetHeight() >= layer.touch_target(),
        "touch uses larger rows and a visible scrollbar with a substantial minimum thumb");
    auto point = [&](ImVec2 at) {
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        io.AddMousePosEvent(at.x, at.y);
        settle();
    };
    auto press = [&](bool down) {
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        io.AddMouseButtonEvent(0, down);
        settle();
    };
    const auto target = [&] { return ImVec2{slider_rect.Max.x - layer.font_size() * 7.f, slider_rect.GetCenter().y}; };
    const auto expect_gesture = [&](bool ok, const char *what) {
        if (!ok) {
            std::cerr << "Touch fixture: value=" << value << ", scroll=" << (content ? content->Scroll.y : -1.f)
                      << ", mouse=" << io.MousePos.x << ',' << io.MousePos.y << ", down=" << io.MouseDown[0]
                      << ", source=" << io.MouseSource << ", focus_lost=" << io.AppFocusLost
                      << ", queued=" << GImGui->InputEventsQueue.Size
                      << ", hovered=" << (GImGui->HoveredWindow ? GImGui->HoveredWindow->Name : "none")
                      << ", active=" << GImGui->ActiveId << ", slider=" << slider_rect.Min.x << ',' << slider_rect.Min.y
                      << '-' << slider_rect.Max.x << ',' << slider_rect.Max.y << '\n';
        }
        expect(ok, what);
    };
    ImVec2 at = target();
    point(at);
    expect(GImGui->HoveredWindow == content && content->InnerClipRect.Contains(at),
        "vertical slider gesture starts on the visible content");
    press(true);
    expect(value == 40, "a touch press waits for gesture direction before editing the slider");
    point({at.x, at.y - 80});
    expect_gesture(value == 40 && content && content->Scroll.y > 0.f,
        "vertical swipe starting on a slider scrolls without changing its value");
    press(false);
    const float released = content ? content->Scroll.y : 0;
    for (int i = 0; i < 8; ++i) frame();
    expect(content && content->Scroll.y >= released && content->Scroll.y <= content->ScrollMax.y && activations == 0,
        "released touch scrolling remains bounded and never activates crossed rows");
    for (int i = 0; i < 100; ++i) frame();
    const float stopped = content ? content->Scroll.y : 0;
    for (int i = 0; i < 8; ++i) frame();
    expect(content && std::abs(content->Scroll.y - stopped) < 1.f, "scroll momentum settles without a permanent loop");
    reset_scroll = true;
    frame();
    frame();
    reset_scroll = false;
    at = target();
    point(at);
    expect(GImGui->HoveredWindow == content && content->InnerClipRect.Contains({at.x + 75, at.y}),
        "horizontal slider gesture starts on the content and ends inside it");
    press(true);
    point({at.x + 75, at.y});
    expect_gesture(value > 40 && content && content->Scroll.y == 0.f,
        "horizontal touch movement edits a slider while keeping vertical scroll stationary");
    press(false);
    const int horizontal = value;
    for (int i = 0; i < 8; ++i) frame();
    expect(value == horizontal, "a released slider has no delayed value changes");
    expect(ui::setting_help_width({false, {}, "Public volume help."}) == 0.f && !ui::context_help_open(),
        "ordinary described settings reserve no information button or empty right column");
    const auto scrollbar = ImGui::GetStyle().ScrollbarSize;
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = SDL_GetWindowID(renderer.window());
    key.key.scancode = SDL_SCANCODE_F10;
    key.key.key = SDLK_F10;
    key.key.down = true;
    SDL_PushEvent(&key);
    key.type = SDL_EVENT_KEY_UP;
    key.key.down = false;
    SDL_PushEvent(&key);
    renderer.pump_events();
    settle();
    expect(layer.comfortable() && ImGui::GetStyle().ScrollbarSize == scrollbar,
        "switching back to keyboard hints does not resize an open touch interface");
    ui::enable_context_help(false);
    layer.set_interactive(false);
    io.ConfigFlags = flags;
}

void menu_navigation_improvements_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    auto &io = ImGui::GetIO();
    const auto flags = io.ConfigFlags;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    int old_width{}, old_height{};
    SDL_GetWindowSize(renderer.window(), &old_width, &old_height);
    SDL_SetWindowSize(renderer.window(), 1280, 720);
    renderer.pump_events();
    IsolatedTouchPointer isolate;
    ScriptedUiMouse mouse(renderer.window());
    ui::open_menu_over_game();
    auto frame = [&] {
        mouse.prepare_frame();
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    auto press_key = [&](ImGuiKey key) {
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
        frame();
    };
    auto content = [&]() -> ImGuiWindow * {
        for (auto *w : GImGui->Windows)
            if (std::string_view(w->Name).find("##menu/content") != std::string_view::npos) return w;
        return nullptr;
    };
    auto focus = [&](const char *label) {
        auto *w = content();
        if (!w) return false;
        ImGui::FocusWindow(w);
        ImGui::SetFocusID(w->GetID(label), w);
        frame();
        return GImGui->NavId == w->GetID(label) && GImGui->NavIdIsAlive;
    };
    auto select_page = [&](const char *label) {
        for (int i = 0; i < 8; ++i) {
            if (focus(label)) return true;
            press_key(ImGuiKey_W);
        }
        return false;
    };
    frame();
    frame();
    expect(select_page("Resolution"), "navigation fixture finds the Video page by its real setting");
    auto *w = content();
    const float requested = w ? std::min(100.f, w->ScrollMax.y * .4f) : 0.f;
    if (w) ImGui::SetScrollY(w, requested);
    frame();
    frame();
    const float remembered = w ? w->Scroll.y : 0.f;
    press_key(ImGuiKey_W);
    press_key(ImGuiKey_Q);
    frame();
    frame();
    expect(w && remembered > 0.f && std::abs(w->Scroll.y - remembered) < 1.f,
        "returning to a tab restores that tab's own scroll instead of jumping to the top");
    expect(select_page("Master Volume"), "navigation fixture finds the Audio page");
    const auto volume = settings::current().volume;
    press_key(ImGuiKey_F1);
    expect(!ui::context_help_open() && settings::current().volume == volume,
        "ordinary Audio rows do not open a duplicate help dialog");
    expect(select_page("Free Camera"), "navigation fixture finds the sole contextual guide");
    const auto free_camera = settings::current().free_camera;
    press_key(ImGuiKey_F1);
    expect(ui::context_help_open() && settings::current().free_camera == free_camera,
        "Free Camera opens its extended guide without toggling the setting");
    const auto guide_path = sandbox / "free-camera-guide.txt";
    {
        UiTextLog log(guide_path);
        frame();
    }
    std::ifstream guide_file(guide_path);
    const std::string guide{std::istreambuf_iterator<char>(guide_file), std::istreambuf_iterator<char>()};
    for (const auto *label : {"On and Off", "Fly", "Look", "Faster, Slower", "Change Speed", "Photo Mode",
             "Step One Frame", "Back to the Game's Camera", "Screenshot"})
        expect(
            guide.find(label) != std::string::npos, "Free Camera guide contains every former inline control section");
    renderer.capture_window(sandbox / "free-camera-help.bmp");
    frame();
    frame();
    const auto active_tab = [&] {
        for (auto *window : GImGui->Windows)
            if (std::string_view(window->Name).find("##menu/tab_strip") != std::string_view::npos)
                return window->StateStorage.GetInt(window->GetID("previous_tab"), -1);
        return -1;
    };
    press_key(ImGuiKey_W);
    expect(active_tab() == 4, "help blocks the next-tab shortcut");
    press_key(ImGuiKey_Q);
    expect(active_tab() == 4 && ui::context_help_open() && settings::current().free_camera == free_camera,
        "help blocks the previous-tab shortcut and leaves Free Camera unchanged");
    auto *help_window = ImGui::FindWindowByName("Setting Help##context_help");
    expect(help_window && help_window->ScrollMax.y == 0.f,
        "a long Free Camera guide scrolls its body while keeping Close fixed");
    if (help_window) {
        ImGui::FocusWindow(help_window);
        ImGui::SetFocusID(help_window->GetID("Close##help_close"), help_window);
        frame();
        auto button = help_window->NavRectRel[ImGuiNavLayer_Main];
        button.Translate(help_window->Pos);
        expect(button.Max.y <= help_window->InnerRect.Max.y && button.Min.y >= help_window->InnerRect.Min.y,
            "the guide Close button remains inside the modal with overflowing instructions");
        mouse.move(button.GetCenter());
        frame();
        mouse.button(true);
        frame();
        mouse.button(false);
        frame();
        frame();
        expect(!ui::context_help_open() && ui::menu_over_game(), "the guide Close button dismisses only the guide");
    }
    expect(focus("Free Camera"), "the guide returns focus to its setting");
    press_key(ImGuiKey_F1);
    // Back dismisses only help; the menu remains open on its original page.
    layer.request_back();
    frame();
    frame();
    expect(!ui::context_help_open() && ui::menu_over_game() && focus("Free Camera"),
        "Back dismisses the guide without leaving its parent page");
    expect(focus("Free Camera Speed"), "the adjacent speed setting is present");
    press_key(ImGuiKey_F1);
    expect(!ui::context_help_open(), "Free Camera Speed has no duplicate information button");
    const auto inline_path = sandbox / "free-camera-inline.txt";
    settings::current().free_camera = true;
    {
        UiTextLog log(inline_path);
        frame();
    }
    settings::current().free_camera = free_camera;
    std::ifstream inline_file(inline_path);
    const std::string inline_text{std::istreambuf_iterator<char>(inline_file), std::istreambuf_iterator<char>()};
    expect(inline_text.find("W A S D") == std::string::npos && inline_text.find("On and off") == std::string::npos,
        "enabling Free Camera does not duplicate the control guide among the options");
    expect(select_page("Layered Armor"), "navigation fixture finds the QoL page");
    press_key(ImGuiKey_Space);
    frame();
    frame();
    expect(ui::layered_armor_screen_open() && ui::layered_armor_screen_path() == "Layered Armor",
        "Layered Armor exposes a descriptive child-screen path");
    SDL_Event touch{};
    touch.type = SDL_EVENT_FINGER_DOWN;
    touch.tfinger.windowID = SDL_GetWindowID(renderer.window());
    touch.tfinger.touchID = 1;
    touch.tfinger.fingerID = 99;
    touch.tfinger.x = touch.tfinger.y = -1;
    SDL_PushEvent(&touch);
    touch.type = SDL_EVENT_FINGER_UP;
    SDL_PushEvent(&touch);
    renderer.pump_events();
    frame();
    frame();
    renderer.capture_window(sandbox / "menu-child-navigation.bmp");
    frame();
    frame();
    auto *parent = ImGui::FindWindowByName("##menu");
    if (parent) {
        ImGui::FocusWindow(parent);
        ImGui::SetFocusID(parent->GetID("Back##touch_back_menu"), parent);
    }
    frame();
    expect(parent && GImGui->NavId == parent->GetID("Back##touch_back_menu") && GImGui->NavIdIsAlive,
        "a touch submenu presents Back instead of Close Menu");
    if (parent) {
        auto button = parent->NavRectRel[ImGuiNavLayer_Main];
        button.Translate(parent->Pos);
        mouse.move(button.GetCenter());
        frame();
        mouse.button(true);
        frame();
        mouse.button(false);
        frame();
        frame();
    }
    expect(!ui::layered_armor_screen_open() && ui::menu_over_game(),
        "the shared touch Back request returns to QoL without resuming the game");
    renderer.capture_window(sandbox / "menu-navigation-update.bmp");
    frame();
    frame();
    SDL_SetWindowSize(renderer.window(), 2720, 1224);
    // The preceding Back tap used the scripted desktop mouse. Restore a real
    // finger source before asserting the phone-only tab and footer geometry.
    touch.type = SDL_EVENT_FINGER_DOWN;
    expect(SDL_PushEvent(&touch), "phone viewport selects finger input");
    touch.type = SDL_EVENT_FINGER_UP;
    expect(SDL_PushEvent(&touch), "phone viewport releases its finger");
    renderer.pump_events();
    for (int i = 0; i < 4; ++i) frame();
    expect(layer.input_device() == ui::InputDevice::Touch, "phone geometry is measured with touch input active");
    auto *phone_panel = ImGui::FindWindowByName("##menu");
    auto *phone_content = content();
    const ImGuiWindow *phone_tabs{};
    for (const auto *candidate : GImGui->Windows)
        if (std::string_view(candidate->Name).find("##menu/tab_strip") != std::string_view::npos)
            phone_tabs = candidate;
    const float phone_row = std::max(std::round(layer.font_size() * 1.9f), layer.touch_target());
    expect(phone_content && phone_panel && phone_content->Size.y >= phone_row * 5.f &&
            phone_content->Size.y >= phone_panel->Size.y * .5f,
        "landscape phone menu reserves at least five option rows and half the panel for its list");
    expect(phone_tabs && !phone_tabs->ScrollbarX && phone_tabs->ScrollMax.x > 0.f,
        "phone tabs still scroll horizontally with no visible horizontal scrollbar");
    renderer.capture_window(sandbox / "menu-phone-landscape.bmp");
    frame();
    frame();
    SDL_SetWindowSize(renderer.window(), 1280, 720);
    renderer.pump_events();
    for (int i = 0; i < 4; ++i) frame();
    // The header close action resumes directly, including from a child screen.
    expect(focus("Layered Armor"), "Layered Armor parent row is restored after Back");
    press_key(ImGuiKey_Space);
    frame();
    auto *panel = ImGui::FindWindowByName("##menu");
    if (panel) {
        const float side = std::max(layer.font_size() * 1.9f, layer.comfortable() ? layer.touch_target() : 0.f);
        const ImVec2 at{panel->WorkRect.Max.x - side * .5f, panel->WorkRect.Min.y + side * .5f};
        mouse.move(at);
        frame();
        mouse.button(true);
        frame();
        mouse.button(false);
        frame();
        frame();
    }
    expect(!ui::menu_over_game() && !ui::take_quit_request(),
        "header close resumes from a submenu without quitting the game");
    if (ui::menu_over_game()) {
        layer.request_menu_close();
        frame();
    }
    SDL_SetWindowSize(renderer.window(), old_width, old_height);
    renderer.pump_events();
    io.ConfigFlags = flags;
}

void footer_readability_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    auto &io = ImGui::GetIO();
    const auto flags = io.ConfigFlags;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    int old_width{}, old_height{};
    // The previous scenario restores the window asynchronously on X11.
    // Finish that resize before comparing hints at the same font size.
    expect(SDL_SyncWindow(renderer.window()), "the startup hint has a stable window size");
    SDL_GetWindowSize(renderer.window(), &old_width, &old_height);
    IsolatedTouchPointer isolate;
    ScriptedUiMouse mouse(renderer.window());
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = SDL_GetWindowID(renderer.window());
    key.key.key = SDLK_F10;
    key.key.scancode = SDL_SCANCODE_F10;
    key.key.down = true;
    SDL_PushEvent(&key);
    key.type = SDL_EVENT_KEY_UP;
    key.key.down = false;
    SDL_PushEvent(&key);
    renderer.pump_events();
    layer.set_interactive(true);
    const auto startup_hint_width = [&] {
        float width = 0.f;
        for (int i = 0; i < 3; ++i) {
            layer.begin_frame();
            ImGui::Begin("##startup-hint-size", nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
            ui::hints({{ui::Control::Menu, "Settings and pause"}});
            if (i == 2) {
                width = ImGui::GetCurrentWindow()->InnerRect.GetWidth() - 2.f * ImGui::GetStyle().WindowPadding.x;
                const float shortcut =
                    ImGui::CalcTextSize(layer.input_device() == ui::InputDevice::Gamepad ? "L3R3" : "Esc").x;
                expect(width >= shortcut + ImGui::CalcTextSize("Settings and pause").x,
                    "the floating hint fits the complete shortcut and label after auto-sizing");
            }
            ImGui::End();
            layer.end_frame();
            renderer.present_ui(false);
        }
        return width;
    };
    expect(layer.input_device() == ui::InputDevice::Keyboard, "the first startup hint uses the keyboard");
    const float keyboard_width = startup_hint_width();
    const float keyboard_font = layer.font_size();
    SDL_Event pad{};
    pad.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    pad.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTX;
    pad.gaxis.value = 20000;
    SDL_PushEvent(&pad);
    renderer.pump_events();
    expect(layer.input_device() == ui::InputDevice::Gamepad, "the second startup hint uses the gamepad");
    const float gamepad_width = startup_hint_width();
    expect(layer.font_size() == keyboard_font, "both startup hints use the same font size");
    expect(gamepad_width > keyboard_width, "the floating hint grows to fit both gamepad key caps");
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.down = true;
    SDL_PushEvent(&key);
    key.type = SDL_EVENT_KEY_UP;
    key.key.down = false;
    SDL_PushEvent(&key);
    renderer.pump_events();
    const std::string description =
        "This public description is deliberately long. It explains a setting, its limits and what happens when "
        "it changes. The footer must wrap it at a readable size and keep every word accessible without covering "
        "the actions below. Scroll to read this final sentence. END OF PUBLIC DESCRIPTION.";
    ImGuiWindow *footer{}, *panel{};
    ImRect hint_bounds;
    bool publish = true;
    auto frame = [&] {
        mouse.prepare_frame();
        layer.begin_frame();
        io.DeltaTime = 1.f / 60.f;
        ui::begin_panel("##footer-readability", "Footer", "", true);
        panel = ImGui::GetCurrentWindow();
        ui::begin_content();
        ui::button_row("Public Setting");
        if (publish) layer.set_description(description);
        ui::begin_footer();
        for (auto *window : GImGui->Windows)
            if (std::string_view(window->Name).find("##footer-readability/footer_description") !=
                std::string_view::npos)
                footer = window;
        const int first_vertex = panel->DrawList->VtxBuffer.Size;
        ui::hints({{ui::Control::Confirm, "Select"}, {ui::Control::Change, "Change"}, {ui::Control::Back, "Back"},
            {ui::Control::Tabs, "Section"}, {ui::Control::Menu, "Resume"}});
        hint_bounds = ImRect{ImVec2{FLT_MAX, FLT_MAX}, ImVec2{-FLT_MAX, -FLT_MAX}};
        for (int i = first_vertex; i < panel->DrawList->VtxBuffer.Size; ++i)
            hint_bounds.Add(panel->DrawList->VtxBuffer[i].pos);
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    for (const auto size : {ImVec2{480, 272}, ImVec2{360, 800}, ImVec2{1280, 720}}) {
        SDL_SetWindowSize(renderer.window(), static_cast<int>(size.x), static_cast<int>(size.y));
        renderer.pump_events();
        for (int i = 0; i < 5; ++i) frame();
        expect(footer && panel && hint_bounds.Min.x >= panel->InnerRect.Min.x - 1.f &&
                hint_bounds.Max.x <= panel->InnerRect.Max.x + 1.f &&
                hint_bounds.Min.y >= footer->Pos.y + footer->Size.y - 1.f &&
                hint_bounds.Max.y <= panel->InnerRect.Max.y + 1.f && panel->ScrollMax.y == 0.f,
            "wrapped hint groups stay inside the panel and below the description in short, portrait and wide windows");
        if (size.x == 360) {
            expect(footer && footer->ScrollMax.y > 0.f, "a long description has real scrolling in a narrow footer");
            if (footer) {
                mouse.move(footer->InnerRect.GetCenter());
                frame();
                frame();
                ImGui::FocusWindow(footer);
                expect(GImGui->NavWindow == footer, "reading a description focuses its window without an item ID");
                publish = false;
                io.AddMouseWheelEvent(0.f, -1.f);
                frame();
                frame();
                expect(footer->Scroll.y > 0.f && footer->ContentSize.y > footer->InnerRect.GetHeight(),
                    "mouse scrolling keeps the complete description accessible while reading it");
                publish = true;
            }
            renderer.capture_window(sandbox / "footer-portrait.bmp");
            frame();
            frame();
        }
        if (size.x == 1280) {
            renderer.capture_window(sandbox / "footer-wide.bmp");
            frame();
            frame();
        }
    }
    layer.set_interactive(false);
    SDL_SetWindowSize(renderer.window(), old_width, old_height);
    renderer.pump_events();
    io.ConfigFlags = flags;
}

void tab_drag_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    ScriptedUiMouse mouse(renderer.window());
    int selected = 0;
    ImGuiWindow *strip{};
    auto frame = [&] {
        mouse.prepare_frame();
        layer.begin_frame();
        ui::begin_panel("##drag-tabs", "Tabs", "", true);
        const char *labels[] = {"Video", "Audio", "Controls", "Network", "QoL", "Mods", "System"};
        ui::tab_bar(labels, 7, selected);
        for (auto *window : ImGui::GetCurrentContext()->Windows)
            if (std::string_view(window->Name).find("##drag-tabs/tab_strip") != std::string_view::npos) strip = window;
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto &io = ImGui::GetIO();
    for (const auto source : {ImGuiMouseSource_Mouse, ImGuiMouseSource_TouchScreen}) {
        frame();
        frame();
        expect(strip && strip->ScrollMax.x > 0, "tab drag fixture overflows");
        if (!strip) break;
        ImGui::SetScrollX(strip, 0);
        frame();
        const ImVec2 point{strip->Pos.x + strip->Size.x * 0.65f, strip->Pos.y + ImGui::GetFontSize() * 0.7f};
        io.AddMouseSourceEvent(source);
        io.AddMousePosEvent(point.x, point.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(point.x - 80, point.y);
        frame();
        frame();
        const float dragged = strip->Scroll.x;
        expect(dragged > 0, "dragging a tab scrolls the strip with mouse or touch");
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
        expect(
            selected == 0 && strip->Scroll.x == dragged, "drag release neither selects a tab nor snaps scrolling back");
    }
    selected = 6;
    frame();
    frame();
    expect(strip && strip->Scroll.x > 0, "selection changes still reveal the last tab");
    selected = 0;
    frame();
    frame();
    int old_width{}, old_height{};
    SDL_GetWindowSize(renderer.window(), &old_width, &old_height);
    SDL_SetWindowSize(renderer.window(), 1600, 900);
    renderer.pump_events();
    for (const auto device : {ui::InputDevice::Keyboard, ui::InputDevice::Touch}) {
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = SDL_GetWindowID(renderer.window());
        event.button.which = device == ui::InputDevice::Touch ? SDL_TOUCH_MOUSEID : gpu::kScriptedMouse;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.down = true;
        event.button.x = event.button.y = -100.f;
        SDL_PushEvent(&event);
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.down = false;
        SDL_PushEvent(&event);
        renderer.pump_events();
        frame();
        frame();
        frame();
        const auto *panel = ImGui::FindWindowByName("##drag-tabs");
        expect(layer.input_device() == device, "compact menu fixture selects physical and touch input");
        const float margin = std::round(std::min(io.DisplaySize.x, io.DisplaySize.y) * .03f);
        const float expected_width = std::min(io.DisplaySize.x - 2.f * margin, layer.font_size() * 46.f);
        expect(panel && std::abs(panel->Size.x - expected_width) <= 1.f &&
                std::abs(panel->Pos.x + panel->Size.x * .5f - io.DisplaySize.x * .5f) <= 1.f,
            "wide mouse and touch menus retain the centered width limit instead of filling the screen");
        expect(strip && strip->ScrollMax.x > 0.f,
            "seven tabs retain their original scrollable layout in wide mouse and touch menus");
        expect(strip && (device == ui::InputDevice::Touch ? !strip->ScrollbarX : strip->ScrollbarX),
            "touch tabs reclaim scrollbar height while physical input retains its scrollbar");
        if (panel && strip) {
            const float arrow =
                device == ui::InputDevice::Touch ? std::max(layer.font_size() * 1.9f, layer.touch_target()) : 0.f;
            const float cap_space = strip->Pos.x - panel->WorkRect.Min.x;
            expect(device != ui::InputDevice::Touch || std::abs(cap_space - arrow) < 1.f,
                "touch swipe arrows occupy the space beside the tab strip");
            if (device == ui::InputDevice::Touch) {
                const ImVec2 at{strip->Pos.x + strip->Size.x + arrow * .5f, strip->Pos.y + arrow * .5f};
                mouse.move(at);
                frame();
                mouse.button(true);
                frame();
                mouse.button(false);
                frame();
                frame();
                expect(strip->Scroll.x > 0.f && selected == 0,
                    "touch next arrow scrolls the tabs without selecting another section");
            }
        }
        renderer.capture_window(
            sandbox / (device == ui::InputDevice::Touch ? "compact-tabs-touch.bmp" : "compact-tabs-keyboard.bmp"));
        frame();
        frame();
        selected = 6;
        frame();
        frame();
        expect(strip && strip->Scroll.x > 0.f, "compact tabs still reveal the selected last section");
        selected = 0;
        frame();
        frame();
    }
    SDL_SetWindowSize(renderer.window(), old_width, old_height);
    renderer.pump_events();
    io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
    layer.set_interactive(false);
}

void touch_menu_footer_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    auto &io = ImGui::GetIO();
    const auto flags = io.ConfigFlags;
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    ScriptedUiMouse mouse(renderer.window());
    auto event = [&](SDL_Event input) {
        expect(SDL_PushEvent(&input), "touch footer input event queues");
        renderer.pump_events();
    };
    auto keyboard = [&] {
        SDL_Event input{};
        input.type = SDL_EVENT_KEY_DOWN;
        input.key.windowID = SDL_GetWindowID(renderer.window());
        input.key.scancode = SDL_SCANCODE_F10;
        input.key.key = SDLK_F10;
        input.key.down = true;
        event(input);
        input.type = SDL_EVENT_KEY_UP;
        input.key.down = false;
        event(input);
    };
    auto touch = [&] {
        SDL_Event input{};
        input.type = SDL_EVENT_FINGER_DOWN;
        input.tfinger.windowID = SDL_GetWindowID(renderer.window());
        input.tfinger.touchID = 1;
        input.tfinger.fingerID = 90;
        input.tfinger.x = 0.5f;
        input.tfinger.y = 0.05f;
        event(input);
        input.type = SDL_EVENT_FINGER_UP;
        event(input);
    };
    bool focus_close = true;
    auto frame = [&] {
        mouse.prepare_frame();
        if (focus_close && ui::menu_over_game())
            if (auto *window = ImGui::FindWindowByName("##menu")) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID("Close Menu##touch_close_menu"), window);
            }
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    auto footer = [&] {
        auto *window = ImGui::FindWindowByName("##menu");
        return window && GImGui->NavId == window->GetID("Close Menu##touch_close_menu") && GImGui->NavIdIsAlive;
    };
    auto touch_tabs = [&] {
        auto *window = ImGui::FindWindowByName("##menu");
        const ImGuiWindow *strip{};
        for (const auto *candidate : GImGui->Windows)
            if (std::string_view(candidate->Name).find("##menu/tab_strip") != std::string_view::npos) strip = candidate;
        if (!window || !strip) return false;
        const float arrow = layer.input_device() == ui::InputDevice::Touch && strip->ScrollMax.x > 0.f
            ? std::max(layer.font_size() * 1.9f, layer.comfortable() ? layer.touch_target() : 0.f)
            : 0.f;
        return layer.input_device() == ui::InputDevice::Touch &&
            std::abs(strip->Pos.x - window->WorkRect.Min.x - arrow) < 1.0f &&
            std::abs(strip->Size.x - window->WorkRect.GetWidth() + arrow * 2.f) < 1.0f;
    };
    keyboard();
    ui::open_menu_over_game();
    frame();
    frame();
    expect(layer.input_device() == ui::InputDevice::Keyboard && !footer() && !touch_tabs(),
        "keyboard menu retains its ordinary footer without a touch close button");
    touch();
    frame();
    frame();
    expect(layer.input_device() == ui::InputDevice::Touch && footer() && touch_tabs(),
        "SDL fingers replace footer hints with Close Menu and remove the tab key caps");
    auto *window = ImGui::FindWindowByName("##menu");
    ImRect button = window ? window->NavRectRel[ImGuiNavLayer_Main] : ImRect{};
    if (window) button.Translate(window->Pos);
    expect(window && button.GetCenter().x > window->Pos.x + window->Size.x * 0.75f &&
            button.Max.x <= window->InnerRect.Max.x && button.Max.y <= window->InnerRect.Max.y &&
            button.GetHeight() >= layer.font_size() * 2.0f,
        "touch close button fits at the bottom right with a full touch-sized hit area");
    renderer.capture_window(sandbox / "touch-menu-footer.bmp");
    for (int i = 0; i < 3 && renderer.window_capture_pending(); ++i) frame();
    expect(std::filesystem::is_regular_file(sandbox / "touch-menu-footer.bmp"),
        "touch menu footer is captured from the actual Vulkan window");
    SDL_Event pointer{};
    pointer.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    pointer.button.windowID = SDL_GetWindowID(renderer.window());
    pointer.button.which = gpu::kScriptedMouse;
    pointer.button.button = SDL_BUTTON_LEFT;
    pointer.button.down = true;
    pointer.button.x = window ? window->Pos.x + 8 : 8;
    pointer.button.y = window ? window->Pos.y + 8 : 8;
    event(pointer);
    pointer.type = SDL_EVENT_MOUSE_BUTTON_UP;
    pointer.button.down = false;
    event(pointer);
    frame();
    frame();
    expect(layer.input_device() == ui::InputDevice::Keyboard && !footer() && !touch_tabs(),
        "a real mouse press restores keyboard/mouse hints");
    touch();
    frame();
    frame();
    keyboard();
    frame();
    frame();
    expect(layer.input_device() == ui::InputDevice::Keyboard && !footer() && !touch_tabs(),
        "a keyboard press restores keyboard hints after touch");
    touch();
    frame();
    frame();
    SDL_Event pad{};
    pad.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    pad.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTX;
    pad.gaxis.value = 20000;
    event(pad);
    frame();
    frame();
    expect(layer.input_device() == ui::InputDevice::Gamepad && !footer() && !touch_tabs(),
        "gamepad navigation restores gamepad hints after touch");
    touch();
    frame();
    frame();
    auto point = [&](ImVec2 at) {
        SDL_Event motion{};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.windowID = SDL_GetWindowID(renderer.window());
        motion.motion.which = SDL_TOUCH_MOUSEID;
        motion.motion.x = at.x;
        motion.motion.y = at.y;
        event(motion);
    };
    auto press = [&](bool down, ImVec2 at) {
        SDL_Event input{};
        input.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        input.button.windowID = SDL_GetWindowID(renderer.window());
        input.button.which = SDL_TOUCH_MOUSEID;
        input.button.button = SDL_BUTTON_LEFT;
        input.button.down = down;
        input.button.x = at.x;
        input.button.y = at.y;
        event(input);
    };
    auto consume = [&] {
        for (unsigned settle = 0; settle < 16; ++settle) {
            frame();
            if (GImGui->InputEventsQueue.empty()) return;
        }
        expect(false, "touch footer input settles within sixteen frames");
    };
    ImRect current_button = window ? window->NavRectRel[ImGuiNavLayer_Main] : ImRect{};
    if (window) current_button.Translate(window->Pos);
    const ImVec2 centre = current_button.GetCenter();
    const ImVec2 outside{centre.x - 200, centre.y};
    point(centre);
    consume();
    press(true, centre);
    consume();
    expect(window && GImGui->ActiveId == window->GetID("Close Menu##touch_close_menu"),
        "the actual touch close button owns the drag's initial press");
    point(outside);
    consume();
    press(false, outside);
    consume();
    expect(ui::menu_over_game() && layer.input_device() == ui::InputDevice::Touch,
        "dragging off the touch button cancels closing and emulated mouse input retains touch mode");
    point(centre);
    consume();
    press(true, centre);
    consume();
    expect(window && GImGui->ActiveId == window->GetID("Close Menu##touch_close_menu"),
        "the actual touch close button owns the tap's press");
    press(false, centre);
    consume();
    expect(!ui::menu_over_game() && !ui::take_quit_request(),
        "a touch tap closes the menu and resumes the game without quitting");
    keyboard();
    // Later pointer fixtures inject ordinary mouse positions/buttons directly.
    // Finish the touch source change and pending key releases before they run.
    io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
    io.AddMousePosEvent(-100, -100);
    for (unsigned settle = 0; settle < 16; ++settle) {
        mouse.prepare_frame();
        layer.begin_frame();
        layer.end_frame();
        renderer.present_ui(false);
        if (GImGui->InputEventsQueue.empty()) break;
    }
    expect(io.MouseSource == ImGuiMouseSource_Mouse && GImGui->InputEventsQueue.empty(),
        "touch footer fixture restores ordinary mouse input and drains key releases");
    io.ConfigFlags = flags;
    focus_close = false;
    ui::open_menu_over_game();
    frame();
    frame();
    auto selected_tab = [&] {
        for (auto *candidate : GImGui->Windows)
            if (std::string_view(candidate->Name).find("##menu/tab_strip") != std::string_view::npos)
                return candidate->StateStorage.GetInt(candidate->GetID("previous_tab"), -1);
        return -1;
    };
    const int before = selected_tab();
    io.AddKeyEvent(ImGuiKey_W, true);
    consume();
    io.AddKeyEvent(ImGuiKey_W, false);
    consume();
    expect(ui::menu_over_game() && !footer() && !touch_tabs() && selected_tab() == (before + 1) % 7,
        "reopening after a touch close restores keyboard tab navigation and ordinary hints");
    SDL_Event escape{};
    escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.windowID = SDL_GetWindowID(renderer.window());
    escape.key.scancode = SDL_SCANCODE_ESCAPE;
    escape.key.key = SDLK_ESCAPE;
    escape.key.down = true;
    event(escape);
    escape.type = SDL_EVENT_KEY_UP;
    escape.key.down = false;
    event(escape);
    SDL_Delay(120);
    frame();
    frame();
    expect(!ui::menu_over_game(), "keyboard Escape still closes a menu reopened after touch");
}

void menu_contracts(gpu::VulkanRenderer &renderer, psprecomp::Runtime &runtime, bool camera_overrides = false) {
    // These contracts navigate with keys and virtual pads; unrelated desktop cursor motion must not steal focus.
    auto &menu_io = ImGui::GetIO();
    const auto saved_config_flags = menu_io.ConfigFlags;
    menu_io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    const auto volume = settings::current().volume;
    ui::open_menu_over_game();
    expect(ui::menu_over_game(), "menu opens over game");
    ScriptedUiMouse mouse(renderer.window());
    auto frame = [&]() {
        // NoMouse disables interaction, but cursor events still delay trickled keyboard/text input.
        mouse.prepare_frame();
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    const auto consume_input = [&]() {
        for (unsigned pending_frame = 0; pending_frame < 16; ++pending_frame) {
            frame();
            if (ImGui::GetCurrentContext()->InputEventsQueue.empty()) return;
        }
        expect(false, "scripted menu input is consumed within sixteen frames");
    };
    frame();
    frame();
    auto find_tab_strip = []() -> ImGuiWindow * {
        for (auto *window : ImGui::GetCurrentContext()->Windows) {
            if (std::string_view(window->Name).find("##menu/tab_strip") != std::string_view::npos) return window;
        }
        return nullptr;
    };
    auto *tab_strip = find_tab_strip();
    expect(tab_strip && tab_strip->ScrollMax.x > 0.0f, "seven menu tabs overflow into a horizontally scrollable strip");
    for (int tab = 0; tab < 7; ++tab) {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
        frame();
        expect(ui::menu_over_game() && !ui::take_quit_request(),
            "visiting each page retains menu without requesting quit");
        if (tab == 5) {
            tab_strip = find_tab_strip();
            expect(
                tab_strip && tab_strip->Scroll.x > 0.0f, "keyboard navigation scrolls the selected last tab into view");
        }
    }
    expect(settings::current().volume == volume, "rendering all settings pages leaves volume unchanged");
    auto change_video = [&](const char *label, ImGuiKey key) {
        auto focus = [&]() {
            for (auto *window : ImGui::GetCurrentContext()->Windows) {
                if (std::string(window->Name).find("##menu/content") == std::string::npos) continue;
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(label), window);
                ImGui::SetNavCursorVisible(true);
                ImGui::SetScrollY(window, 0);
            }
        };
        focus();
        frame();
        focus();
        frame();
        focus();
        ImGui::GetIO().AddKeyEvent(key, true);
        frame();
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    auto activate_confirmation = [&](const char *label) {
        auto focus_cancel = [&] {
            for (auto *window : ImGui::GetCurrentContext()->Windows) {
                if (std::string(window->Name) != "##confirm") continue;
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(label), window);
                ImGui::SetNavCursorVisible(true);
            }
        };
        focus_cancel();
        frame();
        focus_cancel();
        frame();
        focus_cancel();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        frame();
    };
    if (camera_overrides) {
        for (int tab = 0; tab < 4; ++tab) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
            frame();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
            frame();
        }
        settings::current().fast_loading = false;
        change_video("Restore QoL Defaults", ImGuiKey_Space);
        expect(settings::current().fast_loading == settings::defaults().fast_loading &&
                settings::current().free_camera && settings::current().free_camera_speed == 777 &&
                !settings::current().free_camera_hide_hud,
            "QoL reset applies defaults while preserving startup camera environment overrides");
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        frame();
        menu_io.ConfigFlags = saved_config_flags;
        return;
    }
    const auto initial_sharp_screen = settings::current().sharp_screen;
    const auto initial_sharp_textures = settings::current().sharp_textures;
    const auto initial_aspect = settings::current().aspect;
    change_video("Scaling Filter", ImGuiKey_RightArrow);
    expect(settings::current().sharp_screen != initial_sharp_screen, "video menu changes actual scaling filter");
    change_video("Scaling Filter", ImGuiKey_LeftArrow);
    expect(settings::current().sharp_screen == initial_sharp_screen, "scaling filter round trip restores setting");
    change_video("Texture Filter", ImGuiKey_RightArrow);
    expect(settings::current().sharp_textures != initial_sharp_textures, "video menu changes actual texture filter");
    change_video("Texture Filter", ImGuiKey_LeftArrow);
    expect(settings::current().sharp_textures == initial_sharp_textures, "texture filter round trip restores setting");
    change_video("Aspect Ratio", ImGuiKey_RightArrow);
    expect(settings::current().aspect != initial_aspect, "video menu cycles renderer aspect ratio");
    change_video("Aspect Ratio", ImGuiKey_LeftArrow);
    expect(settings::current().aspect == initial_aspect, "aspect ratio round trip restores renderer setting");
    auto cycle_setting = [&](const char *label, auto field, bool toggle = false) {
        const auto original = settings::current().*field;
        change_video(label, toggle ? ImGuiKey_Space : ImGuiKey_RightArrow);
        expect(
            settings::current().*field != original, (std::string(label) + " menu advances its selected mode").c_str());
        change_video(label, toggle ? ImGuiKey_Space : ImGuiKey_LeftArrow);
        expect(
            settings::current().*field == original, (std::string(label) + " menu restores its selected mode").c_str());
    };
    cycle_setting("UI Textures", &settings::Settings::ui_textures);
    cycle_setting("Game Speed", &settings::Settings::unthrottled);
    cycle_setting("Performance Overlay", &settings::Settings::perf);
    const auto initial_perf = settings::current().perf;
    for (int step = 1; step <= 6; ++step) {
        change_video("Performance Overlay", ImGuiKey_RightArrow);
        expect(static_cast<int>(settings::current().perf) == (static_cast<int>(initial_perf) + step) % 6,
            "Performance Overlay cycles through all six modes, including both compact modes");
    }
    const auto restart_notice_visible = [] {
        const auto *modal = ImGui::GetTopMostPopupModal();
        return modal && std::string_view(modal->Name) == "##confirm";
    };
    const auto dismiss_restart_notice = [&](bool back) {
        expect(restart_notice_visible(), "changing a GPU option opens a modal restart reminder");
        ImGui::GetCurrentContext()->Time += 10.0;
        frame();
        expect(restart_notice_visible(), "the reminder stays open until dismissed");
        if (back) {
            ui::Layer::get().request_back();
            frame();
        } else {
            activate_confirmation("OK");
        }
        expect(!restart_notice_visible() && ui::menu_over_game() && !ui::take_quit_request(),
            "dismissing the reminder returns to the menu without quitting");
    };
    expect(!restart_notice_visible(), "ordinary video settings do not request a restart");
    const auto active_compat = renderer.gpu_compat_status();
    const auto compat_text_path = install::user_data_directory() / "gpu-compat-menu.txt";
    {
        UiTextLog log(compat_text_path);
        if (settings::overridden_by("video.gpu_compat")) {
            const auto locked_compat = settings::current().gpu_compat;
            change_video("GPU Compatibility", ImGuiKey_RightArrow);
            expect(settings::current().gpu_compat == locked_compat,
                "explicit compatibility environment override locks its menu selector");
        } else {
            const auto original = settings::current().gpu_compat;
            change_video("GPU Compatibility", ImGuiKey_RightArrow);
            dismiss_restart_notice(false);
            expect(settings::current().gpu_compat != original, "OK keeps the selected GPU compatibility mode");
            change_video("GPU Compatibility", ImGuiKey_LeftArrow);
            dismiss_restart_notice(true);
            expect(settings::current().gpu_compat == original, "Back keeps the restored GPU compatibility mode");
        }
    }
    std::ifstream compat_text_input(compat_text_path);
    const std::string compat_text{std::istreambuf_iterator<char>(compat_text_input), std::istreambuf_iterator<char>()};
    // Custom row captions use DrawList::AddText rather than ImGui text logging.
    // The mode changes exercise the row ID. Log the real footer and restart notice.
    const bool compat_editable = !settings::overridden_by("video.gpu_compat");
    expect(!restart_notice_visible() &&
            (compat_text.find("the next time you start Yakumo") != std::string::npos) == compat_editable,
        "only a manual change to GPU Compatibility requests a restart");
    expect(compat_text.find("Changes apply after restarting Yakumo") != std::string::npos &&
            compat_text.find("May lower FPS or cause stuttering") != std::string::npos &&
            compat_text.find("Active now: " + active_compat) != std::string::npos,
        "real GPU compatibility row explains restart, performance cost and the active renderer mode");
    expect(renderer.gpu_compat_status() == active_compat,
        "changing the saved compatibility choice does not change the active renderer before restart");
    const auto original_window_scale = settings::current().window_scale;
    change_video("Window Resolution", ImGuiKey_RightArrow);
    expect(settings::current().window_scale == original_window_scale + 1,
        "window-size selector increases the actual reversible host window scale");
    change_video("Window Resolution", ImGuiKey_LeftArrow);
    expect(settings::current().window_scale == original_window_scale, "window-size selector restores its scale");
    const auto original_pack = settings::current().texture_pack;
    change_video("Texture Pack", ImGuiKey_RightArrow);
    expect(settings::current().texture_pack != original_pack, "video texture-pack row toggles actual pack policy");
    change_video("Texture Pack", ImGuiKey_LeftArrow);
    expect(settings::current().texture_pack == original_pack, "texture-pack policy round trip restores its state");
    if (renderer.supports_present_mode(settings::PresentMode::Immediate) ||
        renderer.supports_present_mode(settings::PresentMode::Mailbox)) {
        const auto original_mode = settings::current().present_mode;
        change_video("Vsync", ImGuiKey_RightArrow);
        expect(settings::current().present_mode != original_mode, "Vsync selector chooses a supported alternative");
        change_video("Vsync", ImGuiKey_LeftArrow);
        expect(settings::current().present_mode == original_mode, "Vsync selector restores FIFO policy");
    }
    const auto original_rate = settings::current().frame_rate;
    change_video("Frame Rate", ImGuiKey_RightArrow);
    expect(settings::current().frame_rate == settings::FrameRate::Fps45,
        "frame-rate menu advances from thirty to forty-five");
    cycle_setting("Lower When Behind", &settings::Settings::frame_rate_auto);
    change_video("Frame Rate", ImGuiKey_LeftArrow);
    expect(settings::current().frame_rate == original_rate, "frame-rate menu restores thirty fps");
    for (int step = 0; step < 5; ++step) change_video("Frame Rate", ImGuiKey_RightArrow);
    expect(settings::current().frame_rate == settings::FrameRate::Display,
        "frame-rate selector reaches actual display-refresh mode");
    change_video("Frame Rate", ImGuiKey_RightArrow);
    expect(settings::current().frame_rate == original_rate, "all six frame-rate choices wrap back to thirty");
    const auto original_resolution = settings::current().internal_scale;
    change_video("Resolution", ImGuiKey_RightArrow);
    expect(settings::current().internal_scale == original_resolution + 1 &&
            renderer.target_size() == std::array<std::uint32_t, 2>{960, 544},
        "resolution menu resizes the actual offscreen target to twice PSP dimensions");
    change_video("Resolution", ImGuiKey_LeftArrow);
    expect(settings::current().internal_scale == original_resolution &&
            renderer.target_size() == std::array<std::uint32_t, 2>{480, 272},
        "resolution menu restores native offscreen target dimensions");
    const auto before_video_reset = settings::current();
    const bool gpu_path = renderer.gpu_interpolation_enabled();
    change_video("GPU Interpolation (Experimental)", ImGuiKey_Space);
    expect(settings::current().gpu_interpolation && !settings::current().async_match &&
            renderer.gpu_interpolation_enabled() == gpu_path,
        "GPU interpolation saves a choice without replacing the running shader");
    dismiss_restart_notice(false);
    change_video("Async Frame Matching (Experimental)", ImGuiKey_Space);
    expect(!restart_notice_visible(), "live frame matching changes do not request a restart");
    expect(settings::current().async_match && renderer.async_match_enabled() == !active_compat.starts_with("On"),
        "async matching takes effect immediately unless compatibility mode is active");
    settings::current().sharp_screen = !settings::defaults().sharp_screen;
    settings::current().sharp_textures = !settings::defaults().sharp_textures;
    settings::current().aspect = settings::Aspect::Stretch;
    settings::current().color_correction = false;
    settings::current().brightness = 100;
    settings::current().anisotropy = 1;
    settings::current().shadows = settings::ShadowQuality::High;
    settings::current().shadow_opacity = 100;
    settings::current().contact_shadows = settings::current().fxaa = false;
    change_video("Color Correction", ImGuiKey_Space);
    change_video("Color Preset", ImGuiKey_RightArrow);
    change_video("Preset Strength", ImGuiKey_LeftArrow);
    expect(
        settings::current().color_preset == settings::ColorPreset::Protan && settings::current().color_strength == 70,
        "color assist exposes a strength slider");
    change_video("Color Preset", ImGuiKey_LeftArrow);
    change_video("Color Preset", ImGuiKey_LeftArrow);
    change_video("Red", ImGuiKey_LeftArrow);
    change_video("Green", ImGuiKey_RightArrow);
    change_video("Blue", ImGuiKey_LeftArrow);
    expect(settings::current().color_preset == settings::ColorPreset::CustomRGB && settings::current().red_gain == 95 &&
            settings::current().green_gain == 105 && settings::current().blue_gain == 95,
        "custom RGB exposes independent gains");
    change_video("Brightness", ImGuiKey_RightArrow);
    change_video("Anisotropic Filtering", ImGuiKey_RightArrow);
    change_video("Contact Shadows", ImGuiKey_Space);
    change_video("FXAA", ImGuiKey_Space);
    expect(settings::current().color_correction && settings::current().brightness == 105 &&
            settings::current().anisotropy == 2 && settings::current().contact_shadows && settings::current().fxaa,
        "display and graphics options update the active settings");
    change_video("Restore Video Defaults", ImGuiKey_Space);
    expect(!restart_notice_visible(), "restoring video defaults does not trigger a manual GPU change notice");
    const auto &video_defaults = settings::defaults();
    const auto &reset_video = settings::current();
    expect(!reset_video.gpu_interpolation && !reset_video.async_match && !renderer.async_match_enabled() &&
            renderer.gpu_interpolation_enabled() == gpu_path,
        "video reset clears both experiments and keeps the loaded shader until restart");
    expect(!reset_video.color_correction && !reset_video.fxaa && !reset_video.contact_shadows &&
            reset_video.brightness == 100 && reset_video.anisotropy == 1 &&
            reset_video.color_preset == settings::ColorPreset::Default && reset_video.color_strength == 75 &&
            reset_video.red_gain == 100 && reset_video.green_gain == 100 && reset_video.blue_gain == 100,
        "video reset restores the original scene filters");
    expect(reset_video.internal_scale == video_defaults.internal_scale &&
            reset_video.window_scale == video_defaults.window_scale &&
            reset_video.fullscreen == video_defaults.fullscreen && reset_video.aspect == video_defaults.aspect &&
            reset_video.sharp_screen == video_defaults.sharp_screen &&
            reset_video.sharp_textures == video_defaults.sharp_textures &&
            reset_video.frame_rate == video_defaults.frame_rate && reset_video.perf == video_defaults.perf,
        "video defaults restore resolution, dimensions, filters, timing and performance settings");
    expect(renderer.target_size() == std::array<std::uint32_t, 2>{960, 544},
        "restoring video defaults applies their real double-resolution target");
    settings::current() = before_video_reset;
    renderer.set_internal_scale(before_video_reset.internal_scale);
    renderer.set_window_scale(before_video_reset.window_scale);
    renderer.set_aspect(before_video_reset.aspect);
    renderer.set_sharp_screen(before_video_reset.sharp_screen);
    renderer.set_sharp_textures(before_video_reset.sharp_textures);
    renderer.set_texture_pack(before_video_reset.texture_pack);
    renderer.set_present_mode(before_video_reset.present_mode);
    renderer.set_frame_rate(before_video_reset.frame_rate);
    renderer.set_frame_rate_auto(before_video_reset.frame_rate_auto);
    renderer.set_perf_overlay(false);
    auto page = [&] {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
        frame();
    };
    auto &sink = audio::AudioSink::instance();
    settings::current().background_mute = true;
    sink.set_window_focused(false);
    expect(sink.output_gain() == 0.0f, "unfocused mute applies before the first audio device opens");
    sink.initialize();
    expect(sink.has_device(), "audio menu has an isolated dummy device");
    expect(sink.output_gain() == 0.0f, "first device initialization preserves initial unfocused mute");
    settings::current().background_mute = false;
    sink.refresh_settings();
    const auto saved_mute = settings::current().mute;
    settings::current().volume = 50;
    settings::current().mute = false;
    page();
    // No game has initialized its sound options in this public fixture yet.
    change_video("BGM Volume", ImGuiKey_RightArrow);
    change_video("SFX Volume", ImGuiKey_RightArrow);
    auto &sound_memory = runtime.memory();
    const std::array<std::uint32_t, 6> sound_slots{
        0x088C637Cu, 0x088C6390u, 0x0896CE50u, 0x08AB3640u, 0x09FBEB8Cu, 0x09FC87D0u};
    std::array<std::uint32_t, 6> saved_sound_words{};
    for (std::size_t i = 0; i < sound_slots.size(); ++i) saved_sound_words[i] = sound_memory.load32(sound_slots[i]);
    sound_memory.store32(0x088C637Cu, 0xAC857D50u);
    sound_memory.store32(0x088C6390u, 0xAC857D54u);
    sound_memory.store32(0x0896CE50u, 0x40E00000u);
    sound_memory.store32(0x08AB3640u, 0x08C00000u);
    sound_memory.store32(0x09FBEB8Cu, 0x09000000u);
    sound_memory.store32(0x09FC87D0u, 0u);
    sound_memory.store8(0x08C5FBD6u, 4u);
    sound_memory.store8(0x08C5FBD7u, 6u);
    sound_memory.store32(0x09827D54u, 4u);
    sound_memory.store32(0x09827D50u, 6u);
    game::attach(runtime);
    change_video("BGM Volume", ImGuiKey_RightArrow);
    expect(sound_memory.load8(0x08C5FBD6u) == 5 && sound_memory.load32(0x09827D54u) == 5 &&
            sound_memory.load8(0x08C5FBD7u) == 6,
        "BGM menu advances the real game option and engine by one level independently of SFX");
    change_video("SFX Volume", ImGuiKey_LeftArrow);
    expect(sound_memory.load8(0x08C5FBD7u) == 5 && sound_memory.load32(0x09827D50u) == 5 &&
            settings::current().volume == 50,
        "SFX menu edits the native effect level independently of master output gain");
    sound_memory.store8(0x08C5FBD6u, 0u);
    change_video("BGM Volume", ImGuiKey_LeftArrow);
    expect(sound_memory.load8(0x08C5FBD6u) == 0, "BGM menu reflects original-game edits and clamps at silence");
    change_video("BGM Volume", ImGuiKey_RightArrow);
    expect(sound_memory.load8(0x08C5FBD6u) == 1, "BGM menu reads changed game state instead of a cached host override");
    change_video("Master Volume", ImGuiKey_RightArrow);
    expect(settings::current().volume == 55, "audio menu volume steps by exactly five percent");
    change_video("Master Volume", ImGuiKey_LeftArrow);
    expect(settings::current().volume == 50, "audio menu volume reverse step restores gain setting");
    change_video("Mute", ImGuiKey_RightArrow);
    expect(settings::current().mute, "audio menu mute enables zero gain");
    change_video("Mute", ImGuiKey_LeftArrow);
    expect(!settings::current().mute, "audio menu mute restores gain without losing volume");
    change_video("Mute in Background", ImGuiKey_RightArrow);
    expect(settings::current().background_mute, "audio menu enables background mute");
    change_video("Mute in Background", ImGuiKey_LeftArrow);
    expect(!settings::current().background_mute, "audio menu disables background mute");
    settings::current().background_mute = true;
    change_video("Restore Audio Defaults", ImGuiKey_Space);
    expect(settings::current().volume == settings::defaults().volume &&
            settings::current().mute == settings::defaults().mute &&
            settings::current().background_mute == settings::defaults().background_mute,
        "audio defaults restore shipped gain and mute state");
    expect(sound_memory.load8(0x08C5FBD6u) == 7 && sound_memory.load8(0x08C5FBD7u) == 7 &&
            sound_memory.load32(0x09827D54u) == 7 && sound_memory.load32(0x09827D50u) == 7,
        "audio defaults restore both native game levels as well as master gain");
    for (std::size_t i = 0; i < sound_slots.size(); ++i) sound_memory.store32(sound_slots[i], saved_sound_words[i]);
    settings::current().volume = volume;
    settings::current().mute = saved_mute;
    page();
    settings::current().background_gamepad = false;
    change_video("Gamepad in Background", ImGuiKey_RightArrow);
    expect(settings::current().background_gamepad, "controls menu enables background gamepad input");
    change_video("Gamepad in Background", ImGuiKey_LeftArrow);
    expect(!settings::current().background_gamepad, "controls menu disables background gamepad input");
    settings::current().background_gamepad = true;
    const auto initial_preset = settings::current().control_preset;
    const auto initial_controls = settings::current().controls;
    const auto initial_user_presets = settings::current().user_presets;
    change_video("Preset", ImGuiKey_RightArrow);
    expect(settings::current().control_preset != initial_preset, "preset selector applies a different shipped layout");
    change_video("Preset", ImGuiKey_LeftArrow);
    expect(settings::current().control_preset == initial_preset && settings::current().controls == initial_controls,
        "preset selector round trip restores the original bindings");
    change_video("Save as a New Preset", ImGuiKey_Space);
    auto custom_preset = settings::current().control_preset;
    expect(!custom_preset.shipped && settings::current().user_presets.size() == initial_user_presets.size() + 1 &&
            settings::current().controls == initial_controls,
        "saving a custom preset preserves bindings and creates one independent layout");
    const auto menu_original_scale = settings::current().window_scale;
    renderer.set_window_scale(2);
    SDL_Event editing_device{};
    editing_device.type = SDL_EVENT_KEY_DOWN;
    editing_device.key.windowID = SDL_GetWindowID(renderer.window());
    editing_device.key.key = SDLK_F24;
    editing_device.key.scancode = SDL_SCANCODE_F24;
    editing_device.key.down = true;
    SDL_PushEvent(&editing_device);
    renderer.pump_events();
    editing_device.type = SDL_EVENT_KEY_UP;
    editing_device.key.down = false;
    SDL_PushEvent(&editing_device);
    renderer.pump_events();
    auto edit_menu_text = [&](const char *id, const char *text) {
        // Every edit selects keyboard mode even when the previous contract used a gamepad.
        editing_device.type = SDL_EVENT_KEY_DOWN;
        editing_device.key.down = true;
        SDL_PushEvent(&editing_device);
        renderer.pump_events();
        editing_device.type = SDL_EVENT_KEY_UP;
        editing_device.key.down = false;
        SDL_PushEvent(&editing_device);
        renderer.pump_events();
        expect(ui::Layer::get().input_device() == ui::InputDevice::Keyboard,
            "keyboard text edit selects the physical keyboard input path");
        consume_input();
        change_video(id, ImGuiKey_Enter);
        consume_input();
        auto &context = *ImGui::GetCurrentContext();
        expect(context.ActiveId == context.NavId && ImGui::GetInputTextState(context.ActiveId) != nullptr &&
                !ui::text_input_open(),
            "keyboard activation edits the actual menu text field in place");
        auto &io = ImGui::GetIO();
        const auto shortcut = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        io.AddKeyEvent(shortcut, true);
        io.AddKeyEvent(ImGuiKey_A, true);
        consume_input();
        io.AddKeyEvent(ImGuiKey_A, false);
        io.AddKeyEvent(shortcut, false);
        consume_input();
        io.AddInputCharactersUTF8(text);
        consume_input();
        io.AddKeyEvent(ImGuiKey_Enter, true);
        consume_input();
        io.AddKeyEvent(ImGuiKey_Enter, false);
        consume_input();
    };
    edit_menu_text("##preset_name", "Public#=Name");
    expect(settings::current().control_preset.user == "PublicName" &&
            settings::find_user_preset(settings::current(), "PublicName") != nullptr,
        "preset text field filters settings syntax and renames the selected real layout");
    custom_preset = settings::current().control_preset;
    edit_menu_text("##preset_name", "Default");
    expect(
        settings::current().control_preset == custom_preset, "preset rename rejects a shipped preset's reserved name");
    SDL_VirtualJoystickDesc name_pad_desc{};
    SDL_INIT_INTERFACE(&name_pad_desc);
    name_pad_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    name_pad_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    name_pad_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    name_pad_desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    name_pad_desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    name_pad_desc.name = "Public preset editor controller";
    const auto name_pad_id = SDL_AttachVirtualJoystick(&name_pad_desc);
    auto *name_pad = name_pad_id ? SDL_OpenJoystick(name_pad_id) : nullptr;
    expect(name_pad != nullptr, "preset editor has a real virtual gamepad");
    if (name_pad) {
        renderer.pump_events();
        SDL_SetJoystickVirtualButton(name_pad, SDL_GAMEPAD_BUTTON_SOUTH, true);
        SDL_UpdateJoysticks();
        renderer.pump_events();
        SDL_SetJoystickVirtualButton(name_pad, SDL_GAMEPAD_BUTTON_SOUTH, false);
        SDL_UpdateJoysticks();
        renderer.pump_events();
        expect(ui::Layer::get().input_device() == ui::InputDevice::Gamepad,
            "real pad events select the menu's gamepad editing mode");
        change_video("##preset_name", ImGuiKey_Enter);
        expect(ui::text_input_open(), "gamepad activation opens the actual preset-name onscreen keyboard");
        ui::cancel_text_input();
        frame();
        frame();
        expect(settings::current().control_preset == custom_preset,
            "cancelled gamepad preset editor preserves the selected name");
        change_video("##preset_name", ImGuiKey_Enter);
        expect(ui::text_input_open(), "preset onscreen keyboard reopens after cancellation and refocus");
        for (std::size_t character = 0; character < custom_preset.user.size(); ++character) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, true);
            frame();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Backspace, false);
            frame();
        }
        ImGui::GetIO().AddInputCharactersUTF8("Pad#=Name");
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
        frame();
        frame();
        expect(!ui::text_input_open() && settings::current().control_preset.user == "PadName" &&
                settings::find_user_preset(settings::current(), "PadName"),
            "accepted gamepad editor filters syntax and renames the actual saved preset");
        custom_preset = settings::current().control_preset;
        SDL_CloseJoystick(name_pad);
        SDL_DetachVirtualJoystick(name_pad_id);
        renderer.pump_events();
        editing_device.type = SDL_EVENT_KEY_DOWN;
        editing_device.key.down = true;
        SDL_PushEvent(&editing_device);
        renderer.pump_events();
        editing_device.type = SDL_EVENT_KEY_UP;
        editing_device.key.down = false;
        SDL_PushEvent(&editing_device);
        renderer.pump_events();
    }
    renderer.set_window_scale(menu_original_scale);
    change_video("Delete This Preset", ImGuiKey_Space);
    activate_confirmation("Cancel");
    expect(settings::current().control_preset == custom_preset &&
            settings::current().user_presets.size() == initial_user_presets.size() + 1,
        "cancelling preset deletion preserves its selection and saved layout");
    change_video("Delete This Preset", ImGuiKey_Space);
    activate_confirmation("Delete");
    expect(settings::current().control_preset.shipped == input::Preset::Default &&
            settings::current().user_presets.size() == initial_user_presets.size(),
        "confirmed deletion removes only the chosen custom preset and selects Default");
    settings::current().control_preset = initial_preset;
    settings::current().controls = initial_controls;
    settings::current().user_presets = initial_user_presets;
    const auto initial_chord_window = settings::current().chord_window;
    change_video("Chord Window", ImGuiKey_RightArrow);
    expect(settings::current().chord_window == initial_chord_window + 10,
        "combination timing advances by exactly ten milliseconds");
    change_video("Chord Window", ImGuiKey_LeftArrow);
    expect(settings::current().chord_window == initial_chord_window, "combination timing round trip restores latency");
    const auto original_confirm = settings::current().confirm_south;
    change_video("Confirm Button", ImGuiKey_RightArrow);
    expect(settings::current().confirm_south != original_confirm, "controls menu switches confirm convention");
    change_video("Confirm Button", ImGuiKey_LeftArrow);
    expect(settings::current().confirm_south == original_confirm, "confirm convention round trip restores setting");
    auto toggle_setting = [&](const char *label, bool settings::Settings::*field) {
        const bool original = settings::current().*field;
        change_video(label, ImGuiKey_Space);
        expect(settings::current().*field != original,
            (std::string(label) + " control menu toggle changes its own setting").c_str());
        change_video(label, ImGuiKey_Space);
        expect(settings::current().*field == original,
            (std::string(label) + " control menu toggle round trip restores its own setting").c_str());
    };
    toggle_setting("Analog Camera", &settings::Settings::analog_camera);
    toggle_setting("Invert Camera Horizontally", &settings::Settings::invert_camera_x);
    toggle_setting("Invert Camera Vertically", &settings::Settings::invert_camera_y);
    toggle_setting("Mouse", &settings::Settings::mouse);
    toggle_setting("Invert Mouse Horizontally", &settings::Settings::invert_mouse_x);
    toggle_setting("Invert Mouse Vertically", &settings::Settings::invert_mouse_y);
    toggle_setting("On-Screen Controls", &settings::Settings::touch_controls);
    auto slider_setting = [&](const char *label, float settings::Settings::*field, float step) {
        const float original = settings::current().*field;
        change_video(label, ImGuiKey_RightArrow);
        expect(std::abs(settings::current().*field - original - step) < 0.0001f,
            (std::string(label) + " menu slider applies its documented increment").c_str());
        change_video(label, ImGuiKey_LeftArrow);
        expect(std::abs(settings::current().*field - original) < 0.0001f,
            (std::string(label) + " menu slider round trip restores its exact setting").c_str());
    };
    slider_setting("Stick Dead Zone", &settings::Settings::dead_zone, 0.01f);
    slider_setting("Trigger Point", &settings::Settings::trigger, 0.05f);
    slider_setting("Camera Speed", &settings::Settings::camera_speed, 10);
    slider_setting("Aim Speed", &settings::Settings::aim_speed, 5);
    slider_setting("Mouse Sensitivity", &settings::Settings::mouse_sensitivity, 0.01f);
    slider_setting("Controls Opacity", &settings::Settings::touch_opacity, 0.05f);
    slider_setting("Controls Size", &settings::Settings::touch_size, 0.05f);
    slider_setting("Touch Camera Speed", &settings::Settings::touch_camera_speed, 10);
    const auto original_camera = settings::current().right_stick;
    change_video("Camera Stick", ImGuiKey_RightArrow);
    expect(settings::current().right_stick == settings::RightStick::DPad, "camera selector advances to D-pad mode");
    slider_setting("Camera Stick D-Pad Point", &settings::Settings::right_stick_zone, 0.05f);
    change_video("Camera Stick", ImGuiKey_LeftArrow);
    expect(settings::current().right_stick == original_camera, "camera selector round trip restores camera mode");
    toggle_setting("Haptic Feedback", &settings::Settings::touch_haptics);
    const auto original_layout = settings::current().touch_layout;
    change_video("Layout", ImGuiKey_RightArrow);
    expect(settings::current().touch_layout == settings::TouchLayout::Action, "touch selector activates Action layout");
    toggle_setting("Haptic Feedback", &settings::Settings::touch_haptics);
    change_video("Layout", ImGuiKey_LeftArrow);
    expect(settings::current().touch_layout == original_layout, "touch layout round trip restores PSP controls");
    change_video("Layout", ImGuiKey_LeftArrow);
    expect(settings::current().touch_layout == settings::TouchLayout::Adaptive, "left from PSP selects Adaptive");
    change_video("Layout", ImGuiKey_RightArrow);
    expect(settings::current().touch_layout == original_layout, "right from Adaptive wraps back to PSP");
    const auto before_control_reset = settings::current();
    settings::current().dead_zone = 0.4f;
    settings::current().trigger = 0.9f;
    settings::current().camera_speed = 420;
    settings::current().aim_speed = 220;
    settings::current().mouse_sensitivity = 0.8f;
    settings::current().touch_size = 1.4f;
    settings::current().touch_opacity = 0.4f;
    settings::current().free_camera_speed = 450;
    settings::current().free_camera = true;
    settings::current().free_camera_hide_hud = !settings::defaults().free_camera_hide_hud;
    settings::current().name = "Public test hunter";
    change_video("Save as a New Preset", ImGuiKey_Space);
    const auto retained_preset = settings::current().control_preset.user;
    change_video("Restore Control Defaults", ImGuiKey_Space);
    const auto &defaults = settings::defaults();
    const auto &reset_controls = settings::current();
    expect(reset_controls.dead_zone == defaults.dead_zone && reset_controls.trigger == defaults.trigger &&
            reset_controls.camera_speed == defaults.camera_speed && reset_controls.aim_speed == defaults.aim_speed &&
            reset_controls.mouse_sensitivity == defaults.mouse_sensitivity && reset_controls.name == defaults.name &&
            reset_controls.background_gamepad == defaults.background_gamepad &&
            reset_controls.touch_size == defaults.touch_size &&
            reset_controls.touch_opacity == defaults.touch_opacity &&
            reset_controls.control_preset == defaults.control_preset && reset_controls.controls == defaults.controls,
        "control defaults restore modified analog, mouse, touch, name and shipped bindings");
    expect(reset_controls.free_camera && reset_controls.free_camera_speed == 450 &&
            reset_controls.free_camera_hide_hud != defaults.free_camera_hide_hud,
        "control defaults leave the QoL camera settings unchanged");
    expect(settings::find_user_preset(settings::current(), retained_preset) != nullptr,
        "control defaults keep the player's independently saved presets");
    settings::current() = before_control_reset;

    page();
    const auto before_network_edit = settings::current();
    renderer.set_window_scale(2);
    edit_menu_text("##server", "example.invalid :49112");
    expect(settings::current().adhoc_server == "example.invalid:49112",
        "server field filters whitespace and commits the actual configured endpoint");
    edit_menu_text("##port_offset", "1a0000");
    expect(
        settings::current().adhoc_port_offset == 10000 && settings::current().adhoc_server == "example.invalid:49112",
        "port offset accepts digits without changing the server endpoint");
    edit_menu_text("##port_offset", "60001");
    expect(settings::current().adhoc_port_offset == 10000, "out-of-range port offsets leave the previous value intact");
    edit_menu_text("##nickname", "Niéck");
    expect(settings::current().adhoc_nickname == "Nick",
        "nickname field accepts printable ASCII while filtering non-ASCII input");
    const auto retained_mac = settings::current().adhoc_mac;
    change_video("Restore Network Defaults", ImGuiKey_Space);
    expect(settings::current().adhoc == settings::defaults().adhoc &&
            settings::current().adhoc_server == settings::defaults().adhoc_server &&
            settings::current().adhoc_port_offset == 0 &&
            settings::current().adhoc_nickname == settings::defaults().adhoc_nickname &&
            settings::current().adhoc_mac == retained_mac,
        "network defaults restore wireless/server/nickname while preserving the local identity");
    settings::current() = before_network_edit;
    renderer.set_window_scale(menu_original_scale);
    const bool original_tracing = adhoc::Client::tracing();
    change_video("Log Every Call and Packet", ImGuiKey_Space);
    expect(adhoc::Client::tracing() != original_tracing, "network menu enables actual diagnostic tracing");
    change_video("Log Every Call and Packet", ImGuiKey_Space);
    expect(adhoc::Client::tracing() == original_tracing, "network menu restores diagnostic tracing");
    const auto log_directory = install::user_data_directory() / "logs";
    std::filesystem::remove_all(log_directory);
    {
        std::ofstream blocked(log_directory);
        blocked << "Not a directory";
    }
    change_video("Save Network Log", ImGuiKey_Space);
    expect(std::filesystem::is_regular_file(log_directory), "network log failure preserves the blocking file");
    std::filesystem::remove(log_directory);
    adhoc::Client::log("Public synthetic diagnostic marker", false);
    for (int attempt = 0; attempt < 2; ++attempt) change_video("Save Network Log", ImGuiKey_Space);
    std::size_t logs = 0;
    if (std::filesystem::is_directory(log_directory)) {
        for (const auto &entry : std::filesystem::directory_iterator(log_directory)) {
            std::ifstream input(entry.path());
            const std::string contents{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            expect(contents.find("Yakumo ad hoc log") != std::string::npos &&
                    contents.find("state: off") != std::string::npos &&
                    contents.find("Public synthetic diagnostic marker") != std::string::npos,
                "network menu saves real diagnostics and buffered messages");
            ++logs;
        }
    }
    expect(logs == 2, "repeated network log saves retain both snapshots without overwriting");

    const auto before_network = settings::current();
    adhoc::Server synthetic_server;
    std::uint16_t session_port = 0;
    for (std::uint16_t candidate = 49112; candidate < 49200; candidate += 2) {
        if (synthetic_server.start({candidate, false})) {
            session_port = candidate;
            break;
        }
    }
    expect(session_port != 0, "synthetic UI session server obtains an unused bounded test port");
    auto &network_client = adhoc::Client::get();
    auto wait_network = [&](const auto &condition) {
        for (int tick = 0; tick < 200; ++tick) {
            if (condition()) return true;
            SDL_Delay(5);
        }
        return condition();
    };
    if (session_port) {
        settings::current().adhoc = true;
        settings::current().adhoc_server = "127.0.0.1:" + std::to_string(session_port);
        network_client.start({settings::current().adhoc_server, "Public UI fixture", {2, 3, 4, 5, 6, 7}, "ULJM05800"});
        expect(wait_network([&] { return network_client.server_state() == adhoc::ServerState::Online; }),
            "actual client logs into the synthetic UI session");
        network_client.join("MHP3Q000");
        expect(wait_network([&] { return network_client.in_group(); }), "actual UI session joins a guild hall");
        const int pdp_socket = network_client.pdp_open(21000, 4096);
        const int ptp_socket = network_client.ptp_listen(21001, 4096, 2);
        expect(pdp_socket != 0 && ptp_socket != 0, "network status has real datagram and listening stream sockets");
        expect(wait_network([&] {
            const auto state = network_client.diagnostics();
            return state.state == adhoc::ServerState::Online && state.group && state.sockets.size() == 2;
        }),
            "network status snapshot publishes the actual connected group and both sockets");
        frame();
        expect(network_client.pdp_send(pdp_socket, adhoc::kBroadcastMac, 21000, "x", 1) &&
                network_client.ptp_exists(ptp_socket),
            "network page renders diagnostics without consuming or closing sockets");
        const auto reconnects = network_client.diagnostics().reconnects;
        change_video("Reconnect Now", ImGuiKey_Space);
        expect(wait_network(
                   [&] { return network_client.diagnostics().reconnects > reconnects && network_client.in_group(); }),
            "network menu reconnects and rejoins the active synthetic group");
        change_video("Disconnect", ImGuiKey_Space);
        expect(wait_network([&] { return !network_client.in_group(); }) &&
                network_client.server_state() == adhoc::ServerState::Online,
            "network menu disconnect leaves its hall while keeping the login");
    }
    network_client.stop();
    synthetic_server.stop();
    if (session_port) {
        settings::current().adhoc = false;
        settings::current().adhoc_nickname = "Public UI fixture";
        settings::current().adhoc_host_port = session_port;
        change_video("Host a Session###hosting", ImGuiKey_Space);
        expect(adhoc_hosting() && adhoc_host_status().adhocctl_port == session_port && settings::current().adhoc,
            "host menu starts the owned server on its configured port and enables ad hoc play");
        if (adhoc_hosting()) {
            network_client.start({adhoc_server_address(), "Public UI fixture", {2, 3, 4, 5, 6, 7}, "ULJM05800"});
            expect(wait_network([&] { return network_client.server_state() == adhoc::ServerState::Online; }),
                "synthetic local player logs into the UI-hosted session");
            network_client.join("MHP3Q000");
            expect(wait_network([&] {
                const auto status = adhoc_host_status();
                return network_client.in_group() && status.players.size() == 1 && status.players[0].group;
            }),
                "owned host publishes its real player and guild hall");
            frame();
            const auto hosted_state = adhoc_host_status();
            expect(adhoc_session_active() && hosted_state.players.size() == 1 &&
                    hosted_state.players[0].nickname == "Public UI fixture",
                "hosted status page keeps the real active session and player identity intact");
            change_video("Stop Hosting###hosting", ImGuiKey_Space);
            expect(!adhoc_hosting() && !adhoc_host_status().running, "stop-hosting menu shuts down its owned server");
        }
        adhoc_host_stop();
        network_client.stop();
    }
    settings::current() = before_network;

    change_video("Network Overlay", ImGuiKey_Space);
    page();
    const bool layered_before_open = settings::current().layered_armor;
    change_video("Layered Armor", ImGuiKey_Space);
    expect(ui::layered_armor_screen_open() && ui::menu_over_game(),
        "QoL Layered Armor row opens its editor inside the actual menu");
    expect(settings::current().layered_armor == layered_before_open,
        "opening the layered editor leaves the armor setting unchanged");
    // Feed a real SDL virtual pad: the backend replaces synthetic ImGui gamepad keys each frame.
    SDL_VirtualJoystickDesc back_desc{};
    SDL_INIT_INTERFACE(&back_desc);
    back_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    back_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    back_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    back_desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    back_desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
    back_desc.name = "Public layered menu controller";
    const auto back_id = SDL_AttachVirtualJoystick(&back_desc);
    auto *back_pad = back_id ? SDL_OpenGamepad(back_id) : nullptr;
    expect(back_pad != nullptr, "layered menu Back fixture opens a real SDL virtual gamepad");
    if (back_pad) {
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, &back_pad, 1);
        renderer.pump_events();
        frame();
        frame();
        auto *back_joystick = SDL_GetGamepadJoystick(back_pad);
        const auto back_button = ui::Layer::get().confirm_south() ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH;
        expect(SDL_SetJoystickVirtualButton(back_joystick, back_button, true), "layered menu Back button presses");
        SDL_UpdateJoysticks();
        renderer.pump_events();
        frame();
        expect(SDL_SetJoystickVirtualButton(back_joystick, back_button, false), "layered menu Back button releases");
        SDL_UpdateJoysticks();
        renderer.pump_events();
        frame();
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);
        SDL_CloseGamepad(back_pad);
    }
    if (back_id) SDL_DetachVirtualJoystick(back_id);
    renderer.pump_events();
    frame();
    expect(!ui::layered_armor_screen_open() && ui::menu_over_game() && !ui::take_quit_request(),
        "back closes the layered editor and returns to QoL without closing the menu");
    {
        const auto saved_combat = settings::current();
        settings::current().damage_numbers = false;
        settings::current().monster_hp = settings::MonsterHp::Off;
        settings::current().damage_number_scale = 1.f;
        change_video("Damage Number Size", ImGuiKey_RightArrow);
        expect(settings::current().damage_number_scale == 1.f, "the size slider is disabled with damage numbers off");
        change_video("Damage Numbers", ImGuiKey_Space);
        expect(settings::current().damage_numbers && settings::current().monster_hp == settings::MonsterHp::Off,
            "QoL enables local damage numbers independently");
        change_video("Damage Number Size", ImGuiKey_RightArrow);
        expect(std::abs(settings::current().damage_number_scale - 1.05f) < 0.001f &&
                settings::current().monster_hp_scale == saved_combat.monster_hp_scale,
            "the damage number slider changes only the font size in five percent steps");
        change_video("Monster HP Overlay", ImGuiKey_RightArrow);
        expect(settings::current().damage_numbers && settings::current().monster_hp == settings::MonsterHp::Large,
            "QoL enables monster health without disabling damage numbers");
        change_video("Monster HP Overlay", ImGuiKey_RightArrow);
        expect(settings::current().monster_hp == settings::MonsterHp::All, "HP choice cycles from Large to All");
        change_video("Monster HP Overlay", ImGuiKey_RightArrow);
        expect(settings::current().monster_hp == settings::MonsterHp::Off, "HP choice cycles from All to Off");
        change_video("Monster HP Overlay", ImGuiKey_LeftArrow);
        expect(settings::current().monster_hp == settings::MonsterHp::All, "HP choice also cycles backwards");
        settings::current().monster_hp_x = 0.37f;
        settings::current().monster_hp_y = 0.63f;
        settings::current().monster_hp_scale = 1.5f;
        settings::current().monster_hp_opacity = 0.45f;
        change_video("Restore QoL Defaults", ImGuiKey_Space);
        expect(!settings::current().damage_numbers && settings::current().monster_hp == settings::MonsterHp::Off,
            "QoL defaults restore the original game without combat overlays");
        expect(settings::current().damage_number_scale == 1.f, "QoL reset restores the original damage number size");
        expect(settings::current().monster_hp_x == 0.5f && settings::current().monster_hp_y == 0.f &&
                settings::current().monster_hp_scale == 1.f && settings::current().monster_hp_opacity == 1.f,
            "QoL reset restores HP panel position, scale and opacity");
        settings::current() = saved_combat;
        frame();
    }
    if (gpu::hud::available() && gpu::hud::layout_enabled()) {
        const auto saved_hud = settings::current().hud;
        const bool hidden_before_menu = gpu::hud::hidden();
        gpu::hud::set_hidden(false);
        settings::current().hud.blocks[1] = {0.8f, -0.2f, 0.3f};
        const auto placed_hud = settings::current().hud;
        change_video("Hide HUD", ImGuiKey_Space);
        expect(gpu::hud::hidden() && settings::current().hud == placed_hud,
            "QoL Hide HUD preserves all stored block positions and scales");
        change_video("Edit HUD Layout", ImGuiKey_Space);
        expect(!ui::hud_editor_open(), "hidden HUD disables entering the layout editor");
        change_video("Restore HUD Defaults", ImGuiKey_Space);
        expect(gpu::hud::hidden() && settings::current().hud == gpu::hud::Layout{},
            "HUD defaults remain accessible while hidden and preserve its visibility");
        change_video("Hide HUD", ImGuiKey_Space);
        expect(!gpu::hud::hidden(), "QoL Hide HUD restores visibility");
        settings::current().hud = saved_hud;
        gpu::hud::set_hidden(hidden_before_menu);
    }
    cycle_setting("Fast Loading", &settings::Settings::fast_loading, true);
    cycle_setting("Fast-Forward", &settings::Settings::fast_forward);
    const auto original_fast_mode = settings::current().fast_forward;
    const auto original_fast_speed = settings::current().fast_forward_speed;
    change_video("Fast-Forward Speed", ImGuiKey_RightArrow);
    expect(settings::current().fast_forward_speed == original_fast_speed + 1,
        "QoL fast-forward speed increments by exactly one multiplier");
    change_video("Fast-Forward Speed", ImGuiKey_LeftArrow);
    change_video("Fast-Forward", ImGuiKey_LeftArrow);
    expect(settings::current().fast_forward == fast_forward::Mode::Off, "QoL mode selector reaches Off");
    change_video("Fast-Forward Speed", ImGuiKey_RightArrow);
    expect(settings::current().fast_forward_speed == original_fast_speed,
        "disabled QoL speed row cannot change a multiplier while fast-forward is Off");
    change_video("Fast-Forward", ImGuiKey_RightArrow);
    expect(settings::current().fast_forward == original_fast_mode, "QoL mode selector restores Hold");
    settings::current().unthrottled = true;
    change_video("Fast-Forward", ImGuiKey_RightArrow);
    expect(settings::current().fast_forward == original_fast_mode,
        "Unlimited game speed disables independent QoL fast-forward mode selection");
    settings::current().unthrottled = false;
    toggle_setting("Lock-On", &settings::Settings::lock_on);
    toggle_setting("Lock-On Marker", &settings::Settings::lock_on_marker);
    toggle_setting("Free Camera", &settings::Settings::free_camera);
    change_video("Free Camera", ImGuiKey_Space);
    expect(settings::current().free_camera, "experimental free-camera settings enable dependent rows");
    slider_setting("Free Camera Speed", &settings::Settings::free_camera_speed, 50);
    toggle_setting("Hide the HUD While Flying", &settings::Settings::free_camera_hide_hud);
    change_video("Free Camera", ImGuiKey_Space);
    expect(!settings::current().free_camera, "experimental free-camera setting restores disabled mode");
    const auto before_qol_reset = settings::current();
    settings::current().hud.blocks[1] = {0.8f, -0.2f, 0.3f};
    settings::current().fast_loading = !settings::defaults().fast_loading;
    settings::current().fast_forward = fast_forward::Mode::Toggle;
    settings::current().fast_forward_speed = original_fast_speed + 1;
    settings::current().lock_on = !settings::defaults().lock_on;
    settings::current().lock_on_marker = !settings::defaults().lock_on_marker;
    settings::current().free_camera = !settings::defaults().free_camera;
    settings::current().free_camera_speed = settings::defaults().free_camera_speed + 50;
    settings::current().free_camera_hide_hud = !settings::defaults().free_camera_hide_hud;
    change_video("Restore QoL Defaults", ImGuiKey_Space);
    const auto &qol_defaults = settings::defaults();
    const auto &reset_qol = settings::current();
    expect(reset_qol.hud == gpu::hud::Layout{}, "QoL defaults restore all quest HUD blocks");
    expect(reset_qol.fast_loading == qol_defaults.fast_loading && reset_qol.fast_forward == qol_defaults.fast_forward &&
            reset_qol.fast_forward_speed == qol_defaults.fast_forward_speed &&
            reset_qol.lock_on == qol_defaults.lock_on && reset_qol.lock_on_marker == qol_defaults.lock_on_marker,
        "QoL defaults restore only the moved settings");
    expect(reset_qol.free_camera == qol_defaults.free_camera &&
            reset_qol.free_camera_speed == qol_defaults.free_camera_speed &&
            reset_qol.free_camera_hide_hud == qol_defaults.free_camera_hide_hud,
        "QoL defaults also restore the experimental camera controls on its page");
    expect(reset_qol.internal_scale == before_qol_reset.internal_scale && reset_qol.volume == before_qol_reset.volume &&
            reset_qol.adhoc == before_qol_reset.adhoc && reset_qol.adhoc_server == before_qol_reset.adhoc_server &&
            reset_qol.layered_armor == before_qol_reset.layered_armor,
        "QoL defaults preserve other pages and the separate layered armor editor");
    settings::current() = before_qol_reset;
    page();
    page();
    cycle_setting("When the Game Asks for a Name", &settings::Settings::name_entry);
    const auto saved_hunter_name = settings::current().name;
    edit_menu_text("##name", "Public Hunter");
    expect(settings::current().name == "Public Hunte", "System hunter-name row retains the twelve-character limit");
    settings::current().name = saved_hunter_name;
    change_video("Take a Screenshot", ImGuiKey_Space);
    screenshot::finish_writes();
    unsigned menu_screenshots = 0;
    if (std::filesystem::is_directory(screenshot::folder()))
        for (const auto &entry : std::filesystem::directory_iterator(screenshot::folder()))
            if (entry.path().extension() == ".png") ++menu_screenshots;
    expect(menu_screenshots == 1, "System screenshot action saves exactly one real PNG in the isolated folder");
    toggle_setting("Pause the Game When the Menu Opens", &settings::Settings::menu_pause);
    toggle_setting("Pause During Multiplayer", &settings::Settings::menu_pause_multiplayer);
#if defined(__linux__)
    // Exercise the real folder action without launching a desktop application.
    std::ostringstream folder_error;
    const char *launcher_path = std::getenv("PATH");
    {
        struct RestoreLauncher {
            std::streambuf *output;
            std::optional<std::string> path;
            ~RestoreLauncher() {
                std::cout.rdbuf(output);
                if (path)
                    set_environment("PATH", path->c_str());
                else
                    clear_environment("PATH");
            }
        } restore{std::cout.rdbuf(folder_error.rdbuf()),
            launcher_path ? std::optional<std::string>{launcher_path} : std::nullopt};
        set_environment("PATH", "");
        change_video("Open the Data Folder", ImGuiKey_Space);
    }
    expect(folder_error.str().find("[menu] cannot open " + install::path_to_utf8(install::user_data_directory()) +
               ":") != std::string::npos,
        "Game Data folder action reports its configured folder when the desktop launcher is unavailable");
    expect(
        ui::menu_over_game() && !ui::take_quit_request(), "failed folder action preserves the menu and game lifecycle");
#endif
    for (const char *action : {"Quit Game", "Set Up Game Data Again…"}) {
        change_video(action, ImGuiKey_Space);
        frame();
        expect(ImGui::IsPopupOpen("##confirm", ImGuiPopupFlags_AnyPopupId),
            "destructive system action opens a confirmation before changing lifecycle");
        activate_confirmation("Cancel");
        expect(!ImGui::IsPopupOpen("##confirm", ImGuiPopupFlags_AnyPopupId) && ui::menu_over_game() &&
                !ui::take_quit_request(),
            "cancelling quit or setup keeps the menu and game lifecycle intact");
    }

    SDL_Event escape{};
    escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.windowID = SDL_GetWindowID(renderer.window());
    escape.key.key = SDLK_ESCAPE;
    escape.key.scancode = SDL_SCANCODE_ESCAPE;
    escape.key.down = true;
    SDL_PushEvent(&escape);
    renderer.pump_events();
    SDL_Delay(110);
    frame();
    escape.type = SDL_EVENT_KEY_UP;
    escape.key.down = false;
    SDL_PushEvent(&escape);
    renderer.pump_events();
    frame();
    expect(!ui::menu_over_game() && !ui::take_quit_request(), "keyboard escape resumes game and closes menu");
    auto *network_window = ImGui::FindWindowByName("##network");
    expect(network_window && network_window->Active && network_window->DrawList->VtxBuffer.Size > 0,
        "network overlay displays live client diagnostics after the menu closes");
    const auto saved_fast_mode = settings::current().fast_forward;
    const auto saved_fast_speed = settings::current().fast_forward_speed;
    settings::current().fast_forward = fast_forward::Mode::Hold;
    settings::current().fast_forward_speed = 4;
    fast_forward::note_bind(true);
    expect(fast_forward::active() && fast_forward::speed() == 4,
        "single-player hold enables actual four-times fast forward");
    frame();
    auto *fast_window = ImGui::FindWindowByName("##fast_forward");
    expect(fast_window && fast_window->Active && fast_window->DrawList->VtxBuffer.Size > 0,
        "active fast forward draws its actual speed indicator");
    fast_forward::note_bind(false);
    expect(!fast_forward::active() && fast_forward::speed() == 1, "releasing fast-forward restores real-time pace");
    frame();
    expect(fast_window && !fast_window->Active, "released fast-forward removes its status indicator");
    settings::current().fast_forward = saved_fast_mode;
    settings::current().fast_forward_speed = saved_fast_speed;
    const auto hidden_before = gpu::hud::hidden();
    gpu::hud::toggle();
    expect(gpu::hud::hidden() != hidden_before && gpu::hud::note_seconds_left() > 0,
        "HUD switch publishes a real transient status note");
    frame();
    auto *hud_note = ImGui::FindWindowByName("##hud_note");
    expect(hud_note && hud_note->Active && hud_note->DrawList->VtxBuffer.Size > 0,
        "HUD status change draws its actual fading note over the game");
    gpu::hud::toggle();
    expect(gpu::hud::hidden() == hidden_before, "HUD switch round trip restores its previous policy");
    frame();
    ui::set_lock_on_marker(std::array<float, 2>{0.5f, 0.5f});
    ui::show_note("Synthetic status note");
    frame();
    ui::set_lock_on_marker(std::nullopt);
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    ui::open_touch_editor();
    expect(ui::touch_editor_open(), "touch layout editor opens");
    layer.begin_frame();
    ui::touch_editor_frame(false);
    layer.end_frame();
    renderer.present_ui(true);
    layer.begin_frame();
    ui::touch_editor_frame(true);
    layer.end_frame();
    renderer.present_ui(true);
    expect(!ui::touch_editor_open(), "back closes touch editor");
    for (const bool setup : {false, true}) {
        ui::open_menu_over_game();
        frame();
        frame();
        expect(settings::current().menu_tab == "system", "reopened menu restores its previous System page");
        change_video(setup ? "Set Up Game Data Again…" : "Quit Game", ImGuiKey_Space);
        activate_confirmation(setup ? "Close and set up" : "Quit");
        expect(!ui::menu_over_game() && ui::take_quit_request() && !ui::take_quit_request(),
            "confirmed system action closes menu and publishes exactly one quit request");
        if (setup) expect(install::setup_requested_on_exit(), "confirmed setup publishes the isolated restart request");
    }
    const auto menu_window_id = SDL_GetWindowID(renderer.window());
    std::jthread close_paused_menu([menu_window_id] {
        SDL_Delay(180);
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = menu_window_id;
        event.key.key = SDLK_ESCAPE;
        event.key.scancode = SDL_SCANCODE_ESCAPE;
        event.key.down = true;
        SDL_PushEvent(&event);
        SDL_Delay(120);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        SDL_PushEvent(&event);
    });
    expect(ui::run_menu() && !ui::take_quit_request(), "bounded paused menu resumes on keyboard back without quitting");
    close_paused_menu.join();
    renderer.pump_events();
    layer.set_interactive(false);
    menu_io.ConfigFlags =
        (menu_io.ConfigFlags & ~ImGuiConfigFlags_NoMouse) | (saved_config_flags & ImGuiConfigFlags_NoMouse);
}

void layered_armor_ui_contracts(gpu::VulkanRenderer &renderer, psprecomp::Runtime &runtime) {
    auto &layer = ui::Layer::get();
    expect(layer.attach(renderer), "layered fixture attaches the real UI");
    layer.set_interactive(true);
    const auto saved = settings::current();
    settings::current().layered_armor = false;
    settings::current().layered_all = false;
    settings::current().layered_pieces.fill(game::layered::kReal);
    auto frame = [&](const char *focus = nullptr, bool back = false) {
        layer.begin_frame();
        ui::begin_panel("##layered-contract", "Public layered armor", "", false);
        ui::begin_content();
        if (focus) {
            auto *w = ImGui::GetCurrentWindow();
            ImGui::FocusWindow(w);
            ImGui::SetFocusID(w->GetID(focus), w);
            ImGui::SetNavCursorVisible(true);
        }
        if (ui::layered_armor_screen_open())
            ui::layered_armor_screen(back);
        else
            ui::layered_armor_row();
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto select = [&](const char *id) {
        frame(id);
        frame(id);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        frame(id);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        frame();
    };
    select("Layered Armor");
    expect(ui::layered_armor_screen_open(), "layered menu opens before any hunter frame is attached");
    frame();
    frame(nullptr, true);
    expect(!ui::layered_armor_screen_open(), "back closes unloaded layered page");
    auto &memory = runtime.memory();
    game::attach(runtime);
    select("Layered Armor");
    select("Head##layered4");
    expect(settings::current().layered_pieces[4] == game::layered::kReal,
        "unloaded hunter cannot choose a disabled armor part");
    frame(nullptr, true);
    memory.store16(game::kCharacter, 'P');
    memory.store8(game::kCharacter + game::kCharacterSex, 0);
    memory.store8(game::kCharacter + game::kCharacterInnerWear, 0);
    const auto worn = game::kCharacter + game::kCharacterArmor + 4 * game::kEquipmentRecord;
    memory.store8(worn, 1);
    memory.store8(worn + 1, 4);
    memory.store16(worn + 2, 1);
    memory.store8(game::kEquipmentBox, 1);
    memory.store8(game::kEquipmentBox + 1, 4);
    memory.store16(game::kEquipmentBox + 2, 2);
    constexpr std::uint32_t table = game::kTextBlock + 0x1000;
    memory.store32(game::kTextBlock + 29 * 4, 0x1000);
    const std::array<std::string, 4> names{"", "Public worn head", "Public owned head", "Public unowned head"};
    std::uint32_t offset = 20;
    for (unsigned id = 0; id < names.size(); ++id) {
        memory.store32(table + id * 4, offset);
        for (char c : names[id]) memory.store8(table + offset++, static_cast<unsigned char>(c));
        memory.store8(table + offset++, 0);
        memory.store8(game::kHeadData + id * game::kArmorRecord + 4, 1);
    }
    memory.store32(table + 16, 0xffffffff);
    game::GuestRam guest(memory);
    const auto offers = game::layered::offers(guest, 4, false);
    expect(offers.size() == 2 && offers[0].id == 1 && offers[0].worn && offers[1].id == 2 && offers[1].owned,
        "synthetic loaded hunter offers only its independently named worn and owned armor");
    std::vector<std::uint8_t> before;
    for (std::uint32_t at = game::kCharacter; at < game::kEquipmentBox + game::kEquipmentRecord; ++at)
        before.push_back(memory.load8(at));
    select("Layered Armor");
    select("Layered Armor");
    expect(settings::current().layered_armor, "page toggles the real layered-armor setting");
    select("Head##layered4");
    select("##nothing");
    expect(settings::current().layered_pieces[4] == 0, "Nothing stores exactly the bare-part choice");
    select("Head##layered4");
    select("##piece2");
    expect(settings::current().layered_pieces[4] == 2, "owned armor list selects its exact public piece id");
    select("Head##layered4");
    select("##real");
    expect(settings::current().layered_pieces[4] == game::layered::kReal,
        "Real equipment restores the sentinel rather than copying worn armor");
    select("List All Armor");
    expect(settings::current().layered_all, "all-armor toggle changes the list policy");
    select("Head##layered4");
    frame();
    select("##piece3");
    expect(settings::current().layered_pieces[4] == 3, "all-armor list allows a wearable unowned piece");
    select("Show the Real Equipment Everywhere");
    expect(std::all_of(settings::current().layered_pieces.begin(), settings::current().layered_pieces.end(),
               [](auto p) { return p == game::layered::kReal; }),
        "reset restores every part to its real equipment independently");
    select("Head##layered4");
    frame(nullptr, true);
    select("Chest##layered0");
    frame();
    frame(nullptr, true);
    frame(nullptr, true);
    expect(!ui::layered_armor_screen_open(), "piece-list back returns to page and page back closes it");
    for (unsigned i = 0; i < before.size(); ++i)
        expect(
            memory.load8(game::kCharacter + i) == before[i], "layered UI never modifies the hunter or equipment box");
    memory.store16(game::kCharacter, 0);
    memory.store8(worn, 0);
    memory.store8(game::kEquipmentBox, 0);
    settings::current() = saved;
    settings::save();
    layer.set_interactive(false);
}

void font_menu_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    layer.set_interactive(true);
    const auto saved = settings::current();
    auto frame = [&](const char *focus = nullptr, int font_index = -1, bool back = false) {
        layer.begin_frame();
        ui::begin_panel("##font-contract", "Public font selection", "", false);
        ui::begin_content();
        if (focus) {
            auto *w = ImGui::GetCurrentWindow();
            if (font_index >= 0) ImGui::PushID(font_index);
            const auto id = w->GetID(focus);
            if (font_index >= 0) ImGui::PopID();
            ImGui::FocusWindow(w);
            ImGui::SetFocusID(id, w);
            ImGui::SetNavCursorVisible(true);
        }
        if (ui::font_list_open())
            ui::font_list(back);
        else
            ui::font_rows();
        ui::begin_footer();
        ui::hints({{ui::Control::Confirm, "Choose"}, {ui::Control::Back, "Back"}});
        ui::end_panel();
        layer.end_frame();
        renderer.present_ui(false);
    };
    auto select = [&](const char *id, int index = -1, ImGuiKey key = ImGuiKey_Space) {
        frame(id, index);
        frame(id, index);
        ImGui::GetIO().AddKeyEvent(key, true);
        frame(id, index);
        ImGui::GetIO().AddKeyEvent(key, false);
        frame();
    };
    settings::current().font = (sandbox / "unreadable-public-font.ttf").string();
    fonts::reload();
    frame();
    expect(!fonts::problem().empty(), "missing chosen font reports its actual fallback diagnostic");
    select("Font");
    expect(ui::font_list_open(), "font selector opens even when current path is not in the catalog");
    frame(nullptr, -1, true);
    expect(!ui::font_list_open() && !settings::current().font.empty(),
        "back closes font catalog without changing an unreadable chosen path");
    select("Font");
    const auto generation = fonts::generation();
    select("##default");
    expect(!ui::font_list_open() && settings::current().font.empty() && fonts::generation() == generation + 1 &&
            fonts::problem().empty(),
        "choosing Default clears the override and reloads the actual font once");
    bool done = false;
    std::vector<fonts::FontChoice> choices;
    for (int wait = 0; wait < 500 && !done; ++wait) {
        choices = fonts::catalog(done);
        if (!done) SDL_Delay(10);
    }
    expect(done && !choices.empty(), "bounded installed-font discovery finds a real usable host font");
    if (!choices.empty()) {
        select("Font");
        select("##font", 0);
        expect(!ui::font_list_open() && settings::current().font == choices[0].value && fonts::problem().empty() &&
                fonts::active_name() == choices[0].name,
            "catalog selection applies its exact face path and real displayed identity");
        const auto glyph = fonts::render(U'A', 0, 0);
        expect(glyph.width > 0 && glyph.height > 0 &&
                std::any_of(glyph.pixels.begin(), glyph.pixels.end(), [](auto a) { return a != 0; }),
            "selected face rasterizes a visible real glyph for the game's text");
        settings::current().font_weight = settings::kMaxFontWeight;
        const auto before_weight = fonts::generation();
        select("Weight", -1, ImGuiKey_RightArrow);
        expect(settings::current().font_weight == 0 && fonts::generation() == before_weight + 1,
            "font weight wraps maximum to regular and reloads glyphs once");
        select("Weight", -1, ImGuiKey_LeftArrow);
        expect(settings::current().font_weight == settings::kMaxFontWeight,
            "reverse font weight wraps regular back to maximum");
        const auto crisp = settings::current().crisp_text;
        select("Sharp Text");
        expect(settings::current().crisp_text != crisp, "sharp-text row changes actual crisp glyph policy");
        select("Sharp Text");
        expect(settings::current().crisp_text == crisp, "sharp-text round trip restores its policy");
    }
    settings::current() = saved;
    settings::save();
    fonts::reload();
    layer.set_interactive(false);
}

void terminal_audio_menu_contracts(gpu::VulkanRenderer &renderer) {
    // AudioSink is deliberately a one-shot singleton: after the existing
    // shutdown contract it cannot be reopened in this process.
    auto &sink = audio::AudioSink::instance();
    expect(!sink.has_device(), "terminal menu fixture uses the genuinely shut-down audio sink");
    const auto volume = settings::current().volume;
    ui::open_menu_over_game();
    auto frame = [&] {
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    frame();
    frame();
    auto focus = [&] {
        for (auto *window : ImGui::GetCurrentContext()->Windows)
            if (std::string_view(window->Name).find("##menu/content") != std::string_view::npos) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID("Master Volume"), window);
                ImGui::SetNavCursorVisible(true);
                ImGui::SetScrollY(window, 0);
            }
    };
    bool found = false;
    for (int tab = 0; tab < 8; ++tab) {
        focus();
        frame();
        if (GImGui->NavIdIsAlive && GImGui->NavWindow && GImGui->NavId == GImGui->NavWindow->GetID("Master Volume")) {
            found = true;
            break;
        }
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
        frame();
    }
    expect(found, "terminal Audio fixture finds its real setting independently of the remembered tab");
    focus();
    frame();
    focus();
    frame();
    focus();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, true);
    frame();
    ImGui::GetIO().AddKeyEvent(ImGuiKey_RightArrow, false);
    frame();
    expect(settings::current().volume == volume && !sink.has_device(),
        "audio menu disables gain editing after actual device teardown");
    SDL_Event back{};
    back.type = SDL_EVENT_KEY_DOWN;
    back.key.windowID = SDL_GetWindowID(renderer.window());
    back.key.key = SDLK_ESCAPE;
    back.key.scancode = SDL_SCANCODE_ESCAPE;
    back.key.down = true;
    SDL_PushEvent(&back);
    renderer.pump_events();
    SDL_Delay(110);
    frame();
    back.type = SDL_EVENT_KEY_UP;
    back.key.down = false;
    SDL_PushEvent(&back);
    renderer.pump_events();
    expect(!ui::menu_over_game() && settings::current().menu_tab == "audio" && !ui::take_quit_request(),
        "closing terminal Audio page persists its tab and resumes without a quit request");
    renderer.request_quit();
    expect(!renderer.pump_events(), "terminal renderer quit API closes its real event loop");
}

void ui_backend_lifecycle_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    auto &layer = ui::Layer::get();
    expect(layer.attach(renderer), "UI lifecycle attaches the real SDL/ImGui backend");
    auto draw = [&](const char *file) {
        const auto path = sandbox / file;
        renderer.capture_window(path);
        layer.begin_frame();
        ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, ImGui::GetIO().DisplaySize, IM_COL32(230, 20, 60, 255));
        layer.end_frame();
        renderer.present_ui(false);
        std::ifstream input(path, std::ios::binary);
        const std::vector<unsigned char> pixels{
            std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        if (pixels.size() < 54) {
            expect(false, "UI lifecycle creates an actual captured window");
            return;
        }
        const auto word = [&](std::size_t at) {
            return std::uint32_t(pixels[at]) | std::uint32_t(pixels[at + 1]) << 8 |
                std::uint32_t(pixels[at + 2]) << 16 | std::uint32_t(pixels[at + 3]) << 24;
        };
        const auto width = word(18), height = word(22), stride = (width * 3 + 3) & ~3u;
        const auto at = word(10) + std::size_t(height / 2) * stride + width / 2 * 3;
        expect(at + 2 < pixels.size() && pixels[at] == 60 && pixels[at + 1] == 20 && pixels[at + 2] == 230,
            "real UI Vulkan pipeline preserves the exact independent BGR center pixel");
    };
    draw("before-backend-shutdown.bmp");
    renderer.shutdown_ui();
    renderer.shutdown_ui();
    expect(renderer.available(), "repeated UI-only shutdown keeps the actual Vulkan device available");
    std::string error;
    expect(renderer.initialize_ui(error) && error.empty(), "UI backend reinitializes with its existing ImGui context");
    draw("after-backend-restart.bmp");
    renderer.shutdown_ui();
    renderer.shutdown_ui();
}

struct ScriptEvents {
    int key_down{}, key_up{}, mouse_down{}, mouse_up{}, finger_down{}, finger_move{}, finger_up{};
    int text{}, drops{};
    std::string typed, dropped;
};
bool watch_script(void *data, SDL_Event *event) {
    auto &seen = *static_cast<ScriptEvents *>(data);
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
        if (event->key.key == SDLK_F13) ++seen.key_down;
        break;
    case SDL_EVENT_KEY_UP:
        if (event->key.key == SDLK_F13) ++seen.key_up;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        ++seen.mouse_down;
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        ++seen.mouse_up;
        break;
    case SDL_EVENT_FINGER_DOWN:
        ++seen.finger_down;
        break;
    case SDL_EVENT_FINGER_MOTION:
        ++seen.finger_move;
        break;
    case SDL_EVENT_FINGER_UP:
        ++seen.finger_up;
        break;
    case SDL_EVENT_TEXT_INPUT:
        ++seen.text;
        seen.typed = event->text.text;
        break;
    case SDL_EVENT_DROP_FILE:
        ++seen.drops;
        seen.dropped = event->drop.data;
        break;
    default:
        break;
    }
    return true;
}
void input_script_contracts(
    gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox, bool live_input, SDL_Joystick *competitor) {
    const auto competitor_id = competitor ? SDL_GetJoystickID(competitor) : 0;
    expect(renderer.gamepad() && SDL_GetGamepadID(renderer.gamepad()) == competitor_id,
        "the first isolated virtual controller initially owns game input");
    auto &layer = ui::Layer::get();
    expect(layer.attach(renderer), "script fixture attaches the actual UI layer");
    layer.set_interactive(false);
    renderer.set_game_input(true);
    auto &controls = settings::current().controls;
    controls.keys = {};
    controls.pad = {};
    controls.keys[static_cast<int>(input::Action::Triangle)][0].inputs[0] = input::key(SDL_SCANCODE_F13);
    controls.keys[static_cast<int>(input::Action::Cross)][0].inputs[0] = input::key(SDL_SCANCODE_F14);
    controls.keys[static_cast<int>(input::Action::Circle)][0].inputs[0] = input::mouse_button(1);
    controls.pad[static_cast<int>(input::Action::Square)][0].inputs[0] = input::pad(input::PadInput::South);
    settings::current().mouse = true;
    renderer.set_pointer_free(false);
    renderer.pump_events();
    renderer.sample_pad();
    static_cast<void>(renderer.take_mouse_motion());
    ScriptEvents events;
    SDL_AddEventWatch(watch_script, &events);
    std::ostringstream log;
    auto *original = std::cout.rdbuf(log.rdbuf());
    auto tick = [&] {
        ui::script::tick();
        SDL_UpdateJoysticks();
        renderer.pump_events();
        renderer.sample_pad();
        layer.begin_frame();
        ImGui::TextUnformatted("Synthetic script contract");
        layer.end_frame();
        renderer.present_ui(false);
    };
    tick();
    expect(events.key_down == 1 && events.mouse_down == 1 && (renderer.pad().buttons & 0xb000) == 0xb000,
        "scripted key, mouse and virtual pad map to exact PSP Triangle/Circle/Square bits");
    expect(
        (renderer.pad().buttons & 0x4000u) != 0u, "physical scancode action reaches the exact bound PSP Cross control");
    const auto motion = renderer.take_mouse_motion();
    expect(motion.x == 7 && motion.y == -3, "script mouse preserves exact relative counts");
    auto *pad = renderer.gamepad();
    expect(pad && SDL_GetGamepadID(pad) != competitor_id &&
            std::string_view(SDL_GetGamepadName(pad)) == "Yakumo input script",
        "script controller takes priority over an already connected ordinary controller");
    if (competitor) {
        SDL_SetJoystickVirtualButton(competitor, SDL_GAMEPAD_BUTTON_SOUTH, true);
        SDL_UpdateJoysticks();
        renderer.pump_events();
        expect(renderer.gamepad() == pad, "ordinary pad press cannot steal an active scripted run");
        SDL_SetJoystickVirtualButton(competitor, SDL_GAMEPAD_BUTTON_SOUTH, false);
        SDL_UpdateJoysticks();
        renderer.pump_events();
    }
    expect(pad && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) == 32767,
        "script clamps an out-of-range positive axis to the SDL maximum");
    tick(); // unmapped joystick attaches, duplicate attach is idempotent
    SDL_Joystick *unmapped = nullptr;
    int count = 0;
    auto *ids = SDL_GetJoysticks(&count);
    for (int i = 0; i < count; ++i)
        if (const char *name = SDL_GetJoystickNameForID(ids[i]);
            name && std::string_view(name) == "Public script joystick")
            unmapped = SDL_OpenJoystick(ids[i]);
    SDL_free(ids);
    expect(unmapped != nullptr, "script creates its named unmapped virtual joystick");
    tick();
    expect(events.key_up == 1 && events.mouse_up == 1 && (renderer.pad().buttons & 0xb000) == 0,
        "scheduled releases clear all three held inputs after exactly two frames");
    if (unmapped) {
        expect(SDL_GetJoystickButton(unmapped, 2) && SDL_GetJoystickHat(unmapped, 0) == 3 &&
                SDL_GetJoystickAxis(unmapped, 1) == -32767,
            "unmapped script joystick applies button, diagonal hat and clamped negative axis");
    }
    tick();
    tick();
    if (unmapped) {
        expect(!SDL_GetJoystickButton(unmapped, 2) && SDL_GetJoystickHat(unmapped, 0) == SDL_HAT_CENTERED,
            "unmapped joystick button and hat release at their scheduled frame");
        SDL_CloseJoystick(unmapped);
    }
    for (int i = 6; i <= 15; ++i) tick();
    expect(events.finger_down == 3 && events.finger_move == 4 && events.finger_up == 3,
        "explicit finger, hold and three-frame swipe emit balanced touch lifecycles");
    expect(events.mouse_down == 2 && events.mouse_up == 2,
        "drag emits one balanced pointer press/release in addition to click");
    expect(events.text == 1 && events.typed == "Public UTF-8 text",
        "script text event retains its complete owned payload");
    expect(events.drops == 1 && events.dropped == (sandbox / "synthetic.zip").string() &&
            layer.take_dropped_file() == sandbox / "synthetic.zip" && !layer.take_dropped_file(),
        "script drop publishes the synthetic path exactly once");
    std::ifstream image(sandbox / "script-window.bmp", std::ios::binary);
    std::array<char, 2> magic{};
    image.read(magic.data(), magic.size());
    expect(magic == std::array<char, 2>{'B', 'M'}, "script shot writes an actual BMP window capture");
    expect(std::filesystem::exists(sandbox / "frame_9.bmp"), "unnamed shot uses its actual frame number");
    if (live_input) {
        const auto live = sandbox / "live.txt";
        {
            std::ofstream append(live, std::ios::binary | std::ios::app);
            append << "0:text Live complete\r\n0:text Partial";
        }
        for (int i = 16; i <= 20; ++i) tick();
        expect(events.text == 2 && events.typed == "Live complete", "live reader ignores an incomplete trailing line");
        {
            std::ofstream append(live, std::ios::binary | std::ios::app);
            append << " finished\r\n";
        }
        for (int i = 21; i <= 30; ++i) tick();
        expect(events.text == 3 && events.typed == "Partial finished", "live reader consumes the completed line once");
        {
            std::ofstream replace(live, std::ios::binary);
            replace << "0:text Reset\n";
        }
        for (int i = 31; i <= 40; ++i) tick();
        expect(events.text == 4 && events.typed == "Reset", "truncating the live file resets its byte offset");
        {
            std::ofstream append(live, std::ios::binary | std::ios::app);
            append << "0:quit\r\n";
        }
        for (int i = 41; i < 50; ++i) tick();
        ui::script::tick();
        expect(!renderer.pump_events(), "live quit terminates the actual renderer event loop");
    } else {
        renderer.request_quit();
        expect(!renderer.pump_events(), "static script fixture closes through the renderer quit API");
    }
    if (competitor) {
        SDL_CloseJoystick(competitor);
        SDL_DetachVirtualJoystick(competitor_id);
    }
    SDL_RemoveEventWatch(watch_script, &events);
    std::cout.rdbuf(original);
    std::cout << log.str();
    for (const char *diagnostic : {"unknown key", "unknown mouse button", "unknown button", "unknown axis",
             "no test joystick 99", "unknown joystick action", "hold needs a finger", "swipe needs a finger",
             "drag needs two positions", "unknown action"})
        expect(log.str().find(diagnostic) != std::string::npos, "malformed script action produces its diagnostic");
    expect(log.str().find("startup ignored") == std::string::npos, "live file ignores lines present before attachment");
}

void blend_fallback_contracts(const std::filesystem::path &sandbox) {
    gpu::VulkanRenderer renderer;
    psprecomp::GuestMemory memory;
    const auto start = [&] {
        std::string error;
        if (!renderer.initialize({"Blend fallback"}, error)) throw std::runtime_error(error);
        SDL_HideWindow(renderer.window());
    };
    const auto stop = [&] {
        renderer.shutdown();
        const auto state = renderer.pipeline_state_for_test();
        expect(!renderer.available() && !state.prewarm_joinable && !state.driver_cache && !state.active &&
                !state.prewarmed && !state.last,
            "shutdown releases active and background pipeline state");
    };
    const auto recovered = [&] {
        const auto state = renderer.pipeline_state_for_test();
        expect(state.refused && !renderer.gpu_interpolation_enabled() &&
                renderer.take_gpu_compat_activation() == settings::GpuCompat::Auto,
            "refusing the blend vertex stage triggers Auto and disables GPU poses");
        expect(!state.prewarm_joinable && !state.prewarmed && !state.active && !state.last && !state.driver_cache,
            "Auto joins prewarm and invalidates every cached blend pipeline");
        expect(renderer.gpu_problem().empty(), "recovered blend refusal leaves no persistent shader error");
    };
    gpu::DrawCall clear{};
    clear.primitive = gpu::PrimitiveType::Sprites;
    clear.through = clear.clear_mode = clear.has_vertex_color = true;
    clear.target.color_address = 0x04000000;
    clear.target.color_stride = clear.target.depth_stride = 512;
    clear.target.color_format = 3;
    clear.target.depth_address = 0x04088000;
    clear.vertices.resize(2);
    clear.vertices[0].position = {0, 0, 0, 1};
    clear.vertices[1].position = {480, 272, 65535, 1};
    const auto draw = [&](unsigned flags, std::uint32_t color) {
        clear.clear_flags = flags;
        for (auto &vertex : clear.vertices) vertex.color = color;
        renderer.submit(clear, memory);
    };
    const auto check_frame = [&] {
        std::vector<std::uint8_t> pixels;
        std::uint32_t width{}, height{};
        expect(renderer.present(clear.target.color_address) && renderer.read_frame(pixels, width, height) &&
                pixels.size() >= 4 && pixels[0] == 0xcc && pixels[1] == 0x66 && pixels[2] == 0x33 && pixels[3] == 255,
            "the previously refused pipeline draws exact RGBA with the ordinary vertex shader");
        expect(renderer.gpu_problem().empty(), "ordinary pipeline creation succeeds while blend refusal stays armed");
    };

    renderer.refuse_blend_pipelines_for_test();
    start();
    recovered();
    renderer.begin_frame();
    draw(7, 0xff3366cc);
    check_frame();
    stop();

    // Prime the real on-disk key list with and without depth writes.
    start();
    expect(renderer.gpu_interpolation_enabled(), "a fresh renderer can still use the blend module");
    renderer.begin_frame();
    draw(7, 0xff3366cc);
    draw(3, 0xff3366cc);
    check_frame();
    stop();
    const auto read_keys = [&] {
        std::ifstream keys(sandbox / "pipeline_keys.bin", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(keys), {});
    };
    const auto saved_keys = read_keys();
    expect(!saved_keys.empty(), "the healthy run persists pipeline keys");
    start();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (renderer.pipeline_state_for_test().prewarmed < 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    renderer.begin_frame();
    draw(7, 0xff000000);
    const auto before = renderer.pipeline_state_for_test();
    expect(before.prewarm_joinable && before.prewarmed == 1 && before.active == 1 && before.last && before.driver_cache,
        "one blend pipeline is live and another remains with prewarm");
    renderer.refuse_blend_pipelines_for_test();
    draw(1, 0xff3366cc);
    expect(renderer.gpu_interpolation_enabled() && renderer.pipeline_state_for_test().refused,
        "the in-play refusal defers switching until the frame is complete");
    renderer.present(clear.target.color_address);
    renderer.begin_frame();
    recovered();
    draw(7, 0xff000000);
    draw(1, 0xff3366cc);
    check_frame();
    stop();
    expect(read_keys() == saved_keys, "compatibility pipelines do not overwrite the healthy prewarm list");

    settings::current().gpu_interpolation = false;
    renderer.refuse_blend_pipelines_for_test();
    start();
    expect(!renderer.pipeline_state_for_test().refused && renderer.gpu_compat_status() == "Off",
        "the same refusal has no effect when GPU interpolation starts disabled");
    renderer.begin_frame();
    draw(7, 0xff3366cc);
    check_frame();
    stop();
}

void gpu_compat_notice_contracts(gpu::VulkanRenderer &renderer, const std::filesystem::path &sandbox) {
    expect(ui::attach(renderer), "GPU notice fixture attaches the production UI");
    auto &player = settings::current();
    player.menu_hint_seen = true;
    const bool in_play = [] {
        const char *value = std::getenv("MHP3RD_GPU_FAIL_PIPELINES");
        return value && std::string_view(value) == "play";
    }();
    const bool expected_enabled = player.gpu_compat == settings::GpuCompat::On ||
        (player.gpu_compat == settings::GpuCompat::Auto &&
            (std::getenv("MHP3RD_GPU_SELFTEST") || std::getenv("MHP3RD_GPU_FAIL_PIPELINES")));
    const bool muted = std::getenv("MHP3RD_NO_GPU_COMPAT_NOTICE") != nullptr;
    auto frame = [&] {
        renderer.begin_frame();
        ui::draw_over_game();
        renderer.present_ui(true);
    };
    if (in_play) {
        expect(renderer.gpu_compat_status() == "Off", "Auto starts off before the in-play pipeline failure");
        frame();
        expect(ImGui::FindWindowByName("##gpu_compat_notice") == nullptr,
            "healthy Auto startup does not announce compatibility");
        // A public triangle with an alpha function absent from the startup test
        // needs a new real GE pipeline, exercising the documented play failure.
        psprecomp::GuestMemory memory;
        gpu::DrawCall triangle{};
        triangle.primitive = gpu::PrimitiveType::Triangles;
        triangle.through = true;
        triangle.has_vertex_color = true;
        triangle.alpha_test = {true, 7, 1, 255};
        triangle.target.color_address = 0x04000000;
        triangle.target.color_stride = 512;
        triangle.target.color_format = 3;
        triangle.target.depth_address = 0x04088000;
        triangle.target.depth_stride = 512;
        triangle.depth.write_enabled = false;
        for (const auto position :
            std::array<std::array<float, 4>, 3>{{{0, 0, 1, 1}, {480, 0, 1, 1}, {0, 272, 1, 1}}}) {
            gpu::Vertex vertex;
            vertex.position = position;
            vertex.color = 0xffffffff;
            triangle.vertices.push_back(vertex);
        }
        renderer.begin_frame();
        renderer.submit(triangle, memory);
        renderer.present(triangle.target.color_address);
    }
    const auto text_path = sandbox / "gpu-compat-notice.txt";
    {
        UiTextLog log(text_path);
        frame();
    }
    const bool actual_enabled = renderer.gpu_compat_status().starts_with("On");
    expect(actual_enabled == expected_enabled, "fixture reaches the expected actual compatibility state");
    std::ifstream text_input(text_path);
    const std::string text{std::istreambuf_iterator<char>(text_input), std::istreambuf_iterator<char>()};
    auto *notice = ImGui::FindWindowByName("##gpu_compat_notice");
    const bool shown = expected_enabled && !muted;
    expect((notice && notice->Active && notice->DrawList->VtxBuffer.Size > 0) == shown,
        "notice appears for actual On/Auto activation and remains absent for Off, healthy Auto or opt-out");
    expect(!renderer.take_gpu_compat_activation(), "the UI consumes the activation exactly once");
    expect(
        !ui::menu_over_game() && !ui::take_quit_request(), "notification does not open a modal menu or request quit");
    if (shown) {
        const std::string title = player.gpu_compat == settings::GpuCompat::Auto
            ? "Yakumo: GPU Compatibility enabled automatically (Auto)"
            : "Yakumo: GPU Compatibility enabled (On)";
        expect(text.find(title) != std::string::npos && text.find("May reduce performance") != std::string::npos &&
                text.find("Video > GPU Compatibility") != std::string::npos,
            "notification displays the activation source, performance warning and the setting to review");
        const auto flags = notice->Flags;
        expect((flags & ImGuiWindowFlags_NoInputs) == ImGuiWindowFlags_NoInputs &&
                (flags & ImGuiWindowFlags_NoFocusOnAppearing) != 0,
            "compatibility notice cannot take game input or window focus");
        renderer.capture_window(sandbox / "gpu-compat-notice.bmp");
        for (int n = 0; n < 3; ++n) frame();
        expect(std::filesystem::exists(sandbox / "gpu-compat-notice.bmp"),
            "activation warning remains visible in diagnostic window captures");
        std::this_thread::sleep_for(std::chrono::milliseconds(8200));
        ui::show_note("Public notification-expiry fixture");
        for (int n = 0; n < 3; ++n) frame();
        notice = ImGui::FindWindowByName("##gpu_compat_notice");
        expect(notice && !notice->Active && !renderer.take_gpu_compat_activation(),
            "the warning expires and later frames do not restart its timer or repeat it");
    } else {
        expect(text.find("GPU Compatibility enabled") == std::string::npos,
            "no activation announcement is rendered when compatibility is not announced");
    }
    std::cout << "GPU compatibility notice capture: " << sandbox.string() << '\n';
}

}
void dual_blades_contracts(psprecomp::Runtime &runtime) {
    using namespace mhp3rd::test::combat_fixture;
    constexpr auto test = 0x0A10813Cu;
    game::GuestRam ram(runtime.memory());
    setup(ram);
    ram.store8(game::kCharacter + game::kCharacterWeapon + 1u, 16u);
    ram.store8(hunter + 0x62u, 11u);
    ram.store32(hunter + 0x27Cu, 8u);
    const auto install = [&] {
        psprecomp::FunctionRegistrationScope observe(runtime, &observe_overlay_registration);
        runtime.register_function(
            test,
            [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
                ctx.gpr[2] = 0u;
                ctx.pc = ctx.gpr[31];
            },
            "recomp_unit_direction_fixture");
    };
    const auto selects_left = [&](unsigned caller, unsigned angle, unsigned actor = hunter) {
        psprecomp::AllegrexContext ctx{};
        ctx.gpr[4] = actor;
        ctx.gpr[5] = angle;
        ctx.gpr[6] = 0x9C72u;
        ctx.gpr[31] = caller;
        expect(runtime.invoke_isolated_aot(test, ctx) && ctx.pc == caller, "direction test returns to its caller");
        return ctx.gpr[2] != 0u;
    };
    install();
    constexpr auto first = 0x0A24E76Cu;
    ram.store32(first - 8u, 0x0E84204Fu);
    ram.store32(test, 0u);
    sample_dual_blades_left(runtime, true);
    expect(!selects_left(first, 0x638Eu), "an unknown overlay retains its original direction test");
    ram.store32(test, 0x27BDFFE0u);
    sample_dual_blades_left(runtime, true);
    for (unsigned slot = 0; slot < 4; ++slot) {
        const auto caller = first + slot * 0xD880u;
        ram.store32(caller - 8u, 0x0E84204Fu);
        ram.store32(caller + 0x68u - 8u, 0x0E84204Fu);
        expect(selects_left(caller, 0x638Eu) && selects_left(caller + 0x68u, 0x5555u),
            "each local weapon slot accepts both native direction modes");
    }
    ram.store16(game::kCharacter, 0u);
    expect(selects_left(first, 0x638Eu), "a validated local actor works during a character record refresh");
    ram.store32(first - 8u, 0u);
    expect(!selects_left(first, 0x638Eu), "a different instruction at the call site uses the original predicate");
    ram.store32(first - 8u, 0x0E84204Fu);
    expect(!selects_left(first, 0x638Eu, target) && !selects_left(first, 0x5555u) && !selects_left(first + 4u, 0x638Eu),
        "foreign actors and unrelated movement use the original predicate");
    ram.store8(hunter + 0x62u, 7u);
    expect(!selects_left(first, 0x638Eu), "other weapons cannot inherit a side attack");
    ram.store8(hunter + 0x62u, 11u);
    ram.store32(hunter + 0x27Cu, 0u);
    expect(!selects_left(first, 0x638Eu), "sheathed blades do not override the direction");
    ram.store32(hunter + 0x27Cu, 8u);
    sample_dual_blades_left(runtime, false);
    expect(!selects_left(first, 0x638Eu), "releasing the swipe restores the original direction test");
    sample_dual_blades_left(runtime, true);
    install();
    expect(!selects_left(first, 0x638Eu), "reloading the overlay cancels the last gesture");
    sample_dual_blades_left(runtime, true);
    runtime.unregister_functions(test, test + 4u);
    sample_dual_blades_left(runtime, false);
    expect(!runtime.has_function(test), "releasing after unload cannot resurrect an overlay");
}
void combat_fixture_original(psprecomp::Runtime &runtime, psprecomp::AllegrexContext &ctx) {
    const auto counter = ctx.gpr[4] + 0x1ECu + (ctx.gpr[5] & 0xFFu) * 2u;
    runtime.memory().store16(counter, static_cast<std::uint16_t>(runtime.memory().load16(counter) + 15u));
    ctx.pc = ctx.gpr[31];
}
void combat_overlay_contracts(
    gpu::VulkanRenderer &renderer, psprecomp::Runtime &runtime, const std::filesystem::path &captures = {}) {
    using namespace mhp3rd::test::combat_fixture;
    const auto saved = settings::current();
    int old_width{}, old_height{};
    SDL_GetWindowSize(renderer.window(), &old_width, &old_height);
    settings::current().window_scale = 2u;
    settings::current().fullscreen = false;
    settings::current().aspect = settings::Aspect::Original;
    SDL_SetWindowSize(renderer.window(), 960, 544);
    SDL_PumpEvents();
    renderer.pump_events();
    dual_blades_contracts(runtime);
    game::GuestRam ram(runtime.memory());
    setup(ram);
    game::attach(runtime);
    game::control_context::refresh(ram);
    auto &layer = ui::Layer::get();
    ImRect bounds;
    unsigned peak_alpha{};
    const auto render = [&] {
        layer.begin_frame();
        const auto &vertices = ImGui::GetBackgroundDrawList()->VtxBuffer;
        const int before = vertices.Size;
        ui::draw_combat_overlay();
        const int count = vertices.Size - before;
        bounds = ImRect(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        peak_alpha = 0;
        for (int i = before; i < vertices.Size; ++i) {
            bounds.Add(vertices[i].pos);
            peak_alpha = std::max(peak_alpha, (vertices[i].col >> IM_COL32_A_SHIFT) & 255u);
        }
        layer.end_frame();
        renderer.present_ui(true);
        return count;
    };
    settings::current().damage_numbers = false;
    settings::current().monster_hp = settings::MonsterHp::Off;
    expect(render() == 0, "default combat information adds no draw geometry");
    settings::current().monster_hp = settings::MonsterHp::Large;
    settings::current().monster_hp_opacity = 1.f;
    const int large_vertices = render();
    expect(large_vertices > 0 && peak_alpha == 255u, "actual monster health text and bar draw at full opacity");
    const auto panel_size = bounds.GetSize();
    settings::current().monster_hp_opacity = 0.5f;
    expect(render() == large_vertices && peak_alpha >= 127u && peak_alpha <= 128u &&
            bounds.GetWidth() == panel_size.x && bounds.GetHeight() == panel_size.y,
        "half opacity dims the HP panel without resizing it");
    settings::current().monster_hp_opacity = 1.f;
    constexpr auto small = 0x09300000u;
    ram.store32(0x0A1B0AE0u + 1u * 4u, small);
    ram.store32(small + 4u, 0u);
    ram.store8(small + 0x62u, 11u);
    ram.store16(small + 0x246u, 50u);
    ram.store16(small + 0x288u, 100u);
    expect(render() == large_vertices, "Large Monsters excludes small-monster panels");
    settings::current().monster_hp = settings::MonsterHp::All;
    expect(render() > large_vertices, "All Monsters renders both large and small panels");
    ram.store32(0x0A1B0AE0u + 1u * 4u, 0u);
    settings::current().monster_hp = settings::MonsterHp::Large;
    ram.store16(target + 0x246u, 0u);
    expect(render() == 0, "dead monsters leave no health bar");
    ram.store16(target + 0x246u, 700u);
    ram.store32(target + 4u, 4u);
    expect(render() == 0, "other-area monsters leave no health bar");
    ram.store32(target + 4u, 0u);
    settings::current().monster_hp = settings::MonsterHp::Off;
    settings::current().damage_numbers = true;
    constexpr auto camera = 0x09200000u;
    ram.store32(0x08A2F958u, camera);
    for (unsigned i = 0; i < 16; ++i) {
        ram.store32(camera + 0xF50u + i * 4u, 0u);
        ram.store32(camera + 0xFD0u + i * 4u, 0u);
    }
    for (unsigned i = 0; i < 4; ++i) {
        ram.store32(camera + 0xF50u + i * 20u, std::bit_cast<std::uint32_t>(1.f));
        ram.store32(camera + 0xFD0u + i * 20u, std::bit_cast<std::uint32_t>(i == 3 ? 2.f : 0.005f));
    }
    {
        psprecomp::FunctionRegistrationScope observe(runtime, &game::combat::observe_damage_registration);
        runtime.register_function(game::combat::kApplyDamage, &combat_fixture_original, "recomp_unit_combat_fixture");
    }
    game::combat::damage_frame(runtime);
    psprecomp::AllegrexContext ctx;
    ctx.gpr[4] = target;
    ctx.gpr[5] = 4u;
    ctx.gpr[18] = collision;
    ctx.gpr[20] = hunter;
    ctx.gpr[31] = game::combat::kDamageReturn;
    expect(runtime.invoke_isolated_aot(game::combat::kApplyDamage, ctx),
        "UI fixture drives the actual production hit wrapper");
    expect(game::weapon::hunter_actor(ram) == hunter, "combat fixture has an unambiguous local hunter");
    expect(game::combat::damage_history().numbers().size() == 1u,
        "actual UI fixture captures exactly one local damage event");
    const auto projected = game::combat::project_damage(ram, {0.f, 85.f, 0.f});
    expect(
        projected && (*projected)[0] > 0.4f && (*projected)[0] < 0.6f && (*projected)[1] > 0.f && (*projected)[1] < 1.f,
        "independent synthetic camera places the hit inside the picture");
    expect(ImGui::GetIO().DisplaySize.x >= 480.f && ImGui::GetIO().DisplaySize.y >= 272.f,
        "combat text scenario has a real game-sized viewport");
    settings::current().damage_number_scale = 1.f;
    settings::current().monster_hp_opacity = 0.1f;
    const int number_vertices = render();
    const float normal_height = bounds.GetHeight();
    expect(number_vertices > 0 && peak_alpha > 26u,
        "HP panel opacity does not dim the real local hit's outlined damage text");
    settings::current().damage_number_scale = 0.5f;
    expect(render() > 0 && bounds.GetHeight() < normal_height, "minimum scale shrinks the rendered damage digits");
    settings::current().damage_number_scale = 2.f;
    expect(render() > 0 && bounds.GetHeight() > normal_height, "maximum scale enlarges the rendered damage digits");
    settings::current().damage_number_scale = 1.f;
    settings::current().monster_hp = settings::MonsterHp::Large;
    expect(runtime.invoke_isolated_aot(game::combat::kApplyDamage, ctx),
        "additional local hit invokes the original damage function");
    expect(render() > number_vertices, "HP bars and damage numbers can draw together");
    ram.store32(0x09103004u, 1u);
    game::control_context::refresh(ram);
    expect(render() == 0, "native interfaces hide all combat draw geometry");
    ram.store32(0x09103004u, 0u);
    game::control_context::refresh(ram);
    settings::current().monster_hp = settings::MonsterHp::Off;
    ram.store32(camera + 0x100Cu, std::bit_cast<std::uint32_t>(-2.f));
    expect(render() == 0, "behind-camera damage is not pinned to a screen edge");
    settings::current().damage_numbers = false;
    settings::current().monster_hp = settings::MonsterHp::Large;
    settings::current().monster_hp_x = 0.f;
    settings::current().monster_hp_y = 0.25f;
    settings::current().monster_hp_scale = 1.f;
    settings::current().monster_hp_opacity = 1.f;
    settings::current().damage_number_scale = 1.25f;
    layer.set_interactive(true);
    ScriptedUiMouse mouse(renderer.window());
    ui::open_hp_layout_editor();
    const auto editor_frame = [&](const char *focused = nullptr, bool back = false) {
        mouse.prepare_frame();
        layer.begin_frame();
        if (focused) {
            if (auto *window = ImGui::FindWindowByName("##hp_layout_editor")) {
                ImGui::FocusWindow(window);
                ImGui::SetFocusID(window->GetID(focused), window);
                ImGui::SetNavCursorVisible(true);
            }
        }
        ui::hp_layout_editor_frame(back);
        layer.end_frame();
        renderer.present_ui(true);
    };
    const auto activate = [&](const char *label, ImGuiKey key = ImGuiKey_Space) {
        editor_frame(label);
        editor_frame(label);
        ImGui::GetIO().AddKeyEvent(key, true);
        editor_frame(label);
        ImGui::GetIO().AddKeyEvent(key, false);
        editor_frame();
    };
    editor_frame();
    editor_frame();
    expect(ui::hp_layout_editor_open(), "HP editor opens with a live quest preview");
    activate("Panel Scale", ImGuiKey_RightArrow);
    expect(std::abs(settings::current().monster_hp_scale - 1.05f) < 0.001f && settings::current().monster_hp_x == 0.f &&
            settings::current().monster_hp_y == 0.25f,
        "real HP scale row changes size without changing saved position");
    activate("Panel Opacity", ImGuiKey_LeftArrow);
    expect(std::abs(settings::current().monster_hp_opacity - 0.95f) < 0.001f &&
            std::abs(settings::current().monster_hp_scale - 1.05f) < 0.001f &&
            settings::current().damage_number_scale == 1.25f,
        "the HP opacity slider leaves both scales unchanged");
    const auto picture = renderer.game_picture();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto stack = ui::combat_layout::place(
        {picture[0] * display.x, picture[1] * display.y, picture[2] * display.x, picture[3] * display.y},
        layer.font_size() * 0.65f, 1, 0.f, 0.25f, settings::current().monster_hp_scale);
    mouse.move({stack.bounds.x + 10.f, stack.bounds.y + 5.f});
    editor_frame();
    editor_frame();
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    editor_frame();
    mouse.move({stack.bounds.x + 110.f, stack.bounds.y + 65.f});
    editor_frame();
    editor_frame();
    expect(settings::current().monster_hp_x > 0.05f && settings::current().monster_hp_y > 0.25f,
        "real pointer drag moves the complete HP stack");
    auto *panel = ImGui::FindWindowByName("##hp_layout_editor");
    expect(
        panel && (panel->Flags & ImGuiWindowFlags_NoInputs) != 0, "HP editor options cannot intercept an active drag");
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    editor_frame();
    activate("Position", ImGuiKey_RightArrow);
    expect(settings::current().monster_hp_x == 0.f && settings::current().monster_hp_y == 0.f,
        "preset selection replaces a custom dragged position");
    activate("Position", ImGuiKey_LeftArrow);
    expect(settings::current().monster_hp_x == 1.f && settings::current().monster_hp_y == 1.f,
        "position presets wrap backwards to bottom right");
    activate("Horizontal Position", ImGuiKey_LeftArrow);
    activate("Vertical Position", ImGuiKey_LeftArrow);
    expect(settings::current().monster_hp_x < 1.f && settings::current().monster_hp_y < 1.f,
        "keyboard fine adjustment changes both saved axes");
    activate("Restore Panel Defaults");
    expect(settings::current().monster_hp_x == 0.5f && settings::current().monster_hp_y == 0.f &&
            settings::current().monster_hp_scale == 1.f && settings::current().monster_hp_opacity == 1.f &&
            settings::current().damage_number_scale == 1.25f,
        "panel reset restores position, size and opacity without resetting damage numbers");
    if (!captures.empty()) {
        renderer.capture_window(captures / "combat-hp-position.bmp");
        editor_frame();
        editor_frame();
        expect(std::filesystem::exists(captures / "combat-hp-position.bmp"), "HP editor capture is produced");
    }
    activate("Done");
    expect(!ui::hp_layout_editor_open(), "Done closes the HP position editor");
    ui::open_hp_layout_editor();
    editor_frame();
    editor_frame(nullptr, true);
    expect(!ui::hp_layout_editor_open(), "Back closes the HP position editor");
    layer.set_interactive(false);
    settings::current() = saved;
    game::combat::damage_frame(runtime);
    SDL_SetWindowSize(renderer.window(), old_width, old_height);
}

int run_contracts(int scripts) {
    if (scripts == 6) {
        set_environment("MHP3RD_FREE_CAMERA", "1");
        set_environment("MHP3RD_FREE_CAMERA_SPEED", "777");
        set_environment("MHP3RD_FREE_CAMERA_HIDE_HUD", "0");
    }
    const auto sandbox = std::filesystem::temp_directory_path() /
        ("yakumo-renderer-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(sandbox);
    install::set_data_directory_override(sandbox);
    set_environment("MHP3RD_FIND_CAMERA", "1");
    set_environment("MHP3RD_ADHOC_OVERLAY", "0");
    set_environment("MHP3RD_POKE_FLOAT", "0x08000120:1.25,0x08000124:-2.5,broken");
    set_environment("MHP3RD_FIND_FLOAT", "6.25");
    set_environment("MHP3RD_POKE_FOUND", "6.5");
    set_environment("MHP3RD_FIND_INT32", "1150");
    set_environment("MHP3RD_POKE_INT32", "-7");
    set_environment("MHP3RD_POKE_WHICH", "all");
    set_environment("MHP3RD_FIND_STEP", "1150");

    set_environment("MHP3RD_FIND_CAMERA_OUT", (sandbox / "camera-candidates.txt").string().c_str());
    auto &settings = settings::current();
    settings.internal_scale = 1;
    settings.window_scale = 1;
    settings.fullscreen = false;
    settings.background_gamepad = true;
    settings.frame_rate = settings::FrameRate::Fps30;
    if (scripts == 11) settings.present_mode = settings::PresentMode::Immediate;
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Keep attached hardware out of this process's deterministic virtual-pad fixtures.
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x0000/0x0000");
    if (scripts == 13) {
        blend_fallback_contracts(sandbox);
        std::filesystem::remove_all(sandbox);
        return failures ? 1 : 0;
    }
    if (scripts == 1 || scripts == 2) {
        const auto live = sandbox / "live.txt";
        {
            std::ofstream initial(live);
            initial << "0:text startup ignored\n";
        }
        if (scripts == 1)
            set_environment("MHP3RD_INPUT_LIVE", live.string().c_str());
        else
            clear_environment("MHP3RD_INPUT_LIVE");
        set_environment("MHP3RD_SCREENSHOT_DIR", sandbox.string().c_str());
        const auto script =
            std::string("bad; ;1:key F13 2;1:scan F14 2;1:mouse 7 -3;1:click left 2;1:pad a+invalid 2;") +
            "1:axis leftx 2;2:joy 4 attach Public script joystick;2:joy 4 attach;"
            "3:joy 4 button 2 2;3:joy 4 hat 3 2;3:joy 4 axis 1 -2;6:joy 4 nonsense;7:joy 4 detach;"
            "2:finger 3 down .1 .2;3:finger 3 move .2 .3;4:finger 3 up;5:hold 4 .3 .4 2;"
            "6:swipe 5 .1 .2 .6 .7 3;5:drag .1 .2 .3 .4 2;"
            "8:text Public UTF-8 text;8:drop " +
            (sandbox / "synthetic.zip").string() +
            ";8:shot script-window;9:shot;10:key NoSuchKey;10:scan NoSuchScan;10:window invalid;10:window raise;"
            "10:click invalid;10:axis invalid 1;"
            "10:joy 99 button 0;10:hold 1;10:swipe 1;10:drag 1;10:pointer malformed;10:unknown;";
        set_environment("MHP3RD_INPUT_SCRIPT", script.c_str());
    }
    SDL_Joystick *competitor = nullptr;
    if (scripts == 1 || scripts == 2) {
        set_environment("MHP3RD_PAD_FOLLOW", "1");
        expect(SDL_InitSubSystem(SDL_INIT_GAMEPAD), "competing controller initializes its real SDL subsystem");
        SDL_VirtualJoystickDesc competitor_desc{};
        SDL_INIT_INTERFACE(&competitor_desc);
        competitor_desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        competitor_desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        competitor_desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        competitor_desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
        competitor_desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
        competitor_desc.name = "Public script competing controller";
        const auto competitor_id = SDL_AttachVirtualJoystick(&competitor_desc);
        competitor = competitor_id ? SDL_OpenJoystick(competitor_id) : nullptr;
        expect(competitor != nullptr, "script fixture attaches a competing actual SDL controller");
    }
    MediaFixture fixture;
    auto *selected = active_renderer();
    if (!selected) {
        std::cerr << "Renderer unavailable\n";
        std::filesystem::remove_all(sandbox);
        return 1;
    }
    auto &renderer = *selected;
    if (scripts == 11) {
        primitive_contracts(renderer, true);
        paused_hud_menu_contracts(fixture, renderer);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        return failures ? 1 : 0;
    }
    if (scripts == 12) {
        expect(ui::Layer::get().attach(renderer), "texture menu attaches the real UI layer");
        if (ImGui::GetCurrentContext() == nullptr) return 1;
        texture_menu_contracts(renderer, sandbox);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        std::cout << (failures ? "FAIL" : "PASS") << ": texture menu (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 10) {
        actor_shadow_pixel_contracts(renderer);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        return failures ? 1 : 0;
    }
    if (scripts == 9) {
        expect(ui::Layer::get().attach(renderer), "combat mode attaches the real UI backend");
        combat_overlay_contracts(renderer, fixture.runtime, sandbox);
        renderer.shutdown();
        std::cout << "Combat overlay captures: " << sandbox.string() << '\n';
        return failures ? 1 : 0;
    }
    if (scripts == 8) {
        gpu_compat_notice_contracts(renderer, sandbox);
        renderer.shutdown();
        expect(!renderer.take_gpu_compat_activation(), "stopped renderer cannot announce an activation");
        std::cout << (failures ? "FAIL" : "PASS") << ": GPU compatibility notice (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 6) {
        expect(ui::Layer::get().attach(renderer), "QoL override fixture attaches the real UI layer");
        if (ImGui::GetCurrentContext() == nullptr) return 1;
        menu_contracts(renderer, fixture.runtime, true);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        std::cout << (failures ? "FAIL" : "PASS") << ": QoL reset overrides (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 4) {
        if (const char *gpu = std::getenv("MHP3RD_GPU_INTERPOLATION"))
            expect(settings::overridden_by("video.gpu_interpolation") &&
                    settings::current().gpu_interpolation == (std::string_view(gpu) == "1"),
                "GPU interpolation environment override sets and locks the saved option");
        if (const char *async = std::getenv("MHP3RD_ASYNC_MATCH"))
            expect(settings::overridden_by("video.async_match") &&
                    settings::current().async_match == (std::string_view(async) == "1") &&
                    renderer.async_match_enabled() ==
                        (settings::current().async_match && !renderer.gpu_compat_status().starts_with("On")),
                "matching honors both the environment override and active compatibility mode");
        primitive_contracts(renderer);
        opaque_alpha_contracts(renderer);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        std::cout << (failures ? "FAIL" : "PASS") << ": bounded renderer primitives (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 3) {
        ui_backend_lifecycle_contracts(renderer, sandbox);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        std::cout << (failures ? "FAIL" : "PASS") << ": UI lifecycle (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 1 || scripts == 2) {
        input_script_contracts(renderer, sandbox, scripts == 1, competitor);
        renderer.shutdown();
        std::filesystem::remove_all(sandbox);
        std::cout << (failures ? "FAIL" : "PASS") << ": input script (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (const char *compat = std::getenv("MHP3RD_GPU_COMPAT"); compat && std::string_view(compat) == "on")
        expect(renderer.gpu_compat_status().rfind("On", 0) == 0,
            "compatibility variant initializes the actual conservative renderer path");
    auto &diagnostic_memory = fixture.runtime.memory();
    diagnostic_memory.store32(0x08000140, std::bit_cast<std::uint32_t>(6.25f));
    diagnostic_memory.store32(0x08000144, std::bit_cast<std::uint32_t>(6.25f));
    diagnostic_memory.store32(0x08000160, 1150);
    diagnostic_memory.store32(0x08000164, 1150);
    if (scripts == 5) {
        render_contracts(renderer);
        primitive_contracts(renderer);
        screenshot_contracts(renderer, sandbox);
        renderer.shutdown();
        std::cout << "Performance overlay captures: " << sandbox.string() << '\n';
        std::cout << (failures ? "FAIL" : "PASS") << ": performance renderer (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    if (scripts == 7) {
        IsolatedTouchPointer isolate_pointer;
        for (const auto kind :
            {SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_WHEEL}) {
            SDL_Event physical{};
            physical.type = kind;
            expect(!SDL_PushEvent(&physical), "physical pointer cannot replace scripted touch coordinates");
        }
        render_contracts(renderer);
        tab_drag_contracts(renderer, sandbox);
        touch_menu_footer_contracts(renderer, sandbox);
        hud_editor_contracts(renderer);
        hud_gamepad_contracts(renderer);
        touch_editor_contracts(renderer, sandbox);
        menu_touch_widget_contracts(renderer, sandbox);
        menu_navigation_improvements_contracts(renderer, sandbox);
        footer_readability_contracts(renderer, sandbox);
        touch_event_contracts(renderer);
        auto &player = settings::current();
        player.touch_layout = settings::TouchLayout::Psp;
        player.touch_psp = input::touch::default_psp_layout();
        auto &layer = ui::Layer::get();
        layer.set_interactive(true);
        ui::open_touch_editor();
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::touch_editor_frame(false);
            layer.end_frame();
            renderer.present_ui(true);
        }
        renderer.capture_window(sandbox / "psp-editor.bmp");
        for (int frame = 0; frame < 3 && renderer.window_capture_pending(); ++frame) {
            layer.begin_frame();
            ui::touch_editor_frame(false);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "psp-editor.bmp"), "PSP editor capture shows the actual UI");
        layer.begin_frame();
        ui::touch_editor_frame(true);
        layer.end_frame();
        renderer.present_ui(true);
        player.touch_layout = settings::TouchLayout::Action;
        player.touch_action = input::touch::default_action_layout();
        ui::open_touch_editor();
        renderer.capture_window(sandbox / "action-editor.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::touch_editor_frame(false);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(
            std::filesystem::exists(sandbox / "action-editor.bmp"), "Action editor capture includes the R3 crosshair");
        layer.begin_frame();
        ui::touch_editor_frame(true);
        layer.end_frame();
        renderer.present_ui(true);
        touch_context(game::control_context::Scene::Quest);
        player.touch_layout = settings::TouchLayout::Adaptive;
        player.touch_adaptive = input::touch::default_adaptive_layout();
        game::BufferRam identity(game::kCharacter, game::kCharacterWeapon + game::kEquipmentRecord);
        identity.store16(game::kCharacter, 0xFF34);
        identity.store8(game::kCharacter + game::kCharacterWeapon, 1);
        identity.store8(game::kCharacter + game::kCharacterWeapon + 1, 12);
        identity.store16(game::kCharacter + game::kCharacterWeapon + 2, 1);
        game::weapon::refresh(identity);
        layer.set_interactive(false);
        renderer.capture_window(sandbox / "adaptive-controls.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::draw_adaptive_controls(renderer.adaptive_touch_controls(), 0.7f, SDL_GetTicks());
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-controls.bmp"), "Adaptive Long Sword selector is captured");
        // Public visual reference sheet: the selector drawn by the real UI backend.
        renderer.capture_window(sandbox / "adaptive-attack-pad.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            const float radius = std::min(size.x / 8.f, size.y / 5.5f);
            using Direction = input::touch::AttackDirection;
            const Direction directions[] = {Direction::Pending, Direction::Primary, Direction::Up, Direction::Left,
                Direction::Down, Direction::Right};
            const char *labels[] = {"Idle", "Hold", "Up", "Left", "Down", "Right"};
            for (int i = 0; i < 6; ++i) {
                const input::touch::Point centre{size.x * ((i % 3 + .5f) / 3.f), size.y * ((i / 3 + .5f) / 2.f)};
                auto thumb = centre;
                if (directions[i] == Direction::Up) thumb.y -= radius * .28f;
                if (directions[i] == Direction::Down) thumb.y += radius * .28f;
                if (directions[i] == Direction::Left) thumb.x -= radius * .28f;
                if (directions[i] == Direction::Right) thumb.x += radius * .28f;
                ui::ElementLook look;
                look.opacity = .9f;
                look.held = i != 0;
                ui::draw_adaptive_element(
                    list, input::touch::AdaptiveElement::Attack, {centre, radius, radius}, thumb, look, directions[i]);
                list->AddText({centre.x - 12.f, centre.y + radius * 1.3f}, IM_COL32(235, 225, 205, 255), labels[i]);
            }
            bool finite = true;
            for (const auto &vertex : list->VtxBuffer)
                finite &= std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y);
            expect(finite, "attack pad directions produce finite draw geometry");
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-attack-pad.bmp"), "attack pad visual reference captured");
        renderer.capture_window(sandbox / "adaptive-selector-surfaces.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            using E = input::touch::AdaptiveElement;
            using P = input::touch::AttackProfile;
            using D = input::touch::AttackDirection;
            using M = input::touch::AdaptiveMode;
            using W = input::touch::WeaponPosture;
            const E elements[] = {E::Attack, E::Attack, E::Special, E::Special, E::Attack, E::Special};
            const P profiles[] = {P::LongSword, P::LongSword, P::SwordAndShield, P::SwordAndShield, P::Off, P::Off};
            const D directions[] = {D::None, D::Up, D::None, D::Left, D::None, D::None};
            const char *labels[] = {
                "Attack / Idle", "Attack / Up", "Guard / Idle", "Guard / Left", "Fallback", "Fallback R"};
            const float radius = std::min(size.x / 9.f, size.y / 7.f);
            for (int i = 0; i < 6; ++i) {
                const input::touch::Point c{size.x * ((i % 3 + .5f) / 3.f), size.y * ((i / 3 + .5f) / 2.f)};
                const input::touch::Point thumb{c.x, c.y - (i == 1 ? radius * .22f : 0.f)};
                ui::ElementLook look;
                look.opacity = 1;
                look.held = i == 1 || i == 3;
                ui::draw_adaptive_element(list, elements[i], {c, radius, radius}, thumb, look, directions[i], M::Quest,
                    W::Drawn, profiles[i]);
                list->AddText({c.x - radius, c.y + radius * 1.45f}, IM_COL32(235, 225, 205, 255), labels[i]);
            }
            // Unknown weapon controls must match the same ordinary PSP keys
            // used by interfaces, rather than silently borrowing Long Sword art.
            for (E e : {E::Attack, E::Special}) {
                const input::touch::Point c{size.x * .5f, size.y * .5f};
                ui::ElementLook look;
                look.opacity = 1;
                const int begin = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, e, {c, radius, radius}, c, look, D::None, M::Quest, W::Drawn, P::Off);
                const int middle = list->VtxBuffer.Size;
                ui::draw_adaptive_element(
                    list, e, {c, radius, radius}, c, look, D::None, M::Interface, W::Unknown, P::Off);
                const int end = list->VtxBuffer.Size;
                bool same = middle - begin == end - middle;
                for (int i = 0; same && i < middle - begin; ++i) {
                    const auto &a = list->VtxBuffer[begin + i];
                    const auto &b = list->VtxBuffer[middle + i];
                    same = std::abs(a.pos.x - b.pos.x) < .01f && std::abs(a.pos.y - b.pos.y) < .01f && a.col == b.col;
                }
                expect(same, "unknown weapon art matches ordinary PSP Triangle/R");
                // Keep the comparison out of the visual sheet.
                for (int i = begin; i < end; ++i) list->VtxBuffer[i].pos = {-1000, -1000};
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-selector-surfaces.bmp"),
            "attack/guard/fallback sheet captured");

        renderer.capture_window(sandbox / "adaptive-combo-arrows.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            const char *labels[] = {"Idle", "Combo Window", "Recovery", "Unknown"};
            const std::optional<std::uint8_t> masks[] = {0x1Cu, 0x7Cu, 0u, std::nullopt};
            const float radius = std::min(size.x / 10.f, size.y / 7.f);
            int counts[4]{};
            for (int i = 0; i < 4; ++i) {
                // Same origin for reliable draw-geometry comparison, translated afterward.
                const input::touch::Point c{size.x * .25f, size.y * .25f};
                const float x = size.x * (i % 2) * .5f, y = size.y * (i / 2) * .5f;
                ui::ElementLook look;
                look.opacity = 1;
                look.available = masks[i];
                const int first = list->VtxBuffer.Size;
                look.opacity = .35f; // Low global opacity must not hide the direction hints.
                ui::draw_adaptive_element(list, input::touch::AdaptiveElement::Attack, {c, radius, radius}, c, look,
                    i == 1 ? input::touch::AttackDirection::Right : input::touch::AttackDirection::None,
                    input::touch::AdaptiveMode::Quest, input::touch::WeaponPosture::Drawn,
                    input::touch::AttackProfile::LongSword);
                counts[i] = list->VtxBuffer.Size - first;
                bool north = false, south = false, west = false, east = false;
                bool bright = false, outline = false, gold = false;
                for (int v = first; v < list->VtxBuffer.Size; ++v) {
                    const auto &vertex = list->VtxBuffer[v];
                    const float dx = vertex.pos.x - c.x, dy = vertex.pos.y - c.y;
                    if (std::max(std::abs(dx), std::abs(dy)) > radius * 1.05f) {
                        north |= dy < -radius;
                        south |= dy > radius;
                        west |= dx < -radius;
                        east |= dx > radius;
                        const auto rgb = vertex.col & ~IM_COL32_A_MASK;
                        const auto alpha = (vertex.col & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT;
                        bright |= rgb == (IM_COL32(241, 237, 216, 255) & ~IM_COL32_A_MASK) && alpha >= 210;
                        gold |= rgb == (IM_COL32(255, 211, 138, 255) & ~IM_COL32_A_MASK) && alpha >= 210;
                        outline |= rgb == (IM_COL32(8, 14, 17, 255) & ~IM_COL32_A_MASK) && alpha >= 210;
                    }
                    list->VtxBuffer[v].pos.x += x;
                    list->VtxBuffer[v].pos.y += y;
                }
                expect(north == (i < 2) && south == (i < 2) && west == (i == 1) && east == (i == 1),
                    "only available direction chevrons extend outside the stick circle");
                expect(bright == (i < 2) && outline == (i < 2) && gold == (i == 1),
                    "external hints retain a dark outline, readable light strokes and selected gold at low opacity");
                list->AddText({c.x + x - radius, c.y + y + radius * 1.45f}, IM_COL32(235, 225, 205, 255), labels[i]);
            }
            expect(counts[1] > counts[0] && counts[0] > counts[2] && counts[2] == counts[3],
                "combo/idle add four/two direction hints; busy and unknown add none");
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-combo-arrows.bmp"), "live-choice arrow reference captured");
        renderer.capture_window(sandbox / "adaptive-bow-toggle.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            list->AddRectFilled({0, 0}, size, IM_COL32(35, 44, 43, 255));
            const char *names[] = {
                "Normal: Melee + Arc", "Aim: Swipe Up / Arc", "Left Fire: Swipe Up / Arc", "Tap: Aim On / Off"};
            const float r = std::min(size.x / 9.f, size.y / 6.f);
            using E = input::touch::AdaptiveElement;
            const E elements[] = {E::Attack, E::Attack, E::LeftFire, E::Special};
            for (unsigned i = 0; i < 4; ++i) {
                const input::touch::Point c{size.x * ((i % 2) + .5f) / 2.f, size.y * ((i / 2) + .5f) / 2.f};
                ui::ElementLook look;
                look.opacity = 1;
                look.bow_aiming = i != 0;
                const float radius = i == 2 ? r * .65f : r;
                const bool arc = (i == 1 || i == 2) && frame != 1;
                look.held = arc || i == 3;
                const input::touch::Point thumb{c.x, c.y - (arc ? radius * .28f : 0.f)};
                const int first = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, elements[i], {c, radius, radius}, thumb, look,
                    arc ? input::touch::AttackDirection::Up : input::touch::AttackDirection::None,
                    input::touch::AdaptiveMode::Quest, input::touch::WeaponPosture::Drawn,
                    input::touch::AttackProfile::Bow);
                bool north = false, south = false, west = false, east = false, bright = false;
                for (int v = first; v < list->VtxBuffer.Size; ++v) {
                    const auto &vertex = list->VtxBuffer[v];
                    const float dx = vertex.pos.x - c.x, dy = vertex.pos.y - c.y;
                    if (std::max(std::abs(dx), std::abs(dy)) <= radius * 1.05f) continue;
                    north |= dy < -radius;
                    south |= dy > radius;
                    west |= dx < -radius;
                    east |= dx > radius;
                    const auto rgb = vertex.col & ~IM_COL32_A_MASK;
                    bright |=
                        rgb == (IM_COL32(arc ? 255 : 241, arc ? 211 : 237, arc ? 138 : 216, 255) & ~IM_COL32_A_MASK);
                }
                expect(north == (i < 3) && !south && !west && !east && bright == (i < 3),
                    "Bow selectors show only a readable up arrow, including both aimed fire sticks");
                const auto text = ImGui::CalcTextSize(names[i]);
                list->AddText(
                    {c.x - text.x * .5f, std::min(c.y + r * 1.2f, size.y - text.y - 4)}, IM_COL32_WHITE, names[i]);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(
            std::filesystem::exists(sandbox / "adaptive-bow-toggle.bmp"), "Bow toggle and both fire surfaces captured");
        renderer.capture_window(sandbox / "adaptive-dpad-cross.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            // Neutral reference background makes the continuous silhouette and opacity readable.
            list->AddRectFilled({0, 0}, size, IM_COL32(35, 44, 43, 255));
            const std::uint16_t states[] = {0, 0x10, 0x30, 0x80};
            const char *labels[] = {"Idle", "Up", "Diagonal", "Low Opacity"};
            const float r = std::min(size.x / 9.f, size.y / 6.f);
            for (unsigned i = 0; i < 4; ++i) {
                const input::touch::Point c{size.x * ((i % 2) + .5f) / 2.f, size.y * ((i / 2) + .5f) / 2.f};
                ui::ElementLook look;
                look.opacity = i == 3 ? .35f : 1.f;
                look.directions = states[i];
                ui::draw_adaptive_element(list, input::touch::AdaptiveElement::DPad, {c, r, r}, c, look);
                const auto extent = ImGui::CalcTextSize(labels[i]);
                list->AddText(
                    {c.x - extent.x * .5f, std::min(c.y + r * 1.2f, size.y - extent.y - 4)}, IM_COL32_WHITE, labels[i]);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-dpad-cross.bmp"),
            "continuous Adaptive D-pad reference captured");
        renderer.capture_window(sandbox / "adaptive-all-weapons.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            list->AddRectFilled({0, 0}, size, IM_COL32(35, 44, 43, 255));
            using P = input::touch::AttackProfile;
            using E = input::touch::AdaptiveElement;
            const P profiles[] = {
                P::HuntingHorn, P::Lance, P::Gunlance, P::SwitchAxe, P::LightBowgun, P::HeavyBowgun, P::Bow, P::Bow};
            const char *names[] = {
                "Hunting Horn", "Lance", "Gunlance", "Switch Axe", "Light Bowgun", "Heavy Bowgun", "Bow", "Coatings"};
            const float r = std::min(size.x / 16.f, size.y / 10.f);
            for (unsigned i = 0; i < 8; ++i) {
                const input::touch::Point c{size.x * ((i % 4) + .5f) / 4.f, size.y * ((i / 4) + .5f) / 2.f};
                ui::ElementLook look;
                look.opacity = 1;
                using D = input::touch::AttackDirection;
                using N = game::weapon::HornNote;
                if (i == 0) {
                    if (frame == 0) look.horn_notes = game::weapon::HornNotes{N::White, N::Blue, N::Red};
                    if (frame == 1) look.horn_notes = game::weapon::HornNotes{N::Purple, N::Red, N::Blue};
                    look.uncertain = 1u << static_cast<unsigned>(D::Left);
                }
                const int first = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, i == 7 ? E::Alternate : E::Attack, {c, r, r}, c, look,
                    i == 0 && frame == 1 ? D::Up : D::None, input::touch::AdaptiveMode::Quest,
                    input::touch::WeaponPosture::Drawn, profiles[i]);
                expect(list->VtxBuffer.Size > first + 30, "new weapon and ammunition controls render vector geometry");
                if (i == 0) {
                    const auto red = IM_COL32(255, 96, 96, 255);
                    const auto blue = IM_COL32(99, 141, 255, 255);
                    const auto plain = IM_COL32(241, 237, 216, 255);
                    const auto note1 = frame == 0 ? IM_COL32_WHITE : frame == 1 ? IM_COL32(211, 147, 255, 255) : plain;
                    const auto note2 = frame == 0 ? blue : frame == 1 ? red : plain;
                    const auto note3 = frame == 0 ? red : frame == 1 ? blue : plain;
                    bool tap = false, up = false, down = false, left = false, right = false;
                    for (int v = first; v < list->VtxBuffer.Size; ++v) {
                        const auto &vertex = list->VtxBuffer[v];
                        if (!(vertex.col & IM_COL32_A_MASK)) continue;
                        const auto rgb = vertex.col | IM_COL32_A_MASK;
                        if (vertex.pos.x < c.x - r * 1.1f)
                            left |= rgb == note3;
                        else if (vertex.pos.x > c.x + r * 1.1f)
                            right |= rgb == note2;
                        else if (vertex.pos.y < c.y - r * 1.1f)
                            up |= rgb == note3;
                        else if (vertex.pos.y > c.y + r * 1.1f)
                            down |= rgb == note2;
                        else
                            tap |= rgb == note1;
                    }
                    expect(tap && up && down && left && right,
                        "the horn glyph and both arrow pairs retain note order across swaps, selection and fallback");
                }
                for (int v = first; v < list->VtxBuffer.Size; ++v) {
                    const auto q = list->VtxBuffer[v].pos;
                    expect(std::isfinite(q.x) && std::isfinite(q.y) && std::abs(q.x - c.x) < r * 1.6f &&
                            std::abs(q.y - c.y) < r * 1.6f,
                        "new weapon icons and arrows remain inside bounded render geometry");
                }
                const auto extent = ImGui::CalcTextSize(names[i]);
                list->AddText(
                    {c.x - extent.x * .5f, std::min(c.y + r * 1.5f, size.y - extent.y - 4)}, IM_COL32_WHITE, names[i]);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-all-weapons.bmp"), "new weapon layout reference captured");
        renderer.capture_window(sandbox / "adaptive-weapon-actions.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            list->AddRectFilled({0, 0}, size, IM_COL32(35, 44, 43, 255));
            using P = input::touch::AttackProfile;
            using E = input::touch::AdaptiveElement;
            using D = input::touch::AttackDirection;
            struct ActionSample {
                P profile;
                E element;
                const char *name;
                bool aiming{};
            };
            constexpr ActionSample samples[] = {{P::HuntingHorn, E::Special, "Recital"},
                {P::Lance, E::Special, "Lance Guard"}, {P::Gunlance, E::Special, "Gunlance Guard"},
                {P::SwitchAxe, E::Special, "Morph"}, {P::LightBowgun, E::Special, "Quick Aim", true},
                {P::HeavyBowgun, E::Special, "Scope Flick"}, {P::LightBowgun, E::LeftFire, "Light Fire", true},
                {P::HeavyBowgun, E::LeftFire, "Heavy Fire", true}, {P::LightBowgun, E::Scope, "Scope"},
                {P::HeavyBowgun, E::Reload, "Reload"}};
            const float r = std::min(size.x / 16.f, size.y / 10.f);
            for (unsigned i = 0; i < std::size(samples); ++i) {
                const auto &sample = samples[i];
                const input::touch::Point c{size.x * ((i % 5) + .5f) / 5.f, size.y * ((i / 5) + .5f) / 2.f};
                ui::ElementLook look;
                look.opacity = 1;
                look.bow_aiming = sample.aiming;
                const bool fire = sample.element == E::LeftFire;
                const bool blocked = fire && frame == 1;
                const bool mixed = fire && frame == 2 && sample.profile == P::HeavyBowgun;
                if (blocked) look.available = 0;
                if (mixed) {
                    look.uncertain = 1u << static_cast<unsigned>(D::Left);
                    look.available = look.uncertain | (1u << static_cast<unsigned>(D::Up));
                }
                const int first = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, sample.element, {c, r, r}, c, look, D::None,
                    input::touch::AdaptiveMode::Quest, input::touch::WeaponPosture::Drawn, sample.profile);
                bool up = false, down = false, left = false, right = false;
                unsigned up_alpha = 0, left_alpha = 0;
                for (int v = first; v < list->VtxBuffer.Size; ++v) {
                    const auto &vertex = list->VtxBuffer[v];
                    const auto pos = vertex.pos;
                    // Compare the brightest part of each stroke, excluding its dark outline and antialias fringe.
                    if (mixed && ((vertex.col >> IM_COL32_R_SHIFT) & 255u) > 100u) {
                        const unsigned alpha = (vertex.col & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT;
                        if (pos.y < c.y - r * 1.1f) up_alpha = std::max(up_alpha, alpha);
                        if (pos.x < c.x - r * 1.1f) left_alpha = std::max(left_alpha, alpha);
                    }
                    up |= pos.y < c.y - r * 1.1f;
                    down |= pos.y > c.y + r * 1.1f;
                    left |= pos.x < c.x - r * 1.1f;
                    right |= pos.x > c.x + r * 1.1f;
                }
                if (mixed)
                    expect(left_alpha > 0 && left_alpha < up_alpha,
                        "an uncertain swipe remains visible but dimmer than a confirmed direction");
                const bool lance = sample.profile == P::Lance;
                const bool scope_flick = sample.element == E::Special && sample.profile == P::HeavyBowgun;
                const bool left_flick =
                    lance || sample.profile == P::Gunlance || (fire && !blocked && sample.profile == P::HeavyBowgun);
                expect(list->VtxBuffer.Size > first && up == (lance || scope_flick || (fire && !blocked)) && !down &&
                        left == left_flick && right == lance,
                    "shield, scope, reload and duplicate fire arrows match the active gestures");
                const auto extent = ImGui::CalcTextSize(sample.name);
                list->AddText({c.x - extent.x * .5f, c.y + r * 1.5f}, IM_COL32_WHITE, sample.name);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-weapon-actions.bmp"), "secondary action sheet captured");
        const auto hub_capture = sandbox / "adaptive-hub-prompts.bmp";
        renderer.capture_window(hub_capture);
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            list->AddRectFilled({0, 0}, size, IM_COL32(35, 44, 43, 255));
            using H = input::touch::HubPrompt;
            using E = input::touch::AdaptiveElement;
            struct Sample {
                H prompt;
                E element;
                const char *label;
                bool destination{};
            };
            constexpr Sample samples[] = {
                {H::Hall, E::Interact, "Online"},
                {H::Hall, E::Evade, "Offline"},
                {H::HallOffline, E::Interact, "Offline Only"},
                {H::None, E::Alternate, "Talk"},
                {H::Door, E::Evade, "Destination", true},
                {H::None, E::Interact, "Interact"},
                {H::Door, E::Interact, "Door"},
                {H::Home, E::Interact, "Home"},
                {H::Farm, E::Interact, "Farm"},
                {H::Departure, E::Interact, "Depart"},
                {H::Training, E::Interact, "Training"},
                {H::Save, E::Interact, "Save"},
                {H::ItemBox, E::Interact, "Item Box"},
                {H::QuestBoard, E::Interact, "Quests"},
                {H::Bookshelf, E::Interact, "Bookshelf"},
                {H::CompanionBoard, E::Interact, "Palico"},
                {H::HotSpring, E::Interact, "Hot Spring"},
                {H::Change, E::Interact, "Change"},
            };
            const float r = std::min(size.x / 16.f, size.y / 10.f);
            for (unsigned i = 0; i < std::size(samples); ++i) {
                const auto &sample = samples[i];
                const input::touch::Point c{size.x * ((i % 6) + .5f) / 6.f, size.y * ((i / 6) + .42f) / 3.f};
                ui::ElementLook look;
                look.opacity = 1;
                look.hub_prompt = sample.prompt;
                look.hub_destination = sample.destination;
                const int first = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, sample.element, {c, r, r}, c, look, input::touch::AttackDirection::None,
                    input::touch::AdaptiveMode::Hub);
                bool glyph = false, upper_left = false, upper_right = false;
                for (int v = first; v < list->VtxBuffer.Size; ++v) {
                    const auto &vertex = list->VtxBuffer[v];
                    if (vertex.col != IM_COL32(241, 237, 216, 255)) continue;
                    glyph = true;
                    if (vertex.pos.y < c.y - .15f * r) {
                        upper_left |= vertex.pos.x < c.x - .3f * r;
                        upper_right |= vertex.pos.x > c.x + .3f * r;
                    }
                }
                expect(glyph, "each hub prompt draws an ivory glyph inside its button");
                if (sample.destination)
                    expect(upper_left && upper_right, "the destination map spans both upper corners");
                const auto extent = ImGui::CalcTextSize(sample.label);
                list->AddText({c.x - extent.x * .5f, c.y + r * 1.1f}, IM_COL32_WHITE, sample.label);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        SDL_Surface *sheet = SDL_LoadBMP(install::path_to_utf8(hub_capture).c_str());
        expect(sheet != nullptr, "Adaptive hub prompt capture is readable");
        if (sheet) {
            // The first row starts with Online, Offline and the offline-only entrance.
            // Check both arms of the X away from its centre, allowing antialiasing.
            const auto red_quadrants = [&](int column) {
                const int cx = (2 * column + 1) * sheet->w / 12;
                const int cy = sheet->h * 14 / 100;
                const int reach = std::min(sheet->w / 36, sheet->h / 24);
                unsigned quadrants = 0;
                for (int y = -reach; y <= reach; ++y)
                    for (int x = -reach; x <= reach; ++x) {
                        if (std::abs(x) < reach / 3 || std::abs(y) < reach / 3) continue;
                        Uint8 red, green, blue, alpha;
                        if (SDL_ReadSurfacePixel(sheet, cx + x, cy + y, &red, &green, &blue, &alpha) &&
                            red > green + 70 && red > blue + 70)
                            quadrants |= 1u << ((x > 0 ? 1 : 0) + (y > 0 ? 2 : 0));
                    }
                return quadrants;
            };
            expect(red_quadrants(0) == 0, "online Wi-Fi has no red cross");
            expect(red_quadrants(1) == 15 && red_quadrants(2) == 15, "both offline icons have a complete red X");
            SDL_DestroySurface(sheet);
        }
        renderer.capture_window(sandbox / "adaptive-three-weapons.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            using E = input::touch::AdaptiveElement;
            using P = input::touch::AttackProfile;
            const P profiles[] = {P::Hammer, P::DualBlades, P::GreatSword, P::Hammer, P::DualBlades, P::GreatSword};
            const char *labels[] = {"Hammer", "Dual Blades", "Great Sword", "Hold / Release Charge",
                "Demon Mode Toggle", "Hold / Release Guard"};
            const float r = std::min(size.x / 12.f, size.y / 7.f);
            for (int i = 0; i < 6; ++i) {
                const input::touch::Point c{size.x * ((i % 3) + .5f) / 3.f, size.y * ((i / 3) + .5f) / 2.f};
                ui::ElementLook look;
                look.opacity = 1;
                look.held = i == 3 || i == 5;
                const int begin = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, i < 3 ? E::Attack : E::Special, {c, r, r}, c, look,
                    input::touch::AttackDirection::None, input::touch::AdaptiveMode::Quest,
                    input::touch::WeaponPosture::Drawn, profiles[i]);
                bool up = false, down = false, left = false, right = false;
                for (int v = begin; v < list->VtxBuffer.Size; ++v) {
                    const auto pos = list->VtxBuffer[v].pos;
                    up |= pos.y < c.y - r * 1.05f;
                    down |= pos.y > c.y + r * 1.05f;
                    left |= pos.x < c.x - r * 1.05f;
                    right |= pos.x > c.x + r * 1.05f;
                }
                expect(up == (i == 1 || i == 2) && down == (i == 2) && left == (i == 1 || i == 2) && right == (i < 3),
                    "GS/Hammer/DB gesture legends match supported routes; charge and mode buttons advertise no flicks");
                const auto extent = ImGui::CalcTextSize(labels[i]);
                list->AddText({c.x - extent.x * .5f, c.y + r * 1.45f}, IM_COL32_WHITE, labels[i]);
            }
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(
            std::filesystem::exists(sandbox / "adaptive-three-weapons.bmp"), "GS/Hammer/DB control reference captured");
        renderer.capture_window(sandbox / "adaptive-item-actions.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            using Posture = input::touch::WeaponPosture;
            const auto size = ImGui::GetIO().DisplaySize;
            const Posture postures[] = {Posture::Sheathed, Posture::Drawn, Posture::Unknown, Posture::Drawn};
            const char *labels[] = {"Use Item", "Sheathe", "Unknown / Fallback", "SnS: Use Item While Drawn"};
            std::vector<ImVec2> geometry[4];
            for (int i = 0; i < 4; ++i) {
                // Compare identical pixel origins: concave tessellation and text
                // clipping can differ when the same glyph starts on another subpixel.
                const input::touch::Point centre{size.x * .5f, size.y / 8.f};
                const float row_offset = size.y * i / 4.f;
                const float r = std::min(size.y / 18.f, size.x / 12.f);
                ui::ElementLook look;
                look.opacity = 1;
                const int begin = list->VtxBuffer.Size;
                ui::draw_adaptive_element(list, input::touch::AdaptiveElement::ItemBar,
                    {centre, r, r * input::touch::kItemBarAspect}, centre, look, input::touch::AttackDirection::None,
                    input::touch::AdaptiveMode::Quest, postures[i],
                    i == 3 ? input::touch::AttackProfile::SwordAndShield : input::touch::AttackProfile::LongSword);
                for (int v = begin; v < list->VtxBuffer.Size; ++v) {
                    const auto point = list->VtxBuffer[v].pos;
                    geometry[i].push_back({point.x - centre.x, point.y - centre.y});
                    list->VtxBuffer[v].pos.y += row_offset;
                }
                list->AddText({centre.x - r * 3, centre.y + row_offset + r * 1.3f}, IM_COL32_WHITE, labels[i]);
            }
            const auto same_shape = [](const auto &a, const auto &b) {
                if (a.size() != b.size()) return false;
                for (std::size_t i = 0; i < a.size(); ++i)
                    if (std::abs(a[i].x - b[i].x) > .01f || std::abs(a[i].y - b[i].y) > .01f) return false;
                return true;
            };
            expect(!same_shape(geometry[0], geometry[1]), "drawn item fallback visibly indicates sheathing");
            expect(same_shape(geometry[0], geometry[2]), "unknown posture preserves the ordinary item fallback");
            expect(same_shape(geometry[0], geometry[3]), "drawn SnS item strip retains the use-item icon");
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-item-actions.bmp"), "item posture actions captured");
        input::touch::AdaptiveControls village;
        const auto village_size = ImGui::GetIO().DisplaySize;
        village.set_mode(input::touch::AdaptiveMode::Hub);
        village.set_layout(input::touch::default_adaptive_layout(input::touch::AdaptiveMode::Hub),
            {0, 0, village_size.x, village_size.y}, 1);
        renderer.capture_window(sandbox / "adaptive-village.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::draw_adaptive_controls(village, 1, 0);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(!village.visible(input::touch::AdaptiveElement::Evade), "village capture omits the X button");
        input::touch::AdaptiveControls sheathed_controls;
        sheathed_controls.set_layout(
            input::touch::default_adaptive_layout(), {0, 0, village_size.x, village_size.y}, 1);
        sheathed_controls.set_weapon_posture(input::touch::WeaponPosture::Sheathed);
        renderer.capture_window(sandbox / "adaptive-sheathed.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::draw_adaptive_controls(sheathed_controls, 1, 0);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(sheathed_controls.visible(input::touch::AdaptiveElement::Evade) &&
                sheathed_controls.visible(input::touch::AdaptiveElement::Special),
            "sheathed layout capture keeps sprint and evade separate");
        input::touch::AdaptiveControls commands;
        const auto window_size = ImGui::GetIO().DisplaySize;
        commands.set_layout(input::touch::default_adaptive_layout(), {0, 0, window_size.x, window_size.y}, 1);
        commands.finger_down(1, commands.placed(input::touch::AdaptiveElement::Pause).centre, 0);
        renderer.capture_window(sandbox / "adaptive-commands.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::draw_adaptive_controls(commands, 1, 0);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-commands.bmp"),
            "compact utility panel captured with readable labels");
        renderer.capture_window(sandbox / "adaptive-weapon-icons.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            auto *list = ImGui::GetBackgroundDrawList();
            const auto size = ImGui::GetIO().DisplaySize;
            using P = input::touch::AttackProfile;
            using E = input::touch::AdaptiveElement;
            const P profiles[] = {P::LongSword, P::GreatSword, P::SwordAndShield, P::DualBlades, P::Hammer};
            const E elements[] = {E::Attack, E::Special, E::Evade, E::Alternate, E::Interact};
            for (unsigned row = 0; row < 5; ++row) {
                for (unsigned col = 0; col < 5; ++col) {
                    const input::touch::Point c{size.x * (col + .5f) / 5.f, size.y * (row + .5f) / 5.f};
                    const float r = std::min(size.x / 13.f, size.y / 13.f);
                    ui::ElementLook look;
                    look.opacity = 1;
                    const int before = list->VtxBuffer.Size;
                    ui::draw_adaptive_element(list, elements[col], {c, r, r}, c, look,
                        input::touch::AttackDirection::None, input::touch::AdaptiveMode::Quest,
                        input::touch::WeaponPosture::Drawn, profiles[row]);
                    expect(list->VtxBuffer.Size > before, "every weapon/action icon produces visible geometry");
                }
            }
            for (const auto &v : list->VtxBuffer)
                expect(std::isfinite(v.pos.x) && std::isfinite(v.pos.y), "baked icons have finite coordinates");
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-weapon-icons.bmp"), "weapon icon runtime sheet captured");
        layer.set_interactive(true);
        ui::open_touch_editor();
        renderer.capture_window(sandbox / "adaptive-editor.bmp");
        for (int frame = 0; frame < 3; ++frame) {
            layer.begin_frame();
            ui::touch_editor_frame(false);
            layer.end_frame();
            renderer.present_ui(true);
        }
        expect(std::filesystem::exists(sandbox / "adaptive-editor.bmp"), "Adaptive editor has its own layout capture");
        layer.begin_frame();
        ui::touch_editor_frame(true);
        layer.end_frame();
        renderer.present_ui(true);
        identity.store16(game::kCharacter, 0);
        game::weapon::refresh(identity);
        renderer.shutdown();
        std::cout << "Touch controls captures: " << sandbox.string() << '\n';
        std::cout << (failures ? "FAIL" : "PASS") << ": touch UI (" << failures << " failures)\n";
        return failures ? 1 : 0;
    }
    expect(ui::take_screenshot().empty(), "UI screenshot without a presented game target reports no picture");
    unavailable_renderer_contracts(sandbox);
    layered_armor_ui_contracts(renderer, fixture.runtime);
    media_renderer_contracts(fixture, renderer);
    render_contracts(renderer);
    primitive_contracts(renderer);
    screenshot_contracts(renderer, sandbox);
    held_frame_contracts(renderer, sandbox);
    const auto screenshot_path = ui::take_screenshot();
    screenshot::finish_writes();
    std::ifstream png_input(screenshot_path, std::ios::binary);
    const std::vector<unsigned char> png{std::istreambuf_iterator<char>(png_input), std::istreambuf_iterator<char>()};
    png_input.close();
    expect(!screenshot_path.empty() && png.size() > 24 && png[0] == 137 && png[1] == 'P' && png[2] == 'N' &&
            png[3] == 'G' && png[16] == 0 && png[17] == 0 && png[18] == 1 && png[19] == 224 && png[20] == 0 &&
            png[21] == 0 && png[22] == 1 && png[23] == 16,
        "UI screenshot saves an actual PNG with the native game frame dimensions");
    screenshot::finish_writes();
    const auto screenshot_directory = screenshot::folder();
    std::filesystem::remove_all(screenshot_directory);
    {
        std::ofstream blocked(screenshot_directory);
        blocked << "Not a directory";
    }
    std::ostringstream screenshot_log;
    auto *original_log = std::cout.rdbuf(screenshot_log.rdbuf());
    const auto failed_capture = ui::take_screenshot();
    screenshot::finish_writes();
    std::cout.rdbuf(original_log);
    std::cout << screenshot_log.str();
    expect(!failed_capture.empty() && !std::filesystem::exists(failed_capture) &&
            std::filesystem::is_regular_file(screenshot_directory) &&
            screenshot_log.str().find("[screenshot] not saved:") != std::string::npos,
        "queued UI screenshot reports asynchronous write failure and preserves the blocking file");
    std::filesystem::remove(screenshot_directory);
    camera_probe_contracts(renderer, sandbox);
    opaque_alpha_contracts(renderer);
    free_camera_lifecycle_contracts();
    keyboard_contracts(renderer);
    input_capture_contracts(renderer);
    widget_and_browser_contracts(renderer, sandbox);
    file_browser_boundary_contracts(renderer, sandbox);
    focused_widget_contracts(renderer);
    font_menu_contracts(renderer, sandbox);
    tab_drag_contracts(renderer, sandbox);
    menu_contracts(renderer, fixture.runtime);
    setup_screen_contracts(renderer, sandbox);
    texture_pack_screen_contracts(renderer, sandbox);
    translation_screen_contracts(renderer, sandbox);
    save_screen_contracts(renderer, sandbox);
    mods_screen_contracts(renderer, sandbox, fixture.runtime);
    bindings_editor_contracts(renderer);
    hud_editor_contracts(renderer);
    hud_gamepad_contracts(renderer);
    touch_editor_contracts(renderer, sandbox);
    menu_touch_widget_contracts(renderer, sandbox);
    menu_navigation_improvements_contracts(renderer, sandbox);
    footer_readability_contracts(renderer, sandbox);
    touch_event_contracts(renderer);
    scripted_mouse_contracts(renderer);
    virtual_gamepad_contracts(renderer);
#if defined(MHP3RD_DEBUG_MENU)
    {
        game::GuestRam ram(fixture.runtime.memory());
        clear_environment("MHP3RD_DEVICE_TEST");
        clear_environment("PSPRECOMP_COUNT_PC");
        auto pc_result = debug::run_command(ram, "pcstats");
        expect(pc_result.size() == 1u && pc_result[0].find("before startup") != std::string::npos,
            "unarmed PC profiling remains explicitly unavailable instead of an empty success claim");
        auto cheat_result = debug::run_command(ram, "cheat health on");
        expect(cheat_result.size() == 1u && cheat_result[0] == "cheat health on" && debug::held_cheats().health,
            "the command file switches a held cheat");
        cheat_result = debug::run_command(ram, "cheat wings on");
        expect(cheat_result.size() == 1u && cheat_result[0].rfind("usage: cheat", 0) == 0u,
            "an unknown cheat answers with its usage");
        debug::run_command(ram, "cheat health off");
        expect(!debug::held_cheats().health, "and switches it off again");
        const auto untouched = ram.load32(0x09FAC8D4u);
        auto encounter_result = debug::run_command(ram, "encounter status");
        expect(encounter_result.size() == 1u && encounter_result[0].find("\"phase\":\"idle\"") != std::string::npos,
            "encounter status is a read-only structured result without a test-mode mutation grant");
        encounter_result = debug::run_command(ram, "encounter start unknown");
        expect(encounter_result[0].find("usage:") != std::string::npos,
            "unknown encounter presets are refused before any request or guest write");
        debug::run_command(ram, "encounter start barioth");
        const auto refused = debug::recent_log();
        expect(!refused.empty() &&
                refused.back().find("explicit developer device-test mode required") != std::string::npos &&
                ram.load32(0x09FAC8D4u) == untouched,
            "console encounter mutation requires the exact test-mode gate and preserves guest memory on refusal");
        auto result = debug::run_command(ram, "observe 41");
        expect(result.size() == 1 && result[0].find("unavailable") != std::string::npos,
            "structured observations require explicit developer test mode");
        set_environment("MHP3RD_DEVICE_TEST", "0");
        result = debug::run_command(ram, "observe 41");
        expect(result[0].find("unavailable") != std::string::npos,
            "an explicit zero keeps developer observation mode off");
        set_environment("MHP3RD_DEVICE_TEST", "1");
        debug::run_command(ram, "encounter start barioth-tundra");
        const auto unavailable = debug::recent_log();
        expect(!unavailable.empty() &&
                unavailable.back().find("original quest/native corpus unavailable") != std::string::npos,
            "public synthetic artifacts cannot pretend to prepare an unavailable real-game encounter");
        result = debug::run_command(ram, "observe 42");
        expect(result.size() == 1 && result[0].find("\"request\":42") != std::string::npos &&
                result[0].find("\"clock_us\":" + std::to_string(kernel().now_us())) != std::string::npos &&
                result[0].find("\"vblanks\":" + std::to_string(kernel().vblank_count())) != std::string::npos &&
                result[0].find("\"photo\":false") != std::string::npos,
            "readbacks report actual kernel clocks and photo state rather than command acknowledgement");
        result = debug::run_command(ram, "observe 43 perf");
        expect(result[0].find("\"frame_ms\":[") != std::string::npos &&
                result[0].find("\"speed_percent\":") != std::string::npos &&
                result[0].find("\"frame_sequence\":" + std::to_string(perf::history_sequence())) != std::string::npos,
            "explicit performance readback includes measured frame history and guest speed");
        const auto &measured = perf::last_second();
        for (const auto &[name, value] :
            std::initializer_list<std::pair<const char *, double>>{{"guest_ms", measured.guest_ms},
                {"render_ms", measured.render_ms}, {"wait_ms", measured.wait_ms}, {"pacing_ms", measured.pacing_ms},
                {"ge_draws", measured.draws}, {"recorded_draws", measured.recorded_draws},
                {"render_passes", measured.passes}, {"target_copies", measured.copies},
                {"vertex_mib", measured.vertex_mib}, {"index_mib", measured.index_mib},
                {"requested_rate", measured.requested_rate}, {"running_rate", measured.frame_rate}})
            expect(result[0].find(std::string("\"") + name + "\":" + std::to_string(value)) != std::string::npos,
                "performance observation preserves the actual component timing and workload counters");
        expect(result[0].find(std::string("\"gpu_valid\":") + (measured.gpu_valid ? "true" : "false")) !=
                    std::string::npos &&
                result[0].find(std::string("\"gpu_ms\":") +
                    (measured.gpu_valid ? std::to_string(measured.gpu_avg_ms) : "null")) != std::string::npos,
            "unavailable GPU timestamps remain unknown instead of reporting a zero-cost GPU");
        clear_environment("MHP3RD_DEVICE_TEST");
    }
#endif
    audio_device_contracts();
    combat_overlay_contracts(renderer, fixture.runtime);
    terminal_audio_menu_contracts(renderer);
    constexpr std::uint32_t list = 0x08810000;
    fixture.runtime.memory().store32(list, 0x0C000000u); // END
    const auto enqueue = [&] { return fixture.call("sceGe_user", "sceGeListEnQueue", {list, 0, 0xffffffff, 0}); };
    const auto held = ge_replay_run_count();
    expect(enqueue() > 0 && ge_replay_run_count() == held + 1, "renderer adds a new list to the replay history");
    renderer.shutdown();
    expect(enqueue() > 0 && ge_replay_run_count() == held + 1, "stopped renderer does not capture another list");
    expect(
        fixture.call("sceDisplay", "sceDisplaySetFrameBuf", {0x04000000, 512, 3, 1}) == 0 && ge_replay_run_count() == 0,
        "headless flip discards both the interrupted recording and the previous frame");
    std::vector<std::uint8_t> stopped_pixels;
    std::uint32_t stopped_width = 0, stopped_height = 0;
    expect(!renderer.available() && !renderer.pump_events() && !renderer.present(0x04000000) &&
            !renderer.read_frame(stopped_pixels, stopped_width, stopped_height) &&
            !renderer.capture_frame(sandbox / "stopped-frame.bmp") &&
            !std::filesystem::exists(sandbox / "stopped-frame.bmp"),
        "real renderer teardown removes availability and prevents new presentation or captures");
    std::filesystem::remove_all(sandbox);
    std::cout << (failures ? "FAIL" : "PASS") << ": renderer/UI (" << failures << " failures)\n";
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    try {
        int mode = 0;
        if (argc > 1) {
            if (std::string_view(argv[1]) == "--input-script")
                mode = 1;
            else if (std::string_view(argv[1]) == "--input-script-static")
                mode = 2;
            else if (std::string_view(argv[1]) == "--ui-lifecycle")
                mode = 3;
            else if ((std::string_view(argv[1]) == "--texture-cache" || std::string_view(argv[1]) == "--primitives"))
                mode = 4;
            else if (std::string_view(argv[1]) == "--perf-overlay")
                mode = 5;
            else if (std::string_view(argv[1]) == "--qol-overrides")
                mode = 6;
            else if (std::string_view(argv[1]) == "--touch-controls")
                mode = 7;
            else if (std::string_view(argv[1]) == "--gpu-compat-notice")
                mode = 8;
            else if (std::string_view(argv[1]) == "--combat-overlay")
                mode = 9;
            else if (std::string_view(argv[1]) == "--actor-shadows")
                mode = 10;
            else if (std::string_view(argv[1]) == "--hud-preview")
                mode = 11;
            else if (std::string_view(argv[1]) == "--texture-menu")
                mode = 12;
            else if (std::string_view(argv[1]) == "--blend-fallback")
                mode = 13;
            else {
                std::cerr << "FAIL: unknown test mode\n";
                return 2;
            }
        }
        return run_contracts(mode);
    } catch (const std::exception &error) {
        std::cerr << "FAIL: test fixture exception: " << error.what() << '\n';
        return 1;
    }
}
