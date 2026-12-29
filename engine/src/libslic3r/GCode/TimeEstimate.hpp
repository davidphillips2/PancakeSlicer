#ifndef slic3r_TimeEstimate_hpp_
#define slic3r_TimeEstimate_hpp_

#include "GCodeProcessor.hpp"
#include "MoveArchive.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#define SLIC3R_ALWAYS_INLINE __forceinline
#else
#define SLIC3R_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

namespace Slic3r {

inline bool is_timed_move(EMoveType type) { return type == EMoveType::Extrude || type == EMoveType::Travel || type == EMoveType::Wipe; }

template<class T> class CarriedVector
{
public:
    void start(size_t first_id, size_t room, size_t expected)
    {
        m_items.reserve(room + expected);
        m_items.resize(room);
        m_first    = room;
        m_first_id = first_id;
    }
    void prepend(const std::vector<T> &items)
    {
        if (items.size() > m_first) {
            m_items.insert(m_items.begin() + m_first, items.size() - m_first, T());
            m_first = items.size();
        }
        m_first -= items.size();
        m_first_id -= items.size();
        std::copy(items.begin(), items.end(), m_items.begin() + m_first);
    }
    void append(size_t count) { m_items.resize(m_items.size() + count); }
    T   &push_back(const T &item) { return m_items.emplace_back(item); }
    T   &emplace_back() { return m_items.emplace_back(); }

    size_t   first_id() const { return m_first_id; }
    size_t   end_id() const { return m_first_id + m_items.size() - m_first; }
    T       &operator[](size_t id) { return m_items[m_first + id - m_first_id]; }
    const T &operator[](size_t id) const { return m_items[m_first + id - m_first_id]; }
    void     copy_from(size_t id, std::vector<T> &out) const { out.assign(m_items.begin() + m_first + id - m_first_id, m_items.end()); }

private:
    std::vector<T> m_items;
    size_t         m_first{ 0 };
    size_t         m_first_id{ 0 };
};

struct GCodeProcessor::Estimate
{
    using Move  = GCodeProcessorResult::MoveVertex;
    using State = GCodeProcessorResult::MoveState;

    struct Context
    {
        MotionSettings motion;
        SkipType       skippable_type{ SkipType::stNone };
        unsigned int   layer_id{ 0 };
        float          feed_interval{ 0.f };
        bool           prepare_stage{ false };
        bool           nonplanar{ false };
    };

    struct Style
    {
        Move         move;
        unsigned int context{ 0 };
        bool         fixed_z{ false };
    };

    struct Record
    {
        AxisCoords   end;
        float        mm3_per_mm;
        unsigned int line_id;
        unsigned int g1_line_id;
        unsigned int remaining_internal_g1_lines;
        unsigned int style;
        EMoveType    type;
        uint8_t      flags;

        bool has(uint8_t flag) const { return (flags & flag) != 0; }
    };

    struct Jump
    {
        size_t     id;
        AxisCoords start;
        AxisCoords delta;
    };

    struct Flush
    {
        size_t    steps;
        size_t    moves;
        size_t    states;
        size_t    count;
        size_t    keep;
        float     additional_time;
        EMoveType target_move_type;
        bool      synchronize_at_end;
        size_t    finished;
        size_t    changed_states;
    };

    struct Carried
    {
        std::vector<Record>                      records;
        std::vector<Jump>                        jumps;
        std::vector<Style>                       styles;
        std::vector<Context>                     contexts;
        std::vector<State>                       states;
        std::array<std::vector<PlannedBlock>, 2> blocks;
        std::vector<std::pair<size_t, float>>    speeds;
        size_t                                   first_record{ 0 };
    };

    struct LookBack
    {
        struct Step
        {
            AxisCoords delta;
            float      feedrate;
            EMoveType  type;
            bool       follows_block;
            Context    context;
        };
        std::array<TimeMachine::State, 2> states;
        std::array<PlannedBlock, 2>       blocks;
        std::vector<Step>                 steps;
        bool                              after_tool_change{ false };
    };

