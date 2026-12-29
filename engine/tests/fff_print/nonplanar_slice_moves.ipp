#pragma once
#include "libslic3r/CustomGCode.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/GCode/MoveArchive.hpp"
#include "libslic3r/Nonplanar/Research.hpp"
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/nowide/fstream.hpp>
#include <boost/system/error_code.hpp>
#include <nlohmann/json.hpp>
#include <oneapi/tbb/parallel_for.h>
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <initializer_list>
#include <ios>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
class MoveSink
{
public:
    explicit MoveSink(std::ostream &out) : m_out(out) { m_data.reserve(Capacity); }
    void write(const char *bytes, size_t size)
    {
        if (m_data.size() + size > Capacity) flush();
        m_data.insert(m_data.end(), bytes, bytes + size);
    }
    void flush()
    {
        m_out.write(m_data.data(), std::streamsize(m_data.size()));
        m_data.clear();
    }
private:
    static constexpr size_t Capacity = size_t(1) << 20;
    std::ostream     &m_out;
    std::vector<char> m_data;
};

struct MoveCursor
{
    char *at;
    void write(const char *bytes, size_t size)
    {
        std::memcpy(at, bytes, size);
        at += size;
    }
};

template<class Out, class T> void move_le(Out &out, T value)
{
    static_assert(std::is_integral_v<T>);
    using U = std::make_unsigned_t<T>;
    const U bits = static_cast<U>(value);
    char bytes[sizeof(T)];
    for (size_t i = 0; i < sizeof(T); ++i) bytes[i] = char(bits >> (8 * i));
    out.write(bytes, sizeof(bytes));
}
template<class Out> void move_float(Out &out, float value)
{
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    move_le(out, bits);
}

