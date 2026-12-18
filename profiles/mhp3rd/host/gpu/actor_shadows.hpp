#pragma once

#include "gpu/ge_state.hpp"
#include <array>
#include <vector>

namespace mhp3rd::settings {
enum class ShadowQuality;
}

namespace mhp3rd::gpu {
// Per guest frame. The GE submits posed meshes before the ground decals.
// The original draw is returned whenever a replacement cannot be made.
class ActorShadows {
public:
    static constexpr unsigned kMaxResolution = 128;
    using Row = std::array<std::uint64_t, 2>;
    using Position = std::array<float, 3>;
    struct Silhouette {
        std::array<Row, kMaxResolution> mask{};
        Position corner{}, step_x{}, step_z{};
        unsigned size{}, opacity{};
        unsigned soft{};
        // A sparse height correction, independent of mask resolution.
        static constexpr unsigned divisions = 4;
        std::array<std::array<float, divisions + 1>, divisions + 1> lift{};
        bool curved{};
        float border() const { return soft ? .5f - soft : 0.f; }
        float extent() const { return size - 2.f * border(); }
        float lift_at(float x, float z) const;
        bool operator==(const Silhouette &) const = default;
    };
    // One byte of opacity per sample. Rows are packed in whole 32-bit words.
    struct Coverage {
        unsigned width{};
        std::array<std::uint8_t, (kMaxResolution + 6) * (kMaxResolution + 8)> pixels;
        unsigned stride() const { return (width + 3u) & ~3u; }
        unsigned bytes() const { return stride() * width; }
    };
    void begin_frame(settings::ShadowQuality quality, unsigned soft_edges = 0, unsigned opacity = 100,
        bool contact = false, bool use_mask = false);
    const Silhouette *silhouette(const DrawCall &draw) const { return &draw == &mesh_ ? &silhouette_ : nullptr; }
    // Both masks are in actor-local space. Transform interpolation moves the root.
    static void blend(
        const Silhouette &from, const Silhouette &to, float t, std::vector<Vertex> &out, Coverage *coverage = nullptr);
    static void quad(const Silhouette &from, const Silhouette &to, float t, std::vector<Vertex> &out);
    const Coverage *coverage(const DrawCall &draw) const {
        return silhouette(draw) && use_mask_ ? &coverage_ : nullptr;
    }
    // Optional second draw for the game's own footprint under the dynamic shadow.
    const DrawCall *contact() const { return has_contact_ ? &footprint_ : nullptr; }
    const DrawCall *prepare(const DrawCall &call);
    // Flush after the game's decals and ripples, before the screen-space HUD.
    const DrawCall *next_water_shadow(const RenderTarget &target);

private:
    using Point = std::array<float, 2>;
    using Triangle = std::array<Point, 3>;
    struct Water {
        unsigned remaining{}, fade{};
        float ripple_y{};
    };
    struct Actor {
        std::array<float, 3> origin{};
        std::array<float, 16> view{};
        RenderTarget target{};
        std::array<float, 16> projection{};
        ViewportState viewport{};
        FogState fog{};
        Water water{};
        Point direction{}, minimum{}, maximum{};
        float grid_size{};
        std::uint32_t surface{};
        std::vector<Triangle> triangles;
        bool incomplete{}, drawn{};
    };
    struct FloorFace {
        Position a;
        Point ab, ac, slope;
        float inverse_area;
        bool height_at(float x, float z, float &height) const;
    };
    struct FloorPatch {
        Position center;
        std::uint32_t target{};
        unsigned last_used{}, last_scan{};
        std::vector<FloorFace> faces;
        bool fit_slope(const Position &point, Position &plane) const;
        void conform(const Position &origin, Silhouette &shape) const;
    };
    std::vector<FloorPatch> floor_;
    unsigned frame_{};
    bool scan_floor_{};
    void collect_floor(const DrawCall &call);
    const FloorPatch *fit_floor(const DrawCall &decal, const Position &origin, Position &plane);
    void collect(const DrawCall &call);
    bool project(
        Actor &actor, const DrawCall &decal, const Position &ground, const FloorPatch *patch, bool water = false);
    struct Grid {
        Position origin;
        Point minimum;
        float size;
        std::uint32_t surface;
        Water water;
    };
    Grid *previous_grid(const Actor &actor);
    void stabilize(Actor &actor, bool water);
    bool water_pending_{}, had_water_{};
    void ripple(const DrawCall &call);
    std::array<Grid, 32> previous_{};
    std::size_t grids_{};
    std::array<Actor, 32> actors_{};
    std::size_t count_{}, total_{};
    unsigned resolution_{};
    unsigned soft_edges_{};
    unsigned opacity_{100};
    Silhouette silhouette_;
    bool use_mask_{};
    Coverage coverage_;
    bool contact_enabled_{}, has_contact_{};
    DrawCall footprint_;
    DrawCall mesh_;
};
} // namespace mhp3rd::gpu