    struct Result
    {
        std::array<float, 2> time{ 0.f, 0.f };
        float                cruise_feedrate{ 0.f };
        float                final_feedrate{ 0.f };
        std::array<float, 2> changes{ 0.f, 0.f };
        unsigned int         g1_line_id;
        unsigned int         remaining_internal_g1_lines;
        unsigned int         context;
        EMoveType            type;
        uint8_t              flags;

        bool has(uint8_t flag) const { return (flags & flag) != 0; }
    };

    struct SharedChunk
    {
        std::atomic<size_t> missing{ 0 };
        MoveArchive::Block *block{ nullptr };
    };

    struct Part
    {
        size_t                       count;
        Move                        *moves;
        JointPose                   *joints;
        MoveArchive::Block          *block;
        std::shared_ptr<SharedChunk> shared;
    };

    class Deltas
    {
    public:
        Deltas(const Estimate &estimate, size_t first)
            : m_estimate(estimate)
            , m_jump(std::lower_bound(estimate.jumps.begin(), estimate.jumps.end(), first, [](const Jump &jump, size_t id) { return jump.id < id; }))
        {}
        AxisCoords next(size_t id, const AxisCoords &from)
        {
            if (m_jump != m_estimate.jumps.end() && m_jump->id == id)
                return (m_jump++)->delta;
            AxisCoords        delta;
            const AxisCoords &end = m_estimate.records[id].end;
            for (size_t axis = 0; axis < delta.size(); ++axis)
                delta[axis] = end[axis] - from[axis];
            return delta;
        }

    private:
        const Estimate                   &m_estimate;
        std::vector<Jump>::const_iterator m_jump;
    };

    GCodeReader::ParsedBuffer buffer;
    size_t                    serial_from{ size_t(-1) };
    bool                      scanned{ false };

    CarriedVector<Record> records;
    std::vector<Jump>     jumps;
    std::vector<Style>    styles;
    std::vector<Context>  contexts;
    std::vector<State>    states;
    std::vector<Flush>    flushes;
    AxisCoords            start;
    LookBack              before;
    size_t                first_step{ 0 };
    size_t                steps{ 0 };

    std::array<CarriedVector<PlannedBlock>, 2> blocks;
    std::array<TimeMachine::State, 2>          last_states;
    size_t                                     finished_records{ 0 };
    Carried                                    tail;

    std::vector<Result>                                  results;
    std::vector<std::pair<size_t, float>>                speeds;
    std::vector<unsigned int>                            changed_states;
    ankerl::unordered_dense::map<uint64_t, unsigned int> temperature_states;
    size_t                                               boundary{ 0 };
    size_t                                               finished_moves{ 0 };

    std::vector<unsigned int> state_ids;
    Move                      previous_move;
    Vec3d                     previous_tip{ Vec3d::Zero() };
    std::vector<Part>         parts;

    bool            holds_step(size_t id) const { return (records[id].flags & (StepFlags::Step | StepFlags::OnPrevious)) == StepFlags::Step || (id + 1 < records.end_id() && records[id + 1].has(StepFlags::OnPrevious)); }
    struct Vertex
    {
        Vec3f        position{ Vec3f::Zero() };
        EMoveType    type{ EMoveType::Noop };
        unsigned int state{ 0 };
    };

