#pragma once
#include <cstdint>
#include <optional>
namespace mhp3rd::game { class Ram; }
namespace mhp3rd::game::control_context {
enum class Scene : std::uint8_t { Unknown, Hub, Quest };
enum class HubPrompt : std::uint8_t {
    None, Hall, HallOffline, Door, Home, Farm, Departure, Training, Save, ItemBox, QuestBoard, Bookshelf,
    CompanionBoard, HotSpring, Change, Soaking
};
// Talk and the nearby object are independent. An empty snapshot means the
// player can walk freely, whereas nullopt keeps both legacy actions available.
struct HubActions {
    HubPrompt prompt{HubPrompt::None};
    bool talk{};
    bool destination{};
    bool operator==(const HubActions &) const = default;
};
struct Context {
    Scene scene{Scene::Unknown};
    bool interface_open{true};
    std::optional<HubActions> hub{};
    bool operator==(const Context &) const = default;
};
// Read-only snapshot at the original game flip. Unknown/loading/title states
// use interface controls; no input, camera or HUD visibility is inferred.
[[nodiscard]] Context read(const Ram &ram);
bool refresh(const Ram &ram);
[[nodiscard]] Context current();
} // namespace mhp3rd::game::control_context
