// GE contracts against bounded synthetic display lists and vertex data.
#include "gpu/ge_state.hpp"
#include "gpu/actor_shadows.hpp"
#include "settings/settings.hpp"
#include <algorithm>
#include "perf/frame_stats.hpp"

#include <array>
#include <cstdlib>
#include <sstream>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

// Timing instrumentation is outside the GE contract under test.
namespace mhp3rd::perf {
bool alternate_off(NewPath) {
    return false;
}
bool split_enabled() noexcept {
    return false;
}
std::uint64_t split_ticks() noexcept {
    return 0;
}
void add_split(Split, std::uint64_t) noexcept {}
}
namespace {
using namespace mhp3rd::gpu;
int failures{};
constexpr std::uint32_t list = 0x08001000u, vertices = 0x08008000u, indices = 0x08009000u;
void expect(bool ok, const char *message) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}
bool near(float a, float b) {
    return std::fabs(a - b) < 0.00001f;
}
std::uint32_t command(std::uint32_t op, std::uint32_t data = 0) {
    return (op << 24) | (data & 0xffffffu);
}
std::uint32_t f24(float value) {
    return std::bit_cast<std::uint32_t>(value) >> 8;
}
void store(psprecomp::GuestMemory &m, std::uint32_t address, const std::vector<std::uint32_t> &words) {
    for (std::size_t i = 0; i < words.size(); ++i) m.store32(address + static_cast<std::uint32_t>(i) * 4, words[i]);
}
void floats(psprecomp::GuestMemory &m, std::uint32_t address, float x, float y, float z) {
    m.store32(address, std::bit_cast<std::uint32_t>(x));
    m.store32(address + 4, std::bit_cast<std::uint32_t>(y));
    m.store32(address + 8, std::bit_cast<std::uint32_t>(z));
}
void execute(GeState &ge, psprecomp::GuestMemory &m, std::vector<std::uint32_t> words) {
    words.push_back(command(0x0c));
    store(m, list, words);
    bool finished = false;
    expect(ge.execute(m, list, 0, finished) == list + words.size() * 4, "END returns next command address");
    expect(finished, "END finishes list");
}
std::vector<std::uint32_t> setup(std::uint32_t type = 3u << 7) {
    return {command(0x10, 0x080000), command(0x12, type), command(1, vertices & 0xffffff)};
}
void mirrored_vram_vertices_and_indices() {
    psprecomp::GuestMemory memory;
    constexpr std::uint32_t boundary_vertex = 0x041ffff8u;
    floats(memory, boundary_vertex, 1.25f, -2.5f, 3.75f);
    std::vector<Vertex> decoded;
    expect(decode_vertices(memory, boundary_vertex, 3u << 7, 1, decoded) == 12 && decoded.size() == 1 &&
            decoded[0].position == std::array<float, 4>{1.25f, -2.5f, 3.75f, 1},
        "noncontiguous EDRAM vertex preserves float components across its physical wrap");
    floats(memory, vertices, 1, 2, 3);
    floats(memory, vertices + 12, 4, 5, 6);
    for (std::uint32_t format = 1; format <= 3; ++format) {
        constexpr std::uint32_t index_at = 0x041fffffu;
        const std::uint32_t count = format == 1 ? 2 : 1;
        if (format == 1) {
            memory.store8(index_at, 0);
            memory.store8(index_at + 1, 1);
        } else if (format == 2)
            memory.store16(index_at, 1);
        else
            memory.store32(index_at, 1);
        GeState state;
        DrawCall result;
        state.set_draw_sink([&](const DrawCall &draw) { result = draw; });
        auto words = setup((3u << 7) | (format << 11));
        words.push_back(command(0x10, 0x040000));
        words.push_back(command(2, index_at & 0xffffff));
        words.push_back(command(4, count));
        execute(state, memory, words);
        expect(result.vertices.size() == count && result.indices.size() == count && !result.vertices.empty() &&
                result.vertices.back().position == std::array<float, 4>{4, 5, 6, 1},
            "8/16/32-bit GE indices wrapping EDRAM resolve the real RAM vertices");
        if (count == 2)
            expect(result.indices == std::vector<std::uint16_t>{0, 1},
                "wrapped byte indices retain their actual draw order");
        else
            expect(result.indices == std::vector<std::uint16_t>{0},
                "wrapped wide index is rebased to its one decoded vertex");
    }
}
void control_flow() {
    psprecomp::GuestMemory m;
    GeState ge;
    std::vector<std::uint32_t> events;
    ge.set_signal_sink([&](std::uint32_t signal, std::uint32_t pc) {
        events.push_back(signal);
        events.push_back(pc);
    });
    store(m, list, {command(0x10, 0x080000), command(0x0a, 0x1020), command(0x0f, 0x12345), command(0x0c)});
    store(m, list + 32, {command(0x0e, 0x23456), command(0x0b)});
    bool done = true;
    expect(ge.execute(m, list, list + 4, done) == list + 4 && !done, "stall stops before command");
    expect(ge.execute(m, list + 4, 0, done) == list + 16 && done, "CALL returns and END finishes");
    expect(events == std::vector<std::uint32_t>({0x3456, list + 36, 0x12345, list + 12}),
        "SIGNAL and FINISH mask values and use next PC");
    execute(ge, m, {command(0x0b), command(0x09, 0xffffff), command(0x05), command(0x06), command(0xff)});
    expect(
        ge.unhandled_command_count() == 3, "unsupported curves/commands counted; empty RET and conditional jump safe");
    expect(ge.execute(m, 0, 0, done) == 0 && !done, "invalid command address does not finish");
    execute(ge, m, {command(0x10, 0), command(0x14), command(0x08, 12), command(0xff)});
    expect(ge.unhandled_command_count() == 3, "ORIGIN-relative jump skips intervening command");
}
void bounded_list_and_offset_contracts() {
    psprecomp::GuestMemory memory;
    GeState state;
    bool finished = true;
    store(memory, list, {command(0x10, 0x080000), command(0x08, 0x001004)});
    expect(state.execute(memory, list, 0, finished) == list + 4 && !finished,
        "self-jumping display list exhausts its instruction budget without hanging or claiming END");
    floats(memory, vertices, 10, 20, 30);
    DrawCall result;
    state.set_draw_sink([&](const DrawCall &draw) { result = draw; });
    execute(state, memory,
        {command(0x10, 0x080000), command(0x13, 0x40), command(0x00), command(0xcb), command(0x12, 3u << 7),
            command(1, (vertices - 0x4000) & 0xffffff), command(4, 1)});
    expect(result.vertices.size() == 1 && result.vertices[0].position == std::array<float, 4>{10, 20, 30, 1},
        "OFFSET_ADDR adds to BASE when resolving actual vertex memory");
}
void vertex_formats() {
    psprecomp::GuestMemory m;
    std::vector<Vertex> out;
    expect(vertex_format(0).stride == 0, "empty vertex type has no storage");
    expect(decode_vertices(m, vertices, 0, 1, out) == 0, "empty format cannot decode");
    for (std::uint32_t component = 1; component <= 3; ++component)
        for (bool through : {false, true}) {
            const auto type = component | (component << 5) | (component << 7) | (through ? 1u << 23 : 0);
            const auto layout = vertex_format(type);
            const auto size = component == 1 ? 1u : component == 2 ? 2u : 4u;
            auto put = [&](std::uint32_t at, float value) {
                if (component == 1)
                    m.store8(at, static_cast<std::uint8_t>(static_cast<int>(value)));
                else if (component == 2)
                    m.store16(at, static_cast<std::uint16_t>(static_cast<int>(value)));
                else
                    m.store32(at, std::bit_cast<std::uint32_t>(value));
            };
            put(vertices + layout.texcoord_offset, component == 1 ? 192 : component == 2 ? 49152 : 1.5f);
            put(vertices + layout.texcoord_offset + size, component == 1 ? 64 : component == 2 ? 16384 : 0.5f);
            for (std::uint32_t axis = 0; axis < 3; ++axis) {
                put(vertices + layout.normal_offset + axis * size, axis == 0 ? -64 : 0);
                put(vertices + layout.position_offset + axis * size, axis == 0 ? -64 : axis == 2 ? -1 : 32);
            }
            expect(decode_vertices(m, vertices, type, 1, out) == layout.stride,
                "public vertex layout matches consumed stride");
            expect(out.size() == 1, "one decoded vertex");
            if (out.empty()) continue;
            const float scale = component == 1 ? 128.f : component == 2 ? 32768.f : 1.f;
            expect(near(out[0].normal[0], -64.f / scale), "signed normal normalized by sign-bit magnitude");
            expect(near(out[0].position[0], through ? -64.f : -64.f / scale), "transformed/through position units");
            expect(near(out[0].position[2],
                       through && component == 2 ? 65535.f
                           : through             ? -1.f
                                                 : -1.f / scale),
                "through16 Z is unsigned");
            expect(
                near(out[0].texcoord[0], component == 2 && through ? 49152.f : 1.5f), "UV upper half remains unsigned");
        }
    for (std::uint32_t color = 4; color <= 7; ++color) {
        const auto type = (color << 2) | (3u << 7);
        auto layout = vertex_format(type);
        m.store32(vertices + layout.color_offset, 0xffffffff);
        floats(m, vertices + layout.position_offset, 1, 2, 3);
        decode_vertices(m, vertices, type, 1, out);
        expect(out[0].color == 0xffffffff, "all color layouts expand white");
    }
    // Two bones with unequal translation and weights; normals must not translate.
    std::array<float, 96> bones{};
    for (int bone = 0; bone < 8; ++bone) {
        bones[bone * 12] = bones[bone * 12 + 4] = bones[bone * 12 + 8] = 1;
    }
    bones[9] = 10;
    bones[21] = 20;
    for (std::uint32_t weight = 1; weight <= 3; ++weight) {
        const auto type = (weight << 9) | (1u << 14) | (3u << 5) | (3u << 7);
        auto layout = vertex_format(type);
        if (weight == 1) {
            m.store8(vertices, 32);
            m.store8(vertices + 1, 96);
        } else if (weight == 2) {
            m.store16(vertices, 8192);
            m.store16(vertices + 2, 24576);
        } else {
            m.store32(vertices, std::bit_cast<std::uint32_t>(0.25f));
            m.store32(vertices + 4, std::bit_cast<std::uint32_t>(0.75f));
        }
        floats(m, vertices + layout.normal_offset, 1, 0, 0);
        floats(m, vertices + layout.position_offset, 2, 3, 4);
        decode_vertices(m, vertices, type, 1, out, bones.data());
        expect(near(out[0].position[0], 19.5f) && near(out[0].normal[0], 1),
            "bone blend weights positions and leaves normals untranslated");
    }
    const auto morph = (3u << 7) | (1u << 18);
    floats(m, vertices, 1, 2, 3);
    floats(m, vertices + 12, 9, 9, 9);
    floats(m, vertices + 24, 4, 5, 6);
    expect(decode_vertices(m, vertices, morph, 2, out) == 24, "morph target count multiplies vertex stride");
    expect(out.size() == 2 && near(out[1].position[0], 4), "morph stride reaches next vertex");
}
void draws() {
    psprecomp::GuestMemory m;
    for (std::uint32_t i = 0; i < 8; ++i) floats(m, vertices + i * 12, static_cast<float>(i), 2, 3);
    for (std::uint32_t index_type = 0; index_type < 4; ++index_type) {
        GeState ge;
        std::vector<DrawCall> calls;
        ge.set_draw_sink([&](const DrawCall &call) { calls.push_back(call); });
        auto words = setup((3u << 7) | (index_type << 11));
        if (index_type) {
            words.push_back(command(2, indices & 0xffffff));
            for (std::uint32_t i = 0; i < 6; ++i) {
                auto value = std::array<std::uint32_t, 6>{4, 2, 3, 5, 3, 4}[i];
                if (index_type == 1)
                    m.store8(indices + i, static_cast<std::uint8_t>(value));
                else if (index_type == 2)
                    m.store16(indices + i * 2, static_cast<std::uint16_t>(value));
                else
                    m.store32(indices + i * 4, value);
            }
        }
        words.push_back(command(4, (3u << 16) | 3));
        words.push_back(command(4, (3u << 16) | 3));
        execute(ge, m, words);
        expect(calls.size() == 2, "successive PRIM commands emit draws");
        if (calls.size() != 2) continue;
        expect(calls[0].world[0] == 1 && calls[0].projection[15] == 1, "default matrices identity");
        if (index_type) {
            expect(calls[0].indices == std::vector<std::uint16_t>({2, 0, 1}),
                "indices rebased to lowest referenced vertex");
            expect(calls[1].index_address ==
                    indices +
                        3 *
                            (index_type == 1          ? 1
                                    : index_type == 2 ? 2
                                                      : 4),
                "indexed prim advances index pointer");
            expect(calls[1].vertex_address == vertices && calls[1].vertices[0].position[0] == 3,
                "indexed prim retains shared vertex base");
        } else
            expect(calls[1].vertex_address == vertices + 36 && calls[1].vertices[0].position[0] == 3,
                "nonindexed prim consumes vertices");
        expect(ge.draw_count() == 2 && ge.vertex_count() == 6, "draw and referenced-vertex counters");
    }
    GeState ge;
    int calls = 0, hooks = 0;
    ge.set_draw_sink([&](const DrawCall &d) {
        ++calls;
        expect(d.raw_count == 3 && d.raw_stride == 12 && d.raw_vertices != nullptr,
            "raw draw exposes contiguous original bytes");
        expect(d.vertices.empty(), "raw-only draw avoids CPU decode");
    });
    ge.set_raw_vertices(true);
    ge.set_view_hook([&](DrawCall &) { ++hooks; });
    auto words = setup();
    words.push_back(command(4, (3u << 16) | 3));
    execute(ge, m, words);
    expect(calls == 1 && hooks == 1, "transformed raw draw invokes view hook");
    ge.set_draw_sink([&](const DrawCall &d) {
        ++calls;
        expect(d.vertices.size() == 3, "raw comparison decodes same vertices");
    });
    ge.set_raw_vertices(true, true);
    execute(ge, m, words);
    ge.set_draw_sink([&](const DrawCall &) { ++calls; });
    auto bad = setup();
    bad.push_back(command(4, 0));
    bad.push_back(command(0x10, 0));
    bad.push_back(command(1, 0xffffff));
    bad.push_back(command(4, 3));
    execute(ge, m, bad);
    expect(calls == 2, "empty/out-of-range draws are skipped");
}