void write_moves(const std::string &path, const GCodeProcessorResult &result, const std::vector<std::string> &filaments,
                 const nlohmann::json &statistics, bool extended)
{
    const char *road_ids_env = Slic3r::research_switch("NP_NATIVE_ROAD_IDS");
    const bool road_ids = road_ids_env != nullptr && *road_ids_env != '\0' && std::string(road_ids_env) != "0";
    static_assert(uint8_t(EMoveType::Count) < 128, "Move type must leave bit 7 for internal_only");
    struct Layer { uint32_t id; uint64_t first; float z; float extrusion_z; };
    std::vector<Layer> layers;
    MoveReader scan(result);
    for (size_t i = 1; i < scan.size(); ++i) {
        const auto &move = scan[i];
        const auto &state = result.state(move);
        float z = state.print_z;
        if (z <= 0.f && !result.belt_tilt_angle && move.type == EMoveType::Extrude && state.nonplanar_patch_shell == 0xFF)
            z = move.position.z();
        const float extrusion_z = move.type == EMoveType::Extrude && move.extrusion_role != erCustom ? move.position.z() : 0.f;
        if (layers.empty() || layers.back().id != move.layer_id)
            layers.push_back({move.layer_id, i, z, extrusion_z});
        else {
            layers.back().z = std::max(layers.back().z, z);
            layers.back().extrusion_z = std::max(layers.back().extrusion_z, extrusion_z);
        }
    }
    for (Layer &layer : layers)
        if (layer.z <= 0.f) layer.z = layer.extrusion_z;
    std::vector<std::string> colors = result.extruder_colors;
    for (const auto &item : result.custom_gcode_per_print_z)
        if (item.type == CustomGCode::ColorChange) colors.push_back(item.color);
    if (!result.custom_gcode_per_print_z.empty()) colors.emplace_back("#808080");
    std::vector<std::string> filament_names = result.settings_ids.filament;
    if (filament_names.size() < filaments.size()) filament_names.resize(filaments.size());
    for (size_t i = 0; i < filaments.size(); ++i)
        if (filament_names[i].empty()) filament_names[i] = filaments[i];
    nlohmann::json metadata = {{"extruder_colors", result.extruder_colors}, {"color_print_colors", colors},
        {"filament_names", filament_names}, {"statistics", statistics}, {"estimated_times", nlohmann::json::array()},
        {"belt_tilt_angle", result.belt_tilt_angle}, {"belt_z_origin", result.belt_z_origin},
        {"machine_frame_transform_active", result.machine_frame_transform_active}};
    for (const auto &mode : result.print_statistics.modes)
        metadata["estimated_times"].push_back({{"time", mode.time}, {"prepare_time", mode.prepare_time}});
    const std::string json = metadata.dump();
    if (result.move_states.size() > UINT32_MAX || layers.size() > UINT32_MAX)
        throw std::runtime_error("move stream table exceeds uint32 range");
    const fs::path destination(path);
    const fs::path temporary = destination.parent_path() / fs::unique_path(destination.filename().string() + ".%%%%%%.tmp");
    try {
        boost::nowide::ofstream file(temporary.string(), std::ios::binary | std::ios::trunc);
        MoveSink out(file);
        out.write("ORCAMV01", 8);
        const uint32_t record_size = 52u + (extended ? 8u : 0u) + (road_ids ? 4u : 0u);
        for (uint32_t value : {64u, record_size, 32u, 16u, 1u, (extended ? 1u : 0u) | (road_ids ? 2u : 0u)}) move_le(out, value);
        move_le(out, uint64_t(result.moves.size()));
        move_le(out, uint32_t(result.move_states.size()));
        move_le(out, uint32_t(layers.size()));
        move_le(out, uint64_t(json.size()));
        move_le(out, uint64_t(0));
        for (const auto &state : result.move_states) {
            for (float value : {state.fan_speed, state.temperature, state.pressure_advance, state.acceleration, state.jerk, state.print_z})
                move_float(out, value);
            move_le(out, int32_t(state.object_label_id));
            move_le(out, uint8_t(state.nonplanar_patch_shell));
            move_le(out, int8_t(state.nonplanar_band));
            move_le(out, int16_t(state.nonplanar_patch));
        }
        out.flush();
        constexpr size_t batch = size_t(1) << 18;
        std::vector<char> records(std::min(batch, result.moves.size()) * record_size);
        for (size_t first = 0; first < result.moves.size(); first += batch) {
            const size_t last = std::min(first + batch, result.moves.size());
            tbb::parallel_for(first / MoveReader::block_size, (last + MoveReader::block_size - 1) / MoveReader::block_size, [&](size_t block) {
                MoveReader moves(result);
                const size_t begin = block * MoveReader::block_size, end = std::min(begin + MoveReader::block_size, last);
                MoveCursor cursor{ records.data() + (begin - first) * record_size };
                for (size_t move_index = begin; move_index < end; ++move_index) {
                    const auto &move = moves[move_index];
                    move_le(cursor, uint32_t(move.gcode_id));
                    move_le(cursor, uint8_t(uint8_t(move.type) | (move.internal_only ? 0x80 : 0)));
                    move_le(cursor, uint8_t(move.extrusion_role));
                    move_le(cursor, uint8_t(move.extruder_id));
                    move_le(cursor, uint8_t(move.cp_color_id));
                    for (float value : {move.position.x(), move.position.y(), move.position.z(), move.delta_extruder,
                            move.feedrate, move.width, move.height, move.mm3_per_mm,
                            move.time[size_t(PrintEstimatedStatistics::ETimeMode::Normal)]}) move_float(cursor, value);
                    move_le(cursor, uint32_t(move.layer_id));
                    move_le(cursor, uint32_t(move.state));
                    if (extended) {
                        move_float(cursor, move.actual_feedrate);
                        const auto &clearance = result.clearance_report.per_move;
                        move_float(cursor, move_index < clearance.size() && std::isfinite(clearance[move_index]) ?
                            clearance[move_index] : std::numeric_limits<float>::quiet_NaN());
                    }
                    if (road_ids)
                        move_le(cursor, result.state(move).native_road_id);
                }
            });
            file.write(records.data(), std::streamsize((last - first) * record_size));
        }
        for (const Layer &layer : layers) {
            move_le(out, layer.id); move_le(out, layer.first); move_float(out, layer.z);
        }
        out.write(json.data(), json.size());
        out.flush();
        file.close();
        if (!file) throw std::runtime_error("cannot write move stream " + path);
        fs::rename(temporary, destination);
    } catch (...) {
        boost::system::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
}
}