    static Vertex vertex(const GCodeProcessor &processor, const Record &record, const Style &style)
    {
        if (record.has(StepFlags::OwnVertex))
            return { style.move.position, style.move.type, style.move.state };
        return { processor.vertex_position(record.end, style.fixed_z, style.move.extruder_id), record.type, style.move.state };
    }
    static void     write_vertex(Move &move, const Vertex &vertex, const Record &record, const Style &style, float delta_extruder)
    {
        move = style.move;
        if (record.has(StepFlags::OwnVertex))
            return;
        move.gcode_id       = record.line_id;
        move.type           = record.type;
        move.position       = vertex.position;
        move.delta_extruder = delta_extruder;
        move.mm3_per_mm     = record.mm3_per_mm;
    }
    static Move     vertex(const GCodeProcessor &processor, const Record &record, const Style &style, const AxisCoords &delta);
    static uint64_t temperature_key(unsigned int state, float temperature)
    {
        uint32_t bits;
        std::memcpy(&bits, &temperature, sizeof(bits));
        return uint64_t(state) << 32 | bits;
    }
    void commit_times(GCodeProcessorResult &result, TimeMachine &machine, const Flush &flush, size_t mode, size_t first);
};

struct GCodeProcessor::Estimator
{
    static constexpr size_t       CarriedSteps   = TimeProcessor::Planner::refresh_threshold;
    static constexpr size_t       CarriedRecords = 2 * CarriedSteps;
    static constexpr unsigned int NoStyle        = static_cast<unsigned int>(-1);

    bool                         serial{ false };
    bool                         waits{ true };
    size_t                       handed_layers{ 0 };
    std::atomic<size_t>          settled_layers{ 0 };
    size_t                       next_step{ 0 };
    size_t                       next_record{ 0 };
    size_t                       open_blocks{ 0 };
    AxisCoords                   last_end;
    Vec3f                        last_position{ Vec3f::Zero() };
    unsigned int                 last_style{ NoStyle };
    bool                         context_stale{ true };
    bool                         style_stale{ true };
    bool                         start_stale{ true };
    float                        feedrate{ 0.f };
    float                        width{ 0.f };
    float                        height{ 0.f };
    std::array<unsigned int, 15> styles;
    Estimate::LookBack           look_back;
    std::array<unsigned int, 2>  recent_states{ 0, 0 };
    ankerl::unordered_dense::map<Estimate::State, unsigned int, MoveStateHash> state_ids;

    Estimate::Carried carried;

    Estimate::Move                         last_move;
    Vec3d                                  last_tip{ Vec3d::Zero() };
    std::shared_ptr<Estimate::SharedChunk> open_chunk;