void sparse_skinned_draws() {
    const bool optimized =
        std::getenv("MHP3RD_NO_FAST_DECODE") == nullptr && std::getenv("MHP3RD_NO_SPARSE_VERTEX_DECODE") == nullptr;
    const std::array<std::uint16_t, 6> source{63u, 3u, 31u, 3u, 63u, 0u};
    // Every case overwrites all declared vertex fields and indices. Reuse the
    // guest address space instead of zeroing gigabytes across the format matrix.
    psprecomp::GuestMemory memory;
    for (std::uint32_t weight = 1u; weight <= 3u; ++weight)
        for (std::uint32_t normal = 0u; normal <= 3u; ++normal)
            for (std::uint32_t position = 1u; position <= 3u; ++position)
                for (std::uint32_t index_type = 1u; index_type <= 3u; ++index_type) {
                    const auto type = 3u | (7u << 2u) | (normal << 5u) | (position << 7u) | (weight << 9u) |
                        (index_type << 11u) | (1u << 14u);
                    const auto format = vertex_format(type);
                    std::array<float, 96> bones{};
                    bones[0] = bones[4] = bones[8] = 1.0f;
                    bones[9] = 10.0f;
                    bones[12] = 2.0f;
                    bones[16] = 3.0f;
                    bones[20] = 4.0f;
                    bones[21] = 20.0f;
                    bones[22] = 2.0f;
                    bones[23] = 4.0f;
                    for (std::uint32_t i = 0; i < 65u; ++i) {
                        const auto at = vertices + i * format.stride;
                        if (weight == 1u) {
                            memory.store8(at, 32u);
                            memory.store8(at + 1u, 96u);
                        }
                        if (weight == 2u) {
                            memory.store16(at, 8192u);
                            memory.store16(at + 2u, 24576u);
                        }
                        if (weight == 3u) {
                            memory.store32(at, std::bit_cast<std::uint32_t>(0.25f));
                            memory.store32(at + 4u, std::bit_cast<std::uint32_t>(0.75f));
                        }
                        memory.store32(at + format.color_offset, 0x80604020u + i);
                        memory.store32(at + format.texcoord_offset, std::bit_cast<std::uint32_t>(i * 0.25f));
                        memory.store32(
                            at + format.texcoord_offset + 4u, std::bit_cast<std::uint32_t>(0.5f - i * 0.125f));
                        for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                            const auto value = static_cast<std::int32_t>(i) + static_cast<std::int32_t>(axis) * 3 - 16;
                            const auto n = static_cast<std::int32_t>(axis) * 12 - 12;
                            const auto put = [&](std::uint32_t field, std::uint32_t kind, std::int32_t number) {
                                if (kind == 1u) memory.store8(at + field + axis, static_cast<std::uint8_t>(number));
                                if (kind == 2u)
                                    memory.store16(at + field + axis * 2u, static_cast<std::uint16_t>(number));
                                if (kind == 3u)
                                    memory.store32(
                                        at + field + axis * 4u, std::bit_cast<std::uint32_t>(number * 0.125f));
                            };
                            put(format.position_offset, position, value);
                            if (normal) put(format.normal_offset, normal, n);
                        }
                    }
                    const auto put_index = [&](std::uint32_t i, std::uint16_t value) {
                        if (index_type == 1u) memory.store8(indices + i, static_cast<std::uint8_t>(value));
                        if (index_type == 2u) memory.store16(indices + i * 2u, value);
                        if (index_type == 3u) memory.store32(indices + i * 4u, value);
                    };
                    for (std::uint32_t i = 0; i < source.size(); ++i) put_index(i, source[i]);
                    for (std::uint32_t i = 0; i < 3u; ++i) put_index(6u + i, static_cast<std::uint16_t>(i));
                    std::vector<Vertex> full;
                    decode_vertices(memory, vertices, type, 65u, full, bones.data());
                    auto words = setup(type);
                    words.push_back(command(2, indices & 0xffffffu));
                    words.push_back(command(0x2a, 0));
                    for (auto value : bones) words.push_back(command(0x2b, f24(value)));
                    words.push_back(command(4, (3u << 16u) | 6u));
                    words.push_back(command(4, (3u << 16u) | 3u));
                    GeState ge;
                    std::vector<DrawCall> calls;
                    ge.set_draw_sink([&](const DrawCall &draw) { calls.push_back(draw); });
                    execute(ge, memory, words);
                    expect(calls.size() == 2u, "sparse and following dense primitive both draw");
                    if (calls.size() != 2u) continue;
                    const auto &draw = calls[0];
                    expect(draw.vertices.size() == (optimized ? 4u : 64u),
                        "sparse skinning decodes only unique referenced vertices; rollback restores full span");
                    expect(draw.primitive_count == 6u && draw.indices.size() == 6u &&
                            ge.vertex_count() == (optimized ? 7u : 67u),
                        "primitive consumption stays unchanged while the GE counter reports actual decoded work");
                    for (std::size_t i = 0; i < source.size(); ++i) {
                        expect(draw.indices[i] < draw.vertices.size(), "compacted index stays inside decoded vertices");
                        if (draw.indices[i] >= draw.vertices.size()) continue;
                        const auto &actual = draw.vertices[draw.indices[i]];
                        expect(std::memcmp(&actual, &full[source[i]], sizeof(Vertex)) == 0,
                            "all referenced attributes/skinning are bit-identical to the original full-span decoder");
                        const float raw_x = static_cast<float>(source[i]) - 16.0f;
                        const float scale =
                            position == 1u ? 1.0f / 128.0f : (position == 2u ? 1.0f / 32768.0f : 0.125f);
                        expect(near(actual.position[0], 1.75f * raw_x * scale + 17.5f) &&
                                actual.color == 0x80604020u + source[i] && near(actual.texcoord[0], source[i] * 0.25f),
                            "independently specified transformed position, colour and UV retain original draw order");
                    }
                    expect(calls[1].vertices.size() == 3u &&
                            calls[1].index_address ==
                                indices + 6u * (index_type == 1u ? 1u : (index_type == 2u ? 2u : 4u)),
                        "the following dense draw consumes the original index stream");
                    for (bool raw_check : {false, true}) {
                        GeState raw;
                        raw.set_raw_vertices(true, raw_check);
                        raw.set_draw_sink([&](const DrawCall &call) {
                            if (call.primitive_count != 6u) return;
                            expect(call.raw_count == 64u && call.raw_vertices != nullptr &&
                                    call.vertices.size() == (raw_check ? 64u : 0u),
                                "raw GPU and checked raw decoding retain contiguous source/count/index semantics");
                        });
                        execute(raw, memory, words);
                    }
                    for (std::uint32_t i = 0; i < source.size(); ++i) put_index(i, source[i] + 1u);
                    execute(ge, memory, words);
                    expect(calls.size() == 4u, "moving the whole index window retains both primitives");
                    if (calls.size() == 4u)
                        for (std::size_t i = 0; i < source.size(); ++i)
                            expect(calls[2].indices[i] < calls[2].vertices.size() &&
                                    std::memcmp(&calls[2].vertices[calls[2].indices[i]], &full[source[i] + 1u],
                                        sizeof(Vertex)) == 0,
                                "shifted source window still decodes the exact referenced vertices");
                    GeState temporal;
                    bool preserve = true;
                    temporal.set_draw_sink([&](const DrawCall &call) {
                        if (call.primitive_count != 6u) return;
                        expect(call.vertices.size() == (preserve ? 64u : (optimized ? 4u : 64u)),
                            "temporal replay retains full spans and ordinary rendering restores compaction");
                        if (preserve && call.vertices.size() == 64u)
                            expect(std::memcmp(&call.vertices[10], &full[11], sizeof(Vertex)) == 0,
                                "an unreferenced current vertex remains available to interpolate an older frame");
                    });
                    temporal.set_skinning_replay(true);
                    execute(temporal, memory, words);
                    preserve = false;
                    temporal.set_skinning_replay(false);
                    execute(temporal, memory, words);
                }
}

void sparse_boundaries() {
    const bool optimized =
        std::getenv("MHP3RD_NO_FAST_DECODE") == nullptr && std::getenv("MHP3RD_NO_SPARSE_VERTEX_DECODE") == nullptr;
    for (unsigned mode = 0; mode < 4u; ++mode) {
        psprecomp::GuestMemory memory;
        const std::uint32_t address = mode == 1u ? 0x041FFFF0u : 0x08100000u;
        const std::uint32_t count = mode == 0u ? 65536u : 64u;
        const auto type =
            (1u << 9u) | (3u << 7u) | (2u << 11u) | (mode == 2u ? 1u << 18u : 0u) | (mode == 3u ? 1u << 23u : 0u);
        const auto format = vertex_format(type);
        const auto stride = format.stride * (mode == 2u ? 2u : 1u);
        const std::array<std::uint16_t, 4> source{
            static_cast<std::uint16_t>(count - 1u), 16u, static_cast<std::uint16_t>(count - 1u), 0u};
        for (unsigned i = 0; i < source.size(); ++i) {
            const auto at = address + source[i] * stride;
            memory.store8(at, 128u);
            floats(memory, at + format.position_offset, source[i] * 0.125f, 2, -3);
            memory.store16(indices + i * 2u, source[i]);
        }
        auto words = setup(type);
        words[0] = command(0x10, mode == 1u ? 0x040000u : 0x080000u);
        words[2] = command(1, address & 0xffffffu);
        words.push_back(command(0x10, 0x080000u));
        words.push_back(command(2, indices & 0xffffffu));
        words.push_back(command(0x2a, 0));
        for (unsigned i = 0; i < 96u; ++i)
            words.push_back(command(0x2b, f24(i == 0u || i == 4u || i == 8u ? 1.0f : (i == 9u ? 7.0f : 0.0f))));
        words.push_back(command(4, (4u << 16u) | 4u));
        GeState ge;
        DrawCall draw;
        ge.set_draw_sink([&](const DrawCall &call) { draw = call; });
        execute(ge, memory, words);
        expect(draw.indices.size() == 4u, "maximum legal index, mirrored EDRAM, morph and through draws remain valid");
        const auto expected_count = optimized && mode == 0u ? 3u : count;
        expect(
            draw.vertices.size() == expected_count, "only contiguous single-morph transformed skinning is compacted");
        for (unsigned i = 0; i < source.size() && draw.indices.size() == 4u; ++i) {
            if (draw.indices[i] >= draw.vertices.size()) {
                expect(false, "boundary index maps inside vertices");
                continue;
            }
            const auto &v = draw.vertices[draw.indices[i]];
            expect(near(v.position[0], source[i] * 0.125f + (mode == 3u ? 0.0f : 7.0f)) && near(v.position[1], 2) &&
                    near(v.position[2], -3),
                "boundary fallback and compact paths preserve actual indexed geometry and through semantics");
        }
    }
}