    void resume_serial(GCodeProcessor &processor, const Estimate::Carried &open) const;
    bool settles();
};

inline size_t moved_axes(const std::array<double, 4> &delta)
{
    const auto moves = [&delta](Axis axis) { return float(std::abs(delta[axis])) > 0.0f; };
    const bool x = moves(X), y = moves(Y);
    return x && y ? 4 : x ? X : y ? Y : moves(Z) ? Z : moves(E) ? E : 4;
}

inline void GCodeProcessor::add_record(EMoveType type, const AxisCoords &delta, const ScannedStep *step)
{
    Estimator &scan = *m_estimator;
    Estimate  &e    = *m_scan;
    if (scan.style_stale || m_feedrate != scan.feedrate || m_width != scan.width || m_height != scan.height) {
        scan.styles.fill(Estimator::NoStyle);
        scan.style_stale = false;
        scan.feedrate    = m_feedrate;
        scan.width       = m_width;
        scan.height      = m_height;
    }
    const size_t  axes  = moved_axes(delta);
    unsigned int &style = scan.styles[(type == EMoveType::Travel ? 0 : type == EMoveType::Retract || type == EMoveType::Unretract ? 5 : 10) + axes];
    if (style == Estimator::NoStyle)
        style = add_style(type, axes);
    const bool own_delta = step != nullptr && ((step->flags & StepFlags::OnPrevious) != 0 || step->delta[Z] != delta[Z]);
    if (own_delta || (scan.start_stale && m_start_position != scan.last_end))
        e.jumps.push_back({ e.records.end_id(), m_start_position, step != nullptr ? step->delta : delta });
    scan.start_stale = false;

    Estimate::Record &record           = e.records.emplace_back();
    record.end                         = m_end_position;
    record.mm3_per_mm                  = m_mm3_per_mm;
    record.line_id                     = m_last_line_id;
    record.g1_line_id                  = m_g1_line_id;
    record.remaining_internal_g1_lines = step != nullptr ? step->remaining_internal_g1_lines : 0;
    record.style                       = style;
    record.type                        = type;
    record.flags                       = step != nullptr ? step->flags : 0;
    scan.last_end                      = m_end_position;
    scan.last_style                    = style;
}

inline Vec3f GCodeProcessor::vertex_position(const AxisCoords& end, bool fixed_z, unsigned char filament_id) const
{
    const float  store_z = fixed_z ? m_first_layer_height : end[Z] - m_z_offset;
    const Vec3f &offset  = m_extruder_offsets[filament_id];
    return { float(end[X] + m_x_offset) + offset.x(), float(end[Y] + m_y_offset) + offset.y(), store_z + offset.z() };
}

template<class Block> void plan_block_speeds(Block *blocks, size_t count)
{
    const auto allowable_speed = [](float acceleration, float target_velocity, float distance) {
        const float value = std::max(0.0f, sqr(target_velocity) - 2.0f * acceleration * distance);
        return std::sqrt(value);
    };

    for (size_t i = count - 1; i > 0; --i) {
        Block       &curr            = blocks[i - 1];
        const Block &next            = blocks[i];
        const float  max_entry_speed = curr.max_entry_speed;
        if (curr.feedrate_profile.entry != max_entry_speed || next.recalculate) {
            const float new_entry_speed = curr.nominal_length ? max_entry_speed :
                std::min(max_entry_speed, allowable_speed(-curr.acceleration, next.feedrate_profile.entry, curr.distance));
            if (curr.feedrate_profile.entry != new_entry_speed) {
                curr.feedrate_profile.entry = new_entry_speed;
                curr.recalculate = true;
            }
        }
    }

    for (size_t i = 0; i + 1 < count; ++i) {
        const Block &prev = blocks[i];
        Block       &curr = blocks[i + 1];
        if (!prev.nominal_length && prev.feedrate_profile.entry < curr.feedrate_profile.entry) {
            const float new_entry_speed = allowable_speed(-prev.acceleration, prev.feedrate_profile.entry, prev.distance);
            if (new_entry_speed < curr.feedrate_profile.entry) {
                curr.feedrate_profile.entry = new_entry_speed;
                curr.recalculate = true;
            }
        }
    }

    if (blocks[0].smooth_acceleration > 0.0f) {
        static thread_local std::vector<float> s2;
        s2.resize(count + 1);
        s2[0] = sqr(blocks[0].feedrate_profile.entry);
        for (size_t i = 1; i < count; ++i) {
            const float limit = sqr(blocks[i].max_entry_speed);
            s2[i] = std::min(limit, s2[i - 1] + 2.0f * blocks[i - 1].distance * blocks[i - 1].smooth_acceleration);
        }
        s2[count] = sqr(blocks[count - 1].safe_feedrate);
        for (size_t i = count; i-- > 0;)
            s2[i] = std::min(s2[i], s2[i + 1] + 2.0f * blocks[i].distance * blocks[i].smooth_acceleration);
        for (size_t i = 0; i < count; ++i) {
            Block &b = blocks[i];
            if (b.smooth_acceleration <= 0.0f)
                continue;
            const float cap = std::sqrt(0.5f * (s2[i] + s2[i + 1]) + b.distance * b.smooth_acceleration);
            if (cap != b.smooth_cruise) {
                b.smooth_cruise = cap;
                b.recalculate   = true;
            }
        }
    }

    for (size_t i = 1; i < count; ++i) {
        if (blocks[i - 1].recalculate || blocks[i].recalculate)
            blocks[i - 1].feedrate_profile.exit = blocks[i].feedrate_profile.entry;
        blocks[i - 1].recalculate = false;
    }
    blocks[count - 1].feedrate_profile.exit = blocks[count - 1].safe_feedrate;
    blocks[count - 1].recalculate           = false;
}

}

#endif