void sparse_fractional_skinning() {
    psprecomp::GuestMemory memory;
    const auto type = (3u << 9u) | (7u << 14u) | (3u << 5u) | (3u << 7u) | (2u << 11u);
    const auto format = vertex_format(type);
    const std::array<std::uint16_t, 6> source{63, 3, 31, 3, 63, 0};
    std::array<float, 96> bones{};
    auto words = setup(type);
    words.push_back(command(2, indices & 0xffffffu));
    words.push_back(command(0x2a, 0));
    for (unsigned i = 0; i < bones.size(); ++i) {
        const float value = (static_cast<int>(i % 11u) - 5) * 0.193f;
        bones[i] = std::bit_cast<float>(std::bit_cast<std::uint32_t>(value) & 0xffffff00u);
        words.push_back(command(0x2b, f24(bones[i])));
    }
    for (unsigned i = 0; i < 64u; ++i) {
        const auto at = vertices + i * format.stride;
        for (unsigned bone = 0; bone < 8u; ++bone)
            memory.store32(at + bone * 4u, std::bit_cast<std::uint32_t>((bone % 3u) * 0.107f));
        floats(memory, at + format.normal_offset, 0.071f, -0.231f, 0.413f);
        floats(memory, at + format.position_offset, i * 0.137f - 9.17f, i * 0.371f - 2.71f, i * -0.113f + 3.19f);
    }
    for (unsigned i = 0; i < source.size(); ++i) memory.store16(indices + i * 2u, source[i]);
    words.push_back(command(4, (3u << 16u) | 6u));
    std::vector<Vertex> reference;
    decode_vertices(memory, vertices, type, 64u, reference, bones.data());
    GeState ge;
    ge.set_draw_sink([&](const DrawCall &draw) {
        expect(draw.indices.size() == source.size(), "fractional eight-bone mesh retains complete topology");
        for (unsigned i = 0; i < source.size() && draw.indices.size() == source.size(); ++i)
            expect(draw.indices[i] < draw.vertices.size() &&
                    std::memcmp(&draw.vertices[draw.indices[i]], &reference[source[i]], sizeof(Vertex)) == 0,
                "fractional matrices, weights, positions and normals preserve exact floating-point operation order");
    });
    execute(ge, memory, words);
}
void registers() {
    psprecomp::GuestMemory m;
    floats(m, vertices, 1, 2, 3);
    GeState ge;
    DrawCall draw;
    ge.set_draw_sink([&](const DrawCall &d) { draw = d; });
    auto words = setup();
    for (auto op : {0x17u, 0x18u, 0x19u, 0x1au, 0x1bu, 0x1du, 0x1eu, 0x1fu, 0x21u, 0x22u, 0x23u, 0x51u, 0x9bu, 0xe7u})
        words.push_back(command(op, 1));
    for (auto op : {0x48u, 0x49u, 0x4au, 0x4bu, 0x42u, 0x43u, 0x44u, 0x45u, 0x46u, 0x47u, 0x5bu, 0xcdu, 0xceu})
        words.push_back(command(op, f24(2.5f)));
    for (auto op : {0x54u, 0x55u, 0x56u, 0x57u, 0x5cu, 0xcfu, 0xe0u, 0xe1u}) words.push_back(command(op, 0x123456));
    words.insert(words.end(),
        {command(0x53, 7), command(0x58, 0x88), command(0x5d, 0x77), command(0x5e, 1), command(0x9c, 0x2000),
            command(0x9d, 0x080100), command(0x9e, 0x3000), command(0x9f, 0x040200), command(0xd2, 3),
            command(0xa0, 0x4000), command(0xa8, 0x080040), command(0xb8, 0x0304), command(0xc2, 1), command(0xc3, 5),
            command(0xb0, 0x5000), command(0xb1, 0x080000), command(0xc5, 0x027f0b), command(0xc4, 0x40),
            command(0xc4, 1), command(0xc4, 0), command(0xc6, 0x0103), command(0xc7, 0x0101), command(0xc9, 0x0102),
            command(0xd3, 0x701), command(0xd4, 2 | (3 << 10)), command(0xd5, 470 | (260 << 10)),
            command(0x4c, 0xff0030), command(0x4d, 0xff0040), command(0xd6, 10), command(0xd7, 500),
            command(0xdb, 0xabcd06), command(0xde, 5), command(0xdf, 0x321)});
    for (std::uint32_t light = 0; light < 4; ++light) {
        words.push_back(command(0x5f + light, 0x0201));
        for (std::uint32_t axis = 0; axis < 3; ++axis) {
            for (auto base : {0x63u, 0x6fu, 0x7bu})
                words.push_back(command(base + light * 3 + axis, f24(static_cast<float>(axis + 1))));
            words.push_back(command(0x8f + light * 3 + axis, 0x101010u * (axis + 1)));
        }
        words.push_back(command(0x87 + light, f24(4)));
        words.push_back(command(0x8b + light, f24(0.5f)));
    }
    words.push_back(command(4, 1));
    execute(ge, m, words);
    expect(draw.texture.enabled && draw.texture.swizzled && draw.texture.width == 16 && draw.texture.height == 8,
        "texture size/mode enables");
    expect(draw.texture.address == 0x08004000 && draw.texture.buffer_width == 64 &&
            draw.texture.format == TextureFormat::Clut8,
        "texture address high bits and format");
    expect(draw.texture.clut_address == 0x08005000 && draw.texture.clut_format == 3 && draw.texture.clut_shift == 2 &&
            draw.texture.clut_mask == 127 && draw.texture.clut_offset == 2,
        "palette format bitfields");
    expect(draw.texture.clut_load_bytes == 32 && draw.texture.clut_max_bytes == 2048,
        "zero CLUT load retains prior size and max");
    expect(draw.texture.function == 2 && draw.texture.alpha_from_texture && draw.texture.min_filter == 3 &&
            draw.texture.mag_filter == 1 && draw.texture.wrap_s == 1 && draw.texture.wrap_t == 1,
        "texture sampling/function fields");
    expect(draw.texture.scale_u == 2.5f && draw.texture.scale_v == 2.5f && draw.texture.offset_u == 2.5f &&
            draw.texture.offset_v == 2.5f,
        "texture float24 transforms");
    expect(draw.target.color_address == 0x08002000 && draw.target.depth_address == 0x04003000 &&
            draw.target.color_stride == 256 && draw.target.depth_stride == 512 && draw.target.color_format == 3,
        "render target pointers/formats/strides");
    expect(draw.blend.enabled && draw.blend.source_factor == 1 && draw.blend.destination_factor == 2 &&
            draw.blend.equation == 3 && draw.blend.fixed_source == 0x123456 && draw.blend.fixed_destination == 0x123456,
        "blend contract");
    expect(draw.depth.test_enabled && !draw.depth.write_enabled && draw.depth.function == 5 &&
            draw.depth.range_near == 10 && draw.depth.range_far == 500,
        "depth contract");
    expect(draw.alpha_test.enabled && draw.alpha_test.function == 6 && draw.alpha_test.reference == 0xcd &&
            draw.alpha_test.mask == 0xab,
        "alpha-test bitfields");
    expect(draw.culling_enabled && draw.cull_clockwise && draw.clear_mode && draw.clear_flags == 7, "cull/clear flags");
    expect(draw.viewport.x_scale == 2.5f && draw.viewport.y_scale == 2.5f && draw.viewport.z_scale == 2.5f &&
            draw.viewport.x_offset == 2.5f && draw.viewport.y_offset == 2.5f && draw.viewport.z_offset == 2.5f,
        "viewport float24");
    expect(draw.viewport.offset_x == 3 && draw.viewport.offset_y == 4 && draw.viewport.scissor_x1 == 2 &&
            draw.viewport.scissor_y1 == 3 && draw.viewport.scissor_x2 == 470 && draw.viewport.scissor_y2 == 260,
        "screen offsets mask high bits and scissors unpack");
    expect(draw.material_color == 0x88123456 && draw.lighting_enabled && draw.lighting.material_update == 7 &&
            draw.lighting.reverse_normals && draw.lighting.material_emissive == 0x123456 &&
            draw.lighting.material_diffuse == 0x123456 && draw.lighting.material_specular == 0x123456 &&
            draw.lighting.specular_power == 2.5f,
        "material fields and ambient alpha");
    expect(draw.lighting.ambient_color == 0x123456 && draw.lighting.ambient_alpha == 0x77 && draw.lighting.mode == 1 &&
            draw.fog.enabled && draw.fog.end == 2.5f && draw.fog.scale == 2.5f && draw.fog.color == 0x123456,
        "global light/fog contract");
    for (const auto &light : draw.lighting.lights)
        expect(light.enabled && light.kind == 1 && light.type == 2 && light.position == std::array<float, 3>{1, 2, 3} &&
                light.direction == std::array<float, 3>{1, 2, 3} &&
                light.attenuation == std::array<float, 3>{1, 2, 3} && light.spot_exponent == 4 &&
                light.spot_cutoff == 0.5f && light.ambient == 0x101010 && light.diffuse == 0x202020 &&
                light.specular == 0x303030,
            "independent light register blocks");
    expect(draw.material_version == 10 && draw.environment_version == 70,
        "state change counters advance only affected families");
}
void matrices_transfer_copy() {
    psprecomp::GuestMemory m;
    floats(m, vertices, 1, 2, 3);
    GeState ge;
    DrawCall draw;
    BlockTransfer transfer;
    ge.set_draw_sink([&](const DrawCall &d) { draw = d; });
    ge.set_transfer_sink([&](const BlockTransfer &t) { transfer = t; });
    auto words = setup();
    for (auto number : {0x3au, 0x3cu, 0x3eu, 0x40u, 0x2au}) words.push_back(command(number));
    for (std::uint32_t i = 0; i < 17; ++i)
        for (auto data : {0x3bu, 0x3du, 0x3fu, 0x41u, 0x2bu})
            words.push_back(command(data, f24(static_cast<float>(i + 1))));
    words.insert(words.end(),
        {command(0xb2, 0x6000), command(0xb3, 0x040080), command(0xb4, 0x7000), command(0xb5, 0x080040),
            command(0xeb, 3 | (4 << 10)), command(0xec, 5 | (6 << 10)), command(0xee, 7 | (8 << 10)), command(0xea, 1),
            command(4, 1)});
    execute(ge, m, words);
    expect(draw.world[0] == 1 && draw.world[1] == 2 && draw.world[4] == 4 && draw.world[12] == 10 &&
            draw.world[15] == 1 && draw.world[3] == 0,
        "3x4 expands row-vector translation to shader 4x4");
    expect(draw.view == draw.world && draw.texture_matrix == draw.world && draw.projection[15] == 16,
        "interleaved matrix uploads have independent indices and bounded writes");
    expect(ge.view_matrix_source() == list + 16, "view upload source tracks number command");
    expect(transfer.source == 0x04006000 && transfer.destination == 0x08007000 && transfer.source_stride == 128 &&
            transfer.destination_stride == 64 && transfer.source_x == 3 && transfer.source_y == 4 &&
            transfer.destination_x == 5 && transfer.destination_y == 6 && transfer.width == 8 && transfer.height == 9 &&
            transfer.bytes_per_pixel == 4,
        "block transfer pointer/rectangle/pixel-size contract");
    std::uint32_t source{}, destination{};
    note_vram_copy(0x080a0000, 0x44001000, 32);
    expect(find_vram_copy(0x880a001f, source, destination) && source == 0x04001000 && destination == 0x080a0000,
        "VRAM trace canonicalizes aliases and includes final byte");
    expect(!find_vram_copy(0x080a0020, source, destination), "VRAM trace excludes end boundary");
    note_vram_copy(0x080a0000, 0x04002000, 16);
    expect(
        find_vram_copy(0x080a0000, source, destination) && source == 0x04002000, "new copy replaces same destination");
    for (std::uint32_t i = 0; i < 65; ++i) note_vram_copy(0x080b0000 + i * 64, 0x04000000 + i * 64, 32);
    expect(
        !find_vram_copy(0x080b0000, source, destination) && find_vram_copy(0x080b0000 + 64 * 64, source, destination),
        "copy history bounded to most recent64");
}
void actor_shadow_contracts() {
    using mhp3rd::settings::ShadowQuality;
    DrawCall caster{};
    caster.world[0] = caster.world[5] = caster.world[10] = caster.world[15] = 1;
    caster.projection[11] = -1;
    caster.depth.test_enabled = true;
    caster.vertex_type = 1u << 9;
    caster.primitive = PrimitiveType::Triangles;
    caster.vertices.resize(3);
    caster.vertices[0].position = {0, 10, 0, 1};
    caster.vertices[1].position = {32, 10, 0, 1};
    caster.vertices[2].position = {0, 10, 32, 1};
    auto &light = caster.lighting.lights[0];
    light.enabled = true;
    light.diffuse = 0xffffff;
    light.position = {-1, 1, 0};
    DrawCall decal = caster;
    decal.texture.enabled = true;
    decal.texture.width = decal.texture.height = 64;
    decal.blend = {true, 2, 3, 0};
    decal.depth.write_enabled = false;
    decal.material_color = 0x99000000;
    decal.vertex_type = 0x122;
    decal.primitive = PrimitiveType::TriangleStrip;
    decal.vertices.resize(4);
    decal.primitive_count = 4;
    for (unsigned i = 0; i < 4; ++i) decal.vertices[i].position = {float(i % 2) * 20, 0, float(i / 2) * 20, 1};
    auto ring = decal;
    ring.texture.width = 128;
    ring.primitive_count = 25;
    ring.vertices.resize(25);
    ring.world[12] = 23;
    ring.world[13] = 9;
    ring.material_color = 0x33ffffff;
    for (bool mask : {false, true}) {
        ActorShadows stream;
        for (unsigned frame = 0; frame < 26; ++frame) {
            stream.begin_frame(ShadowQuality::Medium, 0, 100, true, mask);
            (void)stream.prepare(caster);
            if (!frame) {
                expect(stream.prepare(ring) == &ring && stream.prepare(ring) == &ring, "water ripples are preserved");
                auto different = caster.target;
                different.color_address = 1;
                expect(!stream.next_water_shadow(different), "water shadows ignore other targets");
            }
            const auto *out = stream.next_water_shadow(caster.target);
            expect((out != nullptr) == (frame < 24), "brief gaps in ripples do not blink and stale effects expire");
            if (out) {
                expect(!out->vertices.empty() && near(out->vertices.front().position[1], 4.f),
                    "shallow ripples keep the normal foot clearance");
                const auto *shape = stream.silhouette(*out);
                expect(shape && shape->opacity == 31 && shape->soft == 1 && !stream.contact() &&
                        !out->depth.write_enabled && out->depth.test_enabled && out->blend.enabled,
                    "water has a softer 30 percent shadow without a second contact patch");
            }
            expect(!stream.next_water_shadow(caster.target), "one water shadow per actor");
        }
        // A hunter wading across a level riverbed moves between ripples.
        auto wading = caster;
        auto deep = ring;
        wading.world[13] = -22.5f;
        deep.world[13] = 10.f;
        for (int frame = 0; frame < 3; ++frame) {
            stream.begin_frame(ShadowQuality::High, 0, 100, false, mask);
            wading.world[12] = 10.f * frame;
            (void)stream.prepare(wading);
            if (!frame) {
                (void)stream.prepare(deep);
                auto splash = deep;
                splash.world[13] += 3.f;
                (void)stream.prepare(splash);
            }
            const auto *out = stream.next_water_shadow(wading.target);
            expect(out && out->world[12] == wading.world[12] && !out->vertices.empty() &&
                    std::all_of(out->vertices.begin(), out->vertices.end(),
                        [&](const Vertex &v) { return near(out->world[13] + v.position[1], 3.f); }),
                "the water shadow follows the moving hunter above the depth-writing surface even between rings");
        }
        stream.begin_frame(ShadowQuality::Default);
        for (int n = 0; n < 6; ++n) {
            stream.begin_frame(ShadowQuality::Low, 3, 100, false, mask);
            (void)stream.prepare(caster);
            auto invalid = ring;
            if (n == 0) invalid.world[12] = 100;
            if (n == 1) invalid.world[13] = 60;
            if (n == 2) invalid.material_color = 0xff00ff00;
            if (n == 3) invalid.vertices[1].position[1] = 2;
            if (n == 4) invalid.view[2] = 1;
            if (n == 5) invalid.primitive_count = 24;
            expect(stream.prepare(invalid) == &invalid && !stream.next_water_shadow(caster.target),
                "other particles, distant splashes and other cameras are not water under the actor");
        }
        auto land = decal;
        land.material_color = 0xff000000;
        unsigned last = 0;
        for (unsigned frame = 0; frame <= 12; ++frame) {
            stream.begin_frame(ShadowQuality::Low, 3, 50, false, mask);
            (void)stream.prepare(caster);
            (void)stream.prepare(ring);
            const bool wet = frame > 0 && frame <= 6;
            const auto *out = wet ? stream.next_water_shadow(caster.target) : stream.prepare(land);
            const auto *shape = out ? stream.silhouette(*out) : nullptr;
            expect(shape && shape->soft == 3 && (frame == 0 || (wet ? shape->opacity < last : shape->opacity > last)),
                "shoreline opacity changes smoothly and soft edges stay within bounds");
            last = shape ? shape->opacity : 0;
            if (frame == 6) expect(last == 16, "user opacity scales the water shadow");
            expect(!stream.next_water_shadow(caster.target), "land decals take priority over lingering ripples");
        }
        expect(last == 52, "normal strength returns on land");
        for (bool disabled : {false, true}) {
            stream.begin_frame(disabled ? ShadowQuality::Default : ShadowQuality::Low, 0, disabled ? 100 : 0);
            (void)stream.prepare(caster);
            expect(stream.prepare(ring) == &ring && !stream.next_water_shadow(caster.target),
                "default quality and zero opacity never add a water shadow");
        }
    }
    // A Palico's two six-vertex strips move with the idle pose even
    // when the root stays still. The measured offset peaks just below 23.
    auto paw = decal;
    paw.primitive_count = 6;
    paw.vertices.resize(6);
    for (unsigned i = 0; i < 6; ++i)
        paw.vertices[i].position = {float(i % 2) * 35.f, 3.5f, (float(i / 2) - 1.f) * 35.f, 1};
    ActorShadows idle;
    auto companion = caster;
    companion.world[12] = 50;
    for (float x : {0.f, 19.f, 20.f, 23.f, 20.f, 0.f}) {
        idle.begin_frame(ShadowQuality::High);
        (void)idle.prepare(caster);
        (void)idle.prepare(companion);
        paw.world[12] = x;
        const auto *out = idle.prepare(paw);
        expect(out && out != &paw && near(out->world[12], 0) && !idle.prepare(paw),
            "idle Palico keeps one projected shadow throughout its animation");
        paw.world[12] = companion.world[12] - x;
        const auto *other = idle.prepare(paw);
        expect(other && other != &paw && near(other->world[12], companion.world[12]),
            "the other Palico keeps its own nearest shadow");
    }
    idle.begin_frame(ShadowQuality::Low);
    (void)idle.prepare(caster);
    paw.world[12] = 32.f;
    expect(idle.prepare(paw) == &paw, "distant Palico decals stay untouched");
    paw.world[12] = 23.f;
    paw.primitive_count = 8;
    paw.vertices.resize(8, paw.vertices.front());
    expect(idle.prepare(paw) == &paw, "other segmented decals keep their original matching radius");
    ActorShadows shadows;
    shadows.begin_frame(ShadowQuality::Default);
    expect(shadows.prepare(caster) == &caster && shadows.prepare(decal) == &decal, "original shadows pass through");
    const std::array modes{ShadowQuality::Low, ShadowQuality::Medium, ShadowQuality::High, ShadowQuality::Ultra};
    const std::array resolutions{32u, 64u, 96u, 128u};
    for (size_t i = 0; i < modes.size(); ++i) {
        shadows.begin_frame(modes[i]);
        expect(shadows.prepare(decal) == &decal, "new frames have no stale caster");
        expect(shadows.prepare(caster) == &caster, "the original actor is rendered");
        DrawCall other = decal;
        other.target.color_address = 4;
        expect(shadows.prepare(other) == &other, "other framebuffer is independent");
        other = decal;
        other.world[12] = 1000;
        expect(shadows.prepare(other) == &other, "distant decals keep their own geometry");
        other = decal;
        other.vertices.back().position[1] = 100;
        expect(shadows.prepare(other) == &other, "a nonplanar effect is not a ground receiver");
        other = decal;
        other.material_color |= 0x00ff00;
        expect(shadows.prepare(other) == &other, "colored particles sharing a shadow atlas are preserved");
        const auto *out = shadows.prepare(decal);
        expect(out && out != &decal, "posed mesh replaces the ground decal");
        if (!out || out == &decal) continue;
        float area = 0, min_x = 10000;
        for (size_t n = 0; n < out->vertices.size(); n += 6) {
            const auto &a = out->vertices[n].position, &b = out->vertices[n + 1].position,
                       &c = out->vertices[n + 2].position;
            area += (c[0] - a[0]) * (b[2] - a[2]);
            min_x = std::min(min_x, a[0]);
            expect(near(a[1], 0) && near(b[2] - a[2], 32.0f / resolutions[i]), "ground height and mask texel size");
        }
        expect(near(min_x, 10) && std::abs(area - 512) < 20, "directional light projects the expected triangle area");
        expect(!out->texture.enabled && !out->depth.write_enabled && shadows.prepare(decal) == nullptr,
            "overlapping original strips do not darken twice");
    }
    shadows.begin_frame(ShadowQuality::High);
    for (const auto mode : modes) {
        shadows.begin_frame(mode, true);
        (void)shadows.prepare(caster);
        const auto *out = shadows.prepare(decal);
        expect(out && out != &decal && out->has_vertex_color, "soft edges use interpolated vertex alpha");
        if (!out || out == &decal) continue;
        bool interior = false, horizontal_edge = false, vertical_edge = false;
        const auto &v = out->vertices;
        for (size_t n = 0; n + 5 < v.size(); n += 6) {
            interior |=
                v[n].color == out->material_color && v[n + 1].color == v[n].color && v[n + 2].color == v[n].color;
            horizontal_edge |= v[n].color != v[n + 2].color;
            vertical_edge |= v[n].color != v[n + 1].color;
        }
        expect(interior && horizontal_edge && vertical_edge && shadows.prepare(decal) == nullptr,
            "soft silhouette keeps a solid interior, fades both axes and replaces the decal only once");
    }
    for (const auto mode : modes) {
        for (unsigned soft = 0; soft <= 3; ++soft) {
            shadows.begin_frame(mode, soft, 100, false, true);
            (void)shadows.prepare(caster);
            const auto *dynamic = shadows.prepare(decal);
            const auto *grid = dynamic ? shadows.coverage(*dynamic) : nullptr;
            expect(grid && dynamic->vertices.size() == 6 && !shadows.coverage(caster),
                "only a projected shadow receives the single-quad coverage grid");
            if (!grid) continue;
            const auto *shape = shadows.silhouette(*dynamic);
            const unsigned size = shape->size;
            expect(grid->width == size + 2 * soft && grid->stride() % 4 == 0 && grid->bytes() <= grid->pixels.size(),
                "all resolutions and softness settings fit in word-aligned rows");
            const auto &last = dynamic->vertices.back();
            const float edge = float(grid->width - (soft ? 1u : 0u));
            expect(near(last.texcoord[0], edge) && near(last.texcoord[1], edge) && last.color == 0,
                "quad covers the last sample without marking the draw as opaque");

            // Compare the packed rows with an independent, direct box filter.
            const int radius = soft ? int(soft) - 1 : 0;
            const unsigned area = (2 * radius + 1) * (2 * radius + 1);
            bool matches = true;
            for (unsigned row = 0; row < grid->width; ++row) {
                for (unsigned col = 0; col < grid->stride(); ++col) {
                    unsigned sum = 0;
                    for (int dy = -radius; dy <= radius; ++dy)
                        for (int dx = -radius; dx <= radius; ++dx) {
                            const int x = int(col) - int(soft) + dx, y = int(row) - int(soft) + dy;
                            if (x >= 0 && y >= 0 && unsigned(x) < size && unsigned(y) < size &&
                                (shape->mask[y][x / 64] & (std::uint64_t{1} << (x % 64))))
                                sum += shape->opacity;
                        }
                    matches &= grid->pixels[row * grid->stride() + col] == (sum + area / 2) / area;
                }
            }
            expect(matches, "packed shadow opacity matches the reference filter including transparent padding");
        }
    }
    for (const bool contact : {false, true}) {
        shadows.begin_frame(ShadowQuality::Medium, 0, 100, contact);
        (void)shadows.prepare(caster);
        const auto *dynamic = shadows.prepare(decal);
        expect(dynamic && dynamic != &decal && (shadows.contact() != nullptr) == contact,
            "contact shading can be enabled independently of the projected silhouette");
        const auto *foot = shadows.contact();
        if (foot)
            expect(foot->material_color == 0x1a000000 && foot->texture.enabled && foot->world == decal.world,
                "contact draw retains the foot texture and scales its original alpha");
        expect(!shadows.prepare(decal) && (shadows.contact() != nullptr) == contact,
            "the second foot casts no duplicate silhouette");
        expect(shadows.prepare(caster) == &caster && !shadows.contact(), "contact draws do not leak to the next mesh");
    }
    shadows.begin_frame(ShadowQuality::Low, 0, 0, true);
    (void)shadows.prepare(caster);
    expect(!shadows.prepare(decal) && !shadows.contact(), "zero opacity also hides contact shadows");
    // The moving tip of one triangle must not rescale every stationary
    // texel. Crossing the old extent must still admit the entire new pose.
    ActorShadows motion;
    ActorShadows::Silhouette first_pose{};
    for (const float extent : {32.f, 31.f, 36.f, 25.f, 8.f}) {
        caster.vertices[1].position[0] = caster.vertices[2].position[2] = extent;
        motion.begin_frame(ShadowQuality::High);
        (void)motion.prepare(caster);
        const auto *out = motion.prepare(decal);
        const auto *pose = out ? motion.silhouette(*out) : nullptr;
        expect(pose != nullptr, "moving pose keeps its shadow");
        if (!pose) continue;
        if (extent == 32.f) first_pose = *pose;
        if (extent == 31.f)
            expect(pose->step_x == first_pose.step_x && pose->corner == first_pose.corner,
                "minor pose changes keep the actor-local grid stable");
        expect(pose->step_x[0] * pose->size >= extent - .001f && pose->step_x[0] * pose->size < extent * 1.6f,
            "a growing or shrinking silhouette stays within a useful grid");
    }
    caster.vertices[1].position[0] = caster.vertices[2].position[2] = 32.f;
    shadows.begin_frame(ShadowQuality::Default, true);
    expect(shadows.prepare(caster) == &caster && shadows.prepare(decal) == &decal, "original decals ignore soft edges");
    shadows.begin_frame(ShadowQuality::High);
    caster.vertices[1].position[1] = 20;
    caster.indices = {0, 1, 2};
    caster.primitive = PrimitiveType::TriangleFan;
    caster.lighting.lights[0].enabled = false;
    (void)shadows.prepare(caster);
    for (auto &v : decal.vertices) v.position[1] = v.position[0] * 0.25f + 1;
    const auto *sloped = shadows.prepare(decal);
    expect(sloped && sloped != &decal &&
            std::all_of(sloped->vertices.begin(), sloped->vertices.end(),
                [](const Vertex &v) { return std::abs(v.position[1] - 1.0f - 0.25f * v.position[0]) < 0.001f; }),
        "animated indexed geometry follows the receiving slope without a directional light");
    shadows.begin_frame(ShadowQuality::Low);
    caster.indices = {0, 1, 99};
    (void)shadows.prepare(caster);
    expect(shadows.prepare(decal) == &decal, "invalid caster indices keep the original shadow");
    shadows.begin_frame(ShadowQuality::Low);
    caster.indices.assign(60000, 0);
    (void)shadows.prepare(caster);
    expect(shadows.prepare(decal) == &decal, "actors exceeding the work budget keep their original shadow");
}

void shadow_floor_and_motion_contracts() {
    using mhp3rd::settings::ShadowQuality;
    DrawCall caster{};
    caster.world[0] = caster.world[5] = caster.world[10] = caster.world[15] = 1;
    caster.projection[11] = -1;
    caster.depth.test_enabled = true;
    caster.primitive = PrimitiveType::Triangles;
    caster.vertex_type = 1u << 9;
    caster.vertices.resize(3);
    caster.vertices[0].position = {-16, 10, -16, 1};
    caster.vertices[1].position = {16, 10, -16, 1};
    caster.vertices[2].position = {0, 10, 16, 1};
    DrawCall floor = caster;
    floor.vertex_type = 0x11a;
    floor.texture.enabled = true;
    floor.vertices[0].position = {-100, -52, -100, 1};
    floor.vertices[1].position = {100, 48, -100, 1};
    floor.vertices[2].position = {0, -2, 100, 1};
    DrawCall decal = caster;
    decal.texture.enabled = true;
    decal.texture.width = decal.texture.height = 64;
    decal.depth.write_enabled = false;
    decal.blend = {true, 2, 3, 0};
    decal.vertex_type = 0x122;
    decal.material_color = 0xcc000000;
    decal.primitive = PrimitiveType::TriangleStrip;
    decal.primitive_count = 4;
    decal.vertices.resize(4);
    for (unsigned i = 0; i < 4; ++i) decal.vertices[i].position = {float(i % 2) * 12, 0, float(i / 2) * 12, 1};
    ActorShadows shadows;
    for (unsigned frame = 0; frame < 4; ++frame) {
        shadows.begin_frame(ShadowQuality::Low);
        if (frame == 3) floor.target.color_address = decal.target.color_address = caster.target.color_address = 8;
        (void)shadows.prepare(floor);
        (void)shadows.prepare(caster);
        const auto *out = shadows.prepare(decal);
        expect(out && out != &decal, "slope fixture produces a silhouette");
        if (!out || out == &decal) continue;
        const bool on_slope = std::all_of(out->vertices.begin(), out->vertices.end(), [](const Vertex &v) {
            return near(v.position[1], 0.5f * v.position[0]); // two units above the receiving plane
        });
        expect(on_slope == (frame == 1 || frame == 2),
            "horizontal foot decal follows the cached incline only on its own target");
    }
    // The game can draw an elevated foot decal over a lower, flat mesh that
    // appears on just one of the two alternating display buffers.
    for (auto &v : floor.vertices) v.position[1] = -18.f;
    for (auto &v : decal.vertices) v.position[1] = 2.f;
    ActorShadows alternating;
    for (unsigned frame = 0; frame < 8; ++frame) {
        alternating.begin_frame(ShadowQuality::High);
        floor.target.color_address = decal.target.color_address = caster.target.color_address = (frame % 2) * 512;
        caster.world[12] = decal.world[12] = float(frame / 4) * 8.f;
        if (frame % 2 == 0) (void)alternating.prepare(floor);
        (void)alternating.prepare(caster);
        const auto *out = alternating.prepare(decal);
        expect(out && out != &decal &&
                std::all_of(out->vertices.begin(), out->vertices.end(),
                    [](const Vertex &v) { return near(v.position[1], 2.f); }),
            "the shadow stays at the game decal height across display buffers at rest and in motion");
    }
    // A moving foot crosses the crest before the hunter. Alternate color
    // buffers and pass the scan radius while climbing the same shared slope.
    ActorShadows walking;
    caster.target.depth_address = floor.target.depth_address = decal.target.depth_address = 2048;
    floor.vertices[0].position = {-500, -250, -500, 1};
    floor.vertices[1].position = {500, 250, -500, 1};
    floor.vertices[2].position = {0, 0, 500, 1};
    for (auto &v : decal.vertices) v.position[1] = 0;
    for (unsigned frame = 0; frame < 20; ++frame) {
        walking.begin_frame(ShadowQuality::Medium);
        floor.target.color_address = decal.target.color_address = caster.target.color_address = (frame % 2) * 512;
        const float x = -180.f + 19.f * frame;
        caster.world[12] = x;
        caster.world[13] = .5f * x;
        decal.world[12] = x + (frame % 2 ? 60.f : -60.f);
        decal.world[13] = .5f * decal.world[12] + 4.f + (frame % 2 ? 3.f : -3.f);
        (void)walking.prepare(floor);
        (void)walking.prepare(caster);
        const auto *out = walking.prepare(decal);
        if (!frame) continue;
        expect(out && out != &decal &&
                std::all_of(out->vertices.begin(), out->vertices.end(),
                    [](const Vertex &v) { return near(v.position[1], 4.f + .5f * v.position[0]); }),
            "foot animation and cache boundaries do not change the shadow plane on a continuous incline");
    }
    // Flat treads rise by 14 every 42 units, with gaps at the risers. The
    // hunter follows a continuous collision ramp above the visible steps.
    ActorShadows stairs;
    floor.vertices.clear();
    for (int step = -6; step < 6; ++step) {
        const float z = 42.f * step;
        for (auto corner : {0, 1, 2, 2, 1, 3}) {
            Vertex v{};
            v.position = {corner & 1 ? 180.f : -180.f, 14.f * step - 36.f, z + (corner & 2 ? 18.f : -18.f), 1};
            floor.vertices.push_back(v);
        }
    }
    for (int frame = 0; frame < 24; ++frame) {
        stairs.begin_frame(ShadowQuality::Low);
        floor.target.color_address = decal.target.color_address = caster.target.color_address = (frame % 2) * 512;
        const float z = -96.f + 17.f * std::min(frame, 23 - frame);
        caster.world[12] = decal.world[12] = 0;
        caster.world[14] = z;
        caster.world[13] = z / 3.f;
        decal.world[14] = z + (frame % 2 ? 48.f : -48.f);
        decal.world[13] = 4.f + decal.world[14] / 3.f;
        (void)stairs.prepare(floor);
        (void)stairs.prepare(caster);
        const auto *out = stairs.prepare(decal);
        if (!frame) continue;
        expect(out && out != &decal &&
                std::all_of(out->vertices.begin(), out->vertices.end(),
                    [](const Vertex &v) { return near(v.position[1], 4.f + v.position[2] / 3.f); }),
            "the shadow follows the stair gradient on both ascent and descent across flat treads");
    }
    // A narrow ledge gives only one column of samples. A lower storey
    // provides a full grid, but must not tilt the shadow above it.
    for (bool ledge : {true, false}) {
        ActorShadows isolated;
        const float width = ledge ? 10.f : 180.f;
        const float base = ledge ? 0.f : -80.f;
        floor.vertices.clear();
        for (auto corner : {0, 1, 2, 2, 1, 3}) {
            Vertex v{};
            const float z = corner & 2 ? 160.f : -160.f;
            v.position = {corner & 1 ? width : -width, base + z * .25f, z, 1};
            floor.vertices.push_back(v);
        }
        caster.world[13] = caster.world[14] = decal.world[13] = decal.world[14] = 0;
        for (int frame = 0; frame < 2; ++frame) {
            isolated.begin_frame(ShadowQuality::Low);
            (void)isolated.prepare(floor);
            (void)isolated.prepare(caster);
            const auto *out = isolated.prepare(decal);
            expect(out && out != &decal &&
                    std::all_of(out->vertices.begin(), out->vertices.end(),
                        [](const Vertex &v) { return near(v.position[1], 0.f); }),
                "collinear samples and a lower storey preserve the original receiver");
        }
    }
    // A flat trail folds into an uphill bank. A single fitted plane cuts
    // through the bank even with the normal four units of foot clearance.
    caster.world[12] = decal.world[12] = 0;
    caster.vertices[0].position = {-96, 0, -96, 1};
    caster.vertices[1].position = {96, 0, -96, 1};
    caster.vertices[2].position = {96, 0, 96, 1};
    for (auto &v : decal.vertices) v.position[1] = 4;
    floor.vertices.clear();
    for (int side : {-1, 1}) {
        for (auto corner : {0, 1, 2, 2, 1, 3}) {
            Vertex v{};
            const float x = corner & 1 ? 180.f * side : 0.f;
            v.position = {x, std::max(0.f, .5f * x), corner & 2 ? 180.f : -180.f, 1};
            floor.vertices.push_back(v);
        }
    }
    for (bool mask : {false, true}) {
        ActorShadows bank;
        for (int i = 0; i < 2; ++i) {
            bank.begin_frame(ShadowQuality::Medium, 1, 100, false, mask);
            (void)bank.prepare(floor);
            (void)bank.prepare(caster);
            const auto *out = bank.prepare(decal);
            if (!i) continue;
            expect(out && out != &decal && !out->vertices.empty() &&
                    std::all_of(out->vertices.begin(), out->vertices.end(),
                        [](const Vertex &v) { return v.position[1] > std::max(0.f, .5f * v.position[0]); }),
                "both shadow paths stay above the two sides of a terrain fold");
            if (!mask || !out || out == &decal) continue;
            const auto &bent = *bank.silhouette(*out);
            auto flat = bent;
            flat.lift = {};
            flat.curved = false;
            std::vector<Vertex> replay;
            ActorShadows::quad(flat, bent, .5f, replay);
            bool smooth = bent.curved && replay.size() == out->vertices.size() && replay.size() > 6;
            for (std::size_t k = 0; smooth && k < replay.size(); ++k) {
                const auto &v = replay[k];
                const auto &end = out->vertices[k];
                const float lift = bent.lift_at(v.texcoord[0] + bent.border(), v.texcoord[1] + bent.border());
                smooth = v.texcoord == end.texcoord && near(v.position[1], end.position[1] - .5f * lift);
            }
            expect(smooth, "intermediate frames blend the receiver height without sliding the mask");
            bank.begin_frame(ShadowQuality::Medium, 1, 100, false, true);
            auto other = caster;
            auto sprite = decal;
            other.target.depth_address = sprite.target.depth_address = 4096;
            (void)bank.prepare(other);
            const auto *reset = bank.prepare(sprite);
            expect(reset && reset->vertices.size() == 6 && !bank.silhouette(*reset)->curved,
                "a fresh surface retains the single quad and no deformation from the previous actor");
        }
    }
    ActorShadows::Silhouette older{}, newer{};
    older.size = newer.size = 4;
    older.opacity = newer.opacity = 100;
    older.step_x = newer.step_x = {1, 0, 0};
    older.step_z = newer.step_z = {0, 0, 1};
    newer.corner = {8, 4, 0};
    older.mask[1][0] = 0b0011;
    newer.mask[1][0] = 0b0110;
    for (bool soft : {false, true}) {
        older.soft = newer.soft = soft;
        std::vector<Vertex> vertices;
        ActorShadows::blend(older, newer, 0.25f, vertices);
        bool overlap = false, entering = false, leaving = false;
        for (const auto &v : vertices) {
            expect(near(v.position[1], 1), "intermediate silhouette follows receiver motion");
            overlap |= v.color >> 24u == 100;
            entering |= v.color >> 24u == 25;
            leaving |= v.color >> 24u == 75;
        }
        expect(overlap && entering && leaving, "quarter frame preserves overlap and fades the two moving edges");
    }
    std::vector<Vertex> quad;
    ActorShadows::quad(older, newer, .25f, quad);
    expect(quad.size() == 6 && near(quad.front().position[0], 1.5f) && near(quad.back().position[1], 1.f),
        "replay moves the soft shadow quad with the interpolated ground plane");
    newer.soft = 2;
    ActorShadows::quad(older, newer, .5f, quad);
    expect(quad.empty(), "changing filter widths never combines incompatible masks");
    newer.soft = older.soft;
    ActorShadows::Silhouette edge{};
    edge.size = ActorShadows::kMaxResolution;
    edge.opacity = 100;
    edge.step_x = {1, 0, 0};
    edge.step_z = {0, 0, 1};
    edge.mask.back().back() = std::uint64_t{1} << 63;
    for (unsigned level : {2u, 3u, 4u}) {
        edge.soft = level;
        std::vector<Vertex> vertices;
        ActorShadows::blend(edge, edge, 0, vertices);
        unsigned peak = 0;
        for (const auto &v : vertices) peak = std::max(peak, v.color >> 24u);
        expect(peak ==
                (level == 2          ? 11u
                        : level == 3 ? 4u
                                     : 0u),
            "the last mask bit is filtered with a transparent border and invalid radii are rejected");
    }
    std::vector<Vertex> mismatch(1);
    newer.size = 32;
    ActorShadows::blend(older, newer, 0.5f, mismatch);
    expect(mismatch.empty(), "changing shadow quality between frames never combines different sample grids");
}

void checked_decode_progress_contract() {
    psprecomp::GuestMemory memory;
    floats(memory, vertices, 12.5f, -4.25f, 7.75f);
    std::vector<Vertex> decoded;
    bool exact = true;
    // The documented comparison counter logs each 100000 actual decodes.
    // Keep the work finite and verify every decoded payload, not only the log.
    for (unsigned run = 0; run < 100000; ++run)
        exact = (decode_vertices(memory, vertices, 3u << 7, 1, decoded) == 12 && decoded.size() == 1 &&
                    decoded[0].position == std::array<float, 4>{12.5f, -4.25f, 7.75f, 1}) &&
            exact;
    expect(exact, "comparison progress batch preserves all independently specified vertices");
}

}
int main() {
    const bool checked = std::getenv("MHP3RD_CHECK_DECODE") != nullptr;
    std::ostringstream diagnostics;
    auto *original_output = checked ? std::cout.rdbuf(diagnostics.rdbuf()) : nullptr;
    control_flow();
    bounded_list_and_offset_contracts();
    actor_shadow_contracts();
    shadow_floor_and_motion_contracts();
    vertex_formats();
    mirrored_vram_vertices_and_indices();
    draws();
    sparse_skinned_draws();
    sparse_boundaries();
    sparse_fractional_skinning();
    registers();
    matrices_transfer_copy();
    if (checked) {
        checked_decode_progress_contract();
        std::cout.rdbuf(original_output);
        std::cout << diagnostics.str();
        expect(diagnostics.str().find("[material] cmd=0x53 value=0x7") != std::string::npos,
            "material trace identifies the actual register and value");
        expect(diagnostics.str().find("[lighting] cmd=0x18") != std::string::npos &&
                diagnostics.str().find("[lit-draw] vtype=") != std::string::npos,
            "lighting trace includes command values and actual lit draw inputs");
        expect(diagnostics.str().find("[fbtex] block transfer 0x4006000") != std::string::npos &&
                diagnostics.str().find("[fbtex] unhandled GE command 0xff") != std::string::npos,
            "framebuffer trace identifies block transfers and ignored commands");
        expect(diagnostics.str().find("[decode-check] 100000 runs compared, 0 differed") != std::string::npos,
            "comparison progress reports its real bounded successful milestone");
        expect(diagnostics.str().find(" differs over ") == std::string::npos,
            "fast and scalar decoding agree exactly across format and skinning contracts");
        expect(diagnostics.str().find("[sparse-decode-check] referenced vertex differs") == std::string::npos,
            "gathered vertices agree exactly with independently indexed full-span reference vertices");
    }
    std::cout << (failures ? "FAIL" : "PASS") << ": GE contracts (" << failures << " failures)\n";
    return failures ? 1 : 0;
}
