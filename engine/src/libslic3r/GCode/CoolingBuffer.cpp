#include "../GCode.hpp"
#include "../LocalesUtils.hpp"
#include "libslic3r/Extruder.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/libslic3r.h"
#include "libslic3r/Circle.hpp"
#include "CoolingBuffer.hpp"
#include "ConformalCooling.hpp"
#include "WallContinuity.hpp"
#include "PlainDecimal.hpp"
#include "libslic3r/Nonplanar/LoopPile.hpp"
#include <algorithm>
#include <array>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/algorithm/string/replace.hpp>
#include <boost/log/trivial.hpp>
#include <tbb/parallel_for.h>
#include <cstddef>
#include <cstdlib>
#include <cmath>
#include <charconv>
#include <cstring>
#include <cstdio>
#include <iostream>
#include <float.h>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>
#include <utility>

#if 0
    #define DEBUG
    #define _DEBUG
    #undef NDEBUG
#endif

#include <assert.h>
#include "libslic3r/Config.hpp"
#include "libslic3r/GCodeWriter.hpp"
#include "libslic3r/DynamicPrintConfig.hpp"

namespace Slic3r {

void CoolingBuffer::reset(const Vec3d &position)
{
    m_nominal_feed = m_emitted_feed = 0.;
    m_belt_band_active = false;
    m_current_pos.fill(0.f);
    m_current_pos[0] = float(position.x());
    m_current_pos[1] = float(position.y());
    m_current_pos[2] = float(position.z());
    m_current_pos[4] = float(m_config.travel_speed.get_at(m_current_nozzle));
    m_fans          = { -1, -1, -1 };
    m_next_pos      = m_current_pos;
    m_next_extruder = m_current_extruder;
    m_linked.reset();
    m_fan_layer_time = std::numeric_limits<float>::infinity();
    m_min_layer_time = 0.f;
}

void CoolingBuffer::set_current_extruder(unsigned int extruder_id, unsigned int nozzle_id)
{
    m_current_extruder = m_next_extruder = extruder_id;
    m_current_nozzle                     = nozzle_id;
}

struct CoolingLine
{
    enum Type {
        TYPE_SET_TOOL           = 1 << 0,
        TYPE_EXTRUDE_END        = 1 << 1,
        TYPE_OVERHANG_FAN_START = 1 << 2,
        TYPE_OVERHANG_FAN_END   = 1 << 3,
        TYPE_G0                 = 1 << 4,
        TYPE_G1                 = 1 << 5,
        TYPE_ADJUSTABLE         = 1 << 6,
        TYPE_EXTERNAL_PERIMETER = 1 << 7,
        TYPE_HAS_F              = 1 << 8,
        TYPE_WIPE               = 1 << 9,
        TYPE_G4                 = 1 << 10,
        TYPE_G92                = 1 << 11,
        TYPE_G2                 = 1 << 12,
        TYPE_G3                 = 1 << 13,
        TYPE_FORCE_RESUME_FAN   = 1 << 14,
        TYPE_SUPPORT_INTERFACE_FAN_START     = 1 << 15,
        TYPE_SUPPORT_INTERFACE_FAN_END       = 1 << 16,
        TYPE_INTERNAL_BRIDGE_FAN_START = 1 << 17,
        TYPE_INTERNAL_BRIDGE_FAN_END   = 1 << 18,
        TYPE_IRONING_FAN_START         = 1 << 19,
        TYPE_IRONING_FAN_END           = 1 << 20,
        TYPE_BELT_BAND_START           = 1 << 21,
        TYPE_BELT_BAND_END             = 1 << 22,
        TYPE_KEEP_VERBATIM             = 1 << 23,
        TYPE_NP_FAN                    = 1 << 24,
        TYPE_NP_FAN_END                = 1 << 25,
        TYPE_NP_PASS_BEGIN             = 1 << 26,
        TYPE_NP_PASS_HOLD              = 1 << 27,
        TYPE_LOOP_FAN                  = 1 << 28,
        TYPE_LOOP_FAN_END              = 1 << 29,
    };

    CoolingLine(unsigned int type, size_t  line_start, size_t  line_end) :
        type(type), line_start(line_start), line_end(line_end),
        length(0.f), feedrate(0.f), time(0.f), time_max(0.f), slowdown(false) {}

    bool adjustable(bool slowdown_external_perimeters) const {
        return (this->type & TYPE_ADJUSTABLE) &&
               (! (this->type & TYPE_EXTERNAL_PERIMETER) || slowdown_external_perimeters) &&
               this->time < this->time_max;
    }

    bool adjustable() const {
        return (this->type & TYPE_ADJUSTABLE) && this->time < this->time_max;
    }

    size_t  type;
    size_t  line_start;
    size_t  line_end;
    float   length;
    float   feedrate;
    float   time;
    float   time_max;
    bool    slowdown;
    uint32_t back  = 0;
    float   value  = 0.f;
    float   value2 = 0.f;
    int     wall   = -1;
};

static unsigned int part_cooling_fan_min_pwm(const PrintConfig &config)
{
    return static_cast<unsigned int>(std::max(0, config.part_cooling_fan_min_pwm.value));
}

struct PerExtruderAdjustments
{
    float elapsed_time_total() const {
        float time_total = 0.f;
        for (const CoolingLine &line : lines)
            time_total += line.time;
        return time_total;
    }
    float maximum_time_after_slowdown(bool slowdown_external_perimeters) const {
        float time_total = 0.f;
        for (const CoolingLine &line : lines)
            if (line.adjustable(slowdown_external_perimeters)) {
                if (line.time_max == FLT_MAX)
                    return FLT_MAX;
                else
                    time_total += line.time_max;
            } else
                time_total += line.time;
        return time_total;
    }
    void allow_slower(float factor) {
        slow_down_min_speed *= factor;
        for (CoolingLine &line : lines)
            if (line.time_max > line.time)
                line.time_max = std::max(line.time, line.time_max / factor);
    }
    float adjustable_time(bool slowdown_external_perimeters) const {
        float time_total = 0.f;
        for (const CoolingLine &line : lines)
            if (line.adjustable(slowdown_external_perimeters))
                time_total += line.time;
        return time_total;
    }
    float non_adjustable_time(bool slowdown_external_perimeters) const {
        float time_total = 0.f;
        for (const CoolingLine &line : lines)
            if (! line.adjustable(slowdown_external_perimeters))
                time_total += line.time;
        return time_total;
    }
    float slowdown_to_minimum_feedrate(bool slowdown_external_perimeters) {
        float time_total = 0.f;
        for (CoolingLine &line : lines) {
            if (line.adjustable(slowdown_external_perimeters)) {
                assert(line.time_max >= 0.f && line.time_max < FLT_MAX);
                line.slowdown = true;
                line.time     = line.time_max;
                if (line.time > 0.f)
                    line.feedrate = line.length / line.time;
            }
            time_total += line.time;
        }
        this->time_total = time_total;
        return time_total;
    }
    float slow_down_proportional(float factor, bool slowdown_external_perimeters) {
        assert(factor >= 1.f);
        float time_total = 0.f;
        for (CoolingLine &line : lines) {
            if (line.adjustable(slowdown_external_perimeters)) {
                line.slowdown = true;
                line.time     = std::min(line.time_max, line.time * factor);
                if (line.time > 0.f)
                    line.feedrate = line.length / line.time;
            }
            time_total += line.time;
        }
        this->time_total = time_total;
        return time_total;
    }

    void sort_lines_by_decreasing_feedrate() {
        std::sort(lines.begin(), lines.end(), [](const CoolingLine &l1, const CoolingLine &l2) {
            bool adj1 = l1.adjustable();
            bool adj2 = l2.adjustable();
            return (adj1 == adj2) ? l1.feedrate > l2.feedrate : adj1;
        });
        for (n_lines_adjustable = 0;
            n_lines_adjustable < lines.size() && this->lines[n_lines_adjustable].adjustable();
            ++ n_lines_adjustable);
        time_non_adjustable = 0.f;
        for (size_t i = n_lines_adjustable; i < lines.size(); ++ i)
            time_non_adjustable += lines[i].time;
    }

    float time_stretch_when_slowing_down_to_feedrate(float min_feedrate) const {
        float time_stretch = 0.f;
        assert(this->slow_down_min_speed < min_feedrate + EPSILON);
        for (size_t i = 0; i < n_lines_adjustable; ++ i) {
            const CoolingLine &line = lines[i];
            if (line.feedrate > min_feedrate)
                time_stretch += line.time * (line.feedrate / min_feedrate - 1.f);
        }
        return time_stretch;
    }

    void slow_down_to_feedrate(float min_feedrate) {
        assert(this->slow_down_min_speed < min_feedrate + EPSILON);
        float time_total = 0.f;
        for (size_t i = 0; i < n_lines_adjustable; ++ i) {
            CoolingLine &line = lines[i];
            if (line.feedrate > min_feedrate) {
                line.time *= std::max(1.f, line.feedrate / min_feedrate);
                line.feedrate = min_feedrate;
                line.slowdown = true;
            }
            time_total += line.time;
        }
        this->time_total = time_total;
    }

    unsigned int                extruder_id         = 0;
    bool                        cooling_slow_down_enabled = false;
    float                       slow_down_layer_time = 0.f;
    float                       slow_down_min_speed     = 0.f;
    
    bool                        dont_slow_down_outer_wall = false;


    std::vector<CoolingLine>    lines;
    LayerWalls                  walls;
    size_t                      n_lines_adjustable  = 0;
    float                       time_non_adjustable = 0;
    float                       time_total          = 0;
    float                       time_maximum        = 0;

    size_t                      idx_line_begin      = 0;
    size_t                      idx_line_end        = 0;
};

struct CoolingBuffer::Scratch
{
    std::vector<std::vector<CoolingLine>> by_extruder;
    std::vector<const CoolingLine *>      sorted;
    std::string                           gcode;
};

struct CoolingBuffer::Lines
{
    std::vector<PerExtruderAdjustments> by_extruder;
    std::vector<PerExtruderAdjustments> unslowed;
};

float new_feedrate_to_reach_time_stretch(
    std::vector<PerExtruderAdjustments*>::const_iterator it_begin, std::vector<PerExtruderAdjustments*>::const_iterator it_end,
    float min_feedrate, float time_stretch, size_t max_iter = 20)
{
	float new_feedrate = min_feedrate;
    for (size_t iter = 0; iter < max_iter; ++ iter) {
        double nomin = 0;
        double denom = time_stretch;
        for (auto it = it_begin; it != it_end; ++ it) {
			assert((*it)->slow_down_min_speed < min_feedrate + EPSILON);
			for (size_t i = 0; i < (*it)->n_lines_adjustable; ++i) {
				const CoolingLine &line = (*it)->lines[i];
                if (line.feedrate > min_feedrate) {
                    nomin += (double)line.time * (double)line.feedrate;
                    denom += (double)line.time;
                }
            }
        }
        assert(denom > 0);
        if (denom < 0)
            return min_feedrate;
        new_feedrate = (float)(nomin / denom);
        assert(new_feedrate > min_feedrate - EPSILON);
        if (new_feedrate < min_feedrate + EPSILON)
            goto finished;
        for (auto it = it_begin; it != it_end; ++ it)
			for (size_t i = 0; i < (*it)->n_lines_adjustable; ++i) {
				const CoolingLine &line = (*it)->lines[i];
                if (line.feedrate > min_feedrate && line.feedrate < new_feedrate)
                    goto not_finished_yet;
            }
        goto finished;
not_finished_yet:
        min_feedrate = new_feedrate;
    }

finished:
#ifndef NDEBUG
    {
        float time_stretch_final = 0.f;
        for (auto it = it_begin; it != it_end; ++ it)
            time_stretch_final += (*it)->time_stretch_when_slowing_down_to_feedrate(new_feedrate);
        assert(std::abs(time_stretch - time_stretch_final) < EPSILON);
    }
#endif

	return new_feedrate;
}

static constexpr float  smoothed_range       = 10.f;
static constexpr size_t max_layers_lookahead = 32;
static constexpr float  min_stretched_speed  = 10.f;

CoolingBuffer::CoolingBuffer(GCode &gcodegen) : m_config(gcodegen.config()), m_gcodegen(gcodegen), m_toolchange_prefix(gcodegen.writer().toolchange_prefix()), m_current_extruder(0), m_current_nozzle(0), m_gentle_moves(gcodegen.config())
{
    m_wall_speed_ratio = 1.f + 0.01f * float(m_config.max_outer_wall_speed_change.value);
    m_layer_time_ratio = 1.f + 0.01f * float(m_config.max_layer_time_change.value);
    m_lookahead        = 0;
    for (const float ratio : {m_wall_speed_ratio, m_layer_time_ratio})
        if (ratio > 1.f)
            m_lookahead = std::max(m_lookahead, size_t(std::min(std::ceil(std::log(smoothed_range) / std::log(ratio)), float(max_layers_lookahead))));

    const std::vector<Extruder> &extruders = gcodegen.writer().extruders();
    m_extruder_ids.reserve(extruders.size());
    for (const Extruder &ex : extruders) {
        m_num_extruders = std::max(ex.id() + 1, m_num_extruders);
        m_extruder_ids.emplace_back(ex.id());
    }
    this->reset(gcodegen.writer().get_position());
}

CoolingBuffer::~CoolingBuffer() = default;

static float limit_wall_speed(PerExtruderAdjustments &adjustment)
{
    float added = 0.f;
    for (CoolingLine &line : adjustment.lines)
        if (line.wall >= 0 && line.feedrate > adjustment.walls.limits[line.wall]) {
            const float limit = adjustment.walls.limits[line.wall];
            const float time  = line.time * line.feedrate / limit;
            added += time - line.time;
            line.time     = time;
            line.feedrate = limit;
            line.slowdown = true;
        }
    return added;
}

static bool mostly_continue(const std::vector<PerExtruderAdjustments> &adjustments, std::vector<int32_t> LayerWalls::*touching)
{
    size_t total = 0, shared = 0;
    for (const PerExtruderAdjustments &adjustment : adjustments) {
        const std::vector<int32_t> &walls = adjustment.walls.*touching;
        total += walls.size();
        shared += size_t(std::count_if(walls.begin(), walls.end(), [](int32_t wall) { return wall >= 0; }));
    }
    return total > 0 && 2 * shared >= total;
}

static float stretch_inner_lines(std::vector<PerExtruderAdjustments> &adjustments, float need)
{
    std::vector<CoolingLine *> lines;
    float                      fast = min_stretched_speed;
    for (PerExtruderAdjustments &adjustment : adjustments)
        if (adjustment.cooling_slow_down_enabled)
            for (CoolingLine &line : adjustment.lines)
                if (line.adjustable(false) && line.feedrate > min_stretched_speed) {
                    lines.emplace_back(&line);
                    fast = std::max(fast, line.feedrate);
                }
    auto time_at = [](const CoolingLine &line, float speed) {
        return line.feedrate > speed ? std::min(line.time_max, line.time * line.feedrate / speed) : line.time;
    };
    auto stretched = [&lines, &time_at](float speed) {
        float added = 0.f;
        for (const CoolingLine *line : lines)
            added += time_at(*line, speed) - line->time;
        return added;
    };
    float slow = min_stretched_speed;
    if (stretched(slow) < need)
        fast = slow;
    for (int iter = 0; iter < 20 && fast - slow > 0.1f; ++iter) {
        const float speed = 0.5f * (slow + fast);
        (stretched(speed) < need ? fast : slow) = speed;
    }
    const float added = stretched(slow);
    for (CoolingLine *line : lines)
        if (const float time = time_at(*line, slow); time > line->time) {
            line->feedrate *= line->time / time;
            line->time     = time;
            line->slowdown = true;
        }
    return added;
}

std::unique_ptr<CoolingBuffer::Scratch> CoolingBuffer::take_scratch() const
{
    std::lock_guard<std::mutex> lock(m_scratch_mutex);
    if (m_scratch.empty())
        return std::make_unique<Scratch>();
    std::unique_ptr<Scratch> scratch = std::move(m_scratch.back());
    m_scratch.pop_back();
    return scratch;
}

void CoolingBuffer::give_scratch(std::unique_ptr<Scratch> scratch) const
{
    std::lock_guard<std::mutex> lock(m_scratch_mutex);
    m_scratch.emplace_back(std::move(scratch));
}

static bool is_position_line(std::string_view line)
{
    return line.size() > 3 && line[0] == 'G' && ((line[2] == ' ' && line[1] >= '0' && line[1] <= '3') || (line[1] == '9' && line[2] == '2' && line[3] == ' '));
}

template<typename Store> static void read_position_words(std::string_view line, Store store)
{
    static constexpr std::string_view axes = "XYZEF";
    const char *c = line.data() + 3, *const end = line.data() + line.size();
    for (;;) {
        for (; c != end && (*c == ' ' || *c == '\t'); ++c);
        if (c == end || *c == ';')
            return;
        if (const size_t axis = axes.find(*c); axis != std::string_view::npos) {
            ++c;
            store(axis, std::string_view(c, end - c));
        }
        for (; c != end && *c != ' ' && *c != '\t'; ++c);
    }
}

static CoolingBuffer::Feeds last_feeds(std::string_view text)
{
    const auto is_move = [](std::string_view line) { return line.size() > 2 && line[0] == 'G' && line[1] >= '0' && line[1] <= '3' && line[2] == ' '; };
    CoolingBuffer::Feeds feeds;
    for (size_t f = text.rfind(" F"); f != std::string_view::npos;) {
        const size_t           before = text.rfind('\n', f);
        const size_t           start  = before == std::string_view::npos ? 0 : before + 1;
        const std::string_view line   = text.substr(start, text.find('\n', f) - start);
        if (const size_t first = line.find(" F"); is_move(line) && line.find(';') > first) {
            const double feed = atof_decimal_point(line.substr(first + 2));
            if (!feeds.found)
                feeds.nominal = feed;
            feeds.found = true;
            if (feed > 0.) {
                feeds.emitted = feed;
                break;
            }
        }
        if (start == 0)
            break;
        f = text.rfind(" F", start - 1);
    }
    return feeds;
}

CoolingBuffer::Job CoolingBuffer::scan(std::string &&gcode, size_t layer_id, bool flush, bool last_layer) const
{
    constexpr size_t                  max_lines = 4096;
    static constexpr std::string_view axes      = "XYZEF";
    Job job;
    job.gcode      = std::move(gcode);
    job.layer_id   = layer_id;
    job.layers     = 1;
    job.flush      = flush;
    job.last_layer = last_layer;
    const std::string_view text(job.gcode);
    std::array<bool, 5>   &seen = job.position_seen;
    const auto take = [&job, &seen](std::string_view line) {
        std::array<bool, 5> here{};
        read_position_words(line, [&job, &seen, &here](size_t axis, std::string_view word) {
            if (seen[axis])
                return;
            const float value       = float(atof_decimal_point(word));
            job.last_position[axis] = axis == 4 ? value / 60.f : value;
            here[axis]              = true;
        });
        for (size_t axis = 0; axis < here.size(); ++axis)
            seen[axis] = seen[axis] || here[axis];
    };

    size_t end = text.size();
    for (size_t lines = 0; end > 0 && lines < max_lines && std::find(seen.begin(), seen.end(), false) != seen.end(); ++lines) {
        const size_t before = end < 2 ? std::string_view::npos : text.rfind('\n', end - 2);
        const size_t start  = before == std::string_view::npos ? 0 : before + 1;
        if (const std::string_view line = text.substr(start, end - start - (text[end - 1] == '\n' ? 1 : 0)); is_position_line(line))
            take(line);
        end = start;
    }
    const std::string_view unread = text.substr(0, end);
    for (size_t axis = 0; axis < axes.size(); ++axis) {
        std::string_view last;
        for (size_t at = seen[axis] ? std::string_view::npos : unread.find(axes[axis]); at != std::string_view::npos;) {
            const size_t           before = unread.rfind('\n', at);
            const size_t           start  = before == std::string_view::npos ? 0 : before + 1;
            const size_t           next   = std::min(unread.find('\n', at), unread.size());
            const std::string_view line   = unread.substr(start, next - start);
            if (is_position_line(line))
                read_position_words(line, [&last, line, axis](size_t word_axis, std::string_view) { last = word_axis == axis ? line : last; });
            at = unread.find(axes[axis], next);
        }
        if (!last.empty()) {
            read_position_words(last, [&job, axis](size_t word_axis, std::string_view word) {
                if (word_axis == axis) {
                    const float value       = float(atof_decimal_point(word));
                    job.last_position[axis] = axis == 4 ? value / 60.f : value;
                }
            });
            seen[axis] = true;
        }
    }

    if (m_num_extruders > 1)
        for (size_t at = 0; (at = text.find(m_toolchange_prefix, at)) != std::string_view::npos; at += m_toolchange_prefix.size())
            if (at == 0 || text[at - 1] == '\n') {
                unsigned int extruder = 0;
                if (std::from_chars(text.data() + at + m_toolchange_prefix.size(), text.data() + text.size(), extruder).ec != std::errc::invalid_argument &&
                    extruder < m_num_extruders)
                    job.last_extruder = int(extruder);
            }
    return job;
}

void CoolingBuffer::chain(Job &job)
{
    job.position = m_next_pos;
    job.extruder = m_next_extruder;
    for (size_t axis = 0; axis < job.position_seen.size(); ++axis)
        if (job.position_seen[axis])
            m_next_pos[axis] = job.last_position[axis];
    if (job.last_extruder >= 0)
        m_next_extruder = (unsigned int) job.last_extruder;
    job.layers += std::exchange(m_pending.layers, 0);
    if (!m_pending.gcode.empty()) {
        job.gcode    = m_pending.gcode.append(job.gcode);
        job.position = m_pending.position;
        job.extruder = m_pending.extruder;
        m_pending    = Job();
    }
    job.flush |= job.last_layer && !job.gcode.empty();
    if (!job.flush) {
        const bool last_layer = job.last_layer, drain = job.drain;
        m_pending       = std::exchange(job, Job());
        m_pending.drain = false;
        job.last_layer  = last_layer;
        job.drain       = drain;
    }
}

static float take_cooling_share(std::string &gcode)
{
    float share = 0.f;
    for (size_t begin = gcode.find(CoolingBuffer::CoolingShareTag); begin != std::string::npos; begin = gcode.find(CoolingBuffer::CoolingShareTag, begin)) {
        share = std::max(share, float(atof_decimal_point(gcode.c_str() + begin + std::strlen(CoolingBuffer::CoolingShareTag))));
        gcode.erase(begin, gcode.find('\n', begin) + 1 - begin);
    }
    return share;
}

struct LayerSpan
{
    float height = 0.2f;
    float level  = 0.2f;
};

static LayerSpan layer_span(const std::string &gcode)
{
    const std::string change = ";" + GCodeProcessor::reserved_tag(GCodeProcessor::ETags::Layer_Change);
    const std::string height = ";" + GCodeProcessor::reserved_tag(GCodeProcessor::ETags::Height);
    std::vector<std::pair<double, double>> spans;
    for (size_t at = gcode.find(change); at != std::string::npos; at = gcode.find(change, at + 1))
        if (const size_t tag = gcode.find(height, at); tag != std::string::npos) {
            const std::string_view label = std::string_view(gcode).substr(at, gcode.find('\n', tag) - at);
            size_t                 z     = label.find("Z_HEIGHT:");
            z = z != std::string_view::npos ? z + 9 : label.find(";Z:") != std::string_view::npos ? label.find(";Z:") + 3 : std::string_view::npos;
            const double tall = atof_decimal_point(label.substr(tag - at + height.size()));
            const double top  = z != std::string_view::npos ? atof_decimal_point(label.substr(label.find_first_not_of(' ', z))) : tall * double(spans.size() + 1);
            if (tall > 0.)
                spans.emplace_back(top - tall, top);
        }
    if (spans.empty())
        return {};
    std::sort(spans.begin(), spans.end());
    double total = 0., reached = spans.front().first;
    size_t levels = 0;
    for (const auto &[from, to] : spans)
        if (to > reached + EPSILON) {
            total += to - std::max(from, reached);
            reached = to;
        }
    std::vector<double> tops;
    for (const auto &[from, to] : spans)
        tops.emplace_back(std::round(1000. * to));
    std::sort(tops.begin(), tops.end());
    levels = std::unique(tops.begin(), tops.end()) - tops.begin();
    return { float(std::round(1000. * total) / 1000.), float(std::round(1000. * total / double(levels)) / 1000.) };
}

static bool slowed_for_cooling_only(const std::vector<PerExtruderAdjustments> &per_extruder_adjustments)
{
    bool slowed = false;
    for (const PerExtruderAdjustments &adj : per_extruder_adjustments)
        for (const CoolingLine &line : adj.lines) {
            if (line.type & (CoolingLine::TYPE_SET_TOOL | CoolingLine::TYPE_KEEP_VERBATIM | CoolingLine::TYPE_NP_PASS_BEGIN | CoolingLine::TYPE_BELT_BAND_START))
                return false;
            slowed |= line.slowdown;
        }
    return slowed;
}

static float fan_time(const CoolingBuffer::Job &job, float layer_time)
{
    return std::max(layer_time, std::min(1.001f * job.full_wait, layer_time / job.share)) / job.pace;
}

void CoolingBuffer::read_lines(Job &job) const
{
    if (m_config.cool_by_thickness.value)
        if (const float share = take_cooling_share(job.gcode); share > 0.f)
            job.share = share;
    std::unique_ptr<Scratch> scratch = this->take_scratch();
    job.end_position       = job.position;
    job.reads_old_center   = false;
    job.lines              = std::make_shared<Lines>();
    job.lines_below.reset();
    job.lines->by_extruder = this->parse_layer_gcode(job, *scratch);
    std::vector<PerExtruderAdjustments> &adjustments = job.lines->by_extruder;
    const LayerSpan span = m_config.layer_time_by_height.value && job.layer_id > 0 ? layer_span(job.gcode) : LayerSpan();
    job.pace             = span.height / 0.2f;
    job.full_wait        = 0.f;
    for (PerExtruderAdjustments &adj : adjustments) {
        job.full_wait = std::max(job.full_wait, adj.slow_down_layer_time);
        adj.slow_down_layer_time *= job.share;
        adj.slow_down_layer_time *= job.pace;
        if (span.level > 0.2f)
            adj.allow_slower(0.2f / span.level);
    }
    if (m_config.gentle_slow_layers.value && job.layer_id > 0 && !job.inverse_time)
        job.lines->unslowed = adjustments;
    job.layer_time = this->calculate_layer_slowdown(adjustments);
    job.layer_time += this->apply_nonplanar_pass_time(adjustments);
    job.cooled_time = job.layer_time;
    if (!slowed_for_cooling_only(adjustments))
        job.lines->unslowed.clear();
    this->give_scratch(std::move(scratch));
}

void CoolingBuffer::read(Job &job) const
{
    if (job.flush && m_config.nonplanar_kinematics.value == RotaryLayout::None)
        this->read_lines(job);
}

void CoolingBuffer::link(Job &job)
{
    if (m_wall_speed_ratio > 1.f && job.lines)
        job.lines_below = std::exchange(m_linked, job.lines);
}

void CoolingBuffer::touch(Job &job) const
{
    if (job.lines_below && job.lines_below->by_extruder.size() == job.lines->by_extruder.size())
        for (size_t i = 0; i < job.lines->by_extruder.size(); ++i)
            LayerWalls::stack(job.lines_below->by_extruder[i].walls, job.lines->by_extruder[i].walls);
    else
        job.lines_below.reset();
}

void CoolingBuffer::connect_walls()
{
    Job                                 &layer       = m_waiting.back();
    const bool                           stacked     = m_waiting.size() > 1 && layer.lines_below && layer.lines_below == m_waiting[m_waiting.size() - 2].lines;
    std::vector<PerExtruderAdjustments> &adjustments = layer.lines->by_extruder;
    for (size_t i = 0; i < adjustments.size(); ++i) {
        LayerWalls &walls        = adjustments[i].walls;
        float       cooled_speed = 0.f;
        for (const CoolingLine &line : adjustments[i].lines)
            if (line.wall >= 0 && line.slowdown)
                cooled_speed = std::max(cooled_speed, line.feedrate);
        if (cooled_speed > 0.f)
            std::fill(walls.limits.begin(), walls.limits.end(), cooled_speed);
        if (m_waiting.size() < 2)
            continue;
        LayerWalls &previous = m_waiting[m_waiting.size() - 2].lines->by_extruder[i].walls;
        if (!stacked)
            LayerWalls::stack(previous, walls);
        previous.release_points();
        walls.follow(walls.below, previous, m_wall_speed_ratio);
        for (size_t k = m_waiting.size() - 1; k > 0; --k) {
            LayerWalls &lower = m_waiting[k - 1].lines->by_extruder[i].walls;
            if (!lower.follow(lower.above, m_waiting[k].lines->by_extruder[i].walls, m_wall_speed_ratio))
                break;
        }
    }
    layer.lines_below.reset();
    if (m_waiting.size() > 1) {
        layer.continues_below                           = mostly_continue(adjustments, &LayerWalls::below);
        m_waiting[m_waiting.size() - 2].continues_above = mostly_continue(m_waiting[m_waiting.size() - 2].lines->by_extruder, &LayerWalls::above);
    }
}

CoolingBuffer::Job CoolingBuffer::release_layer()
{
    Job layer = std::move(m_waiting.front());
    m_waiting.pop_front();

    if (m_wall_speed_ratio > 1.f)
        for (PerExtruderAdjustments &adjustment : layer.lines->by_extruder)
            layer.layer_time += limit_wall_speed(adjustment);
    if (m_layer_time_ratio > 1.f && layer.layer_id > 0) {
        float time  = std::max(layer.layer_time, m_min_layer_time / m_layer_time_ratio);
        float ratio = m_layer_time_ratio;
        for (const Job &next : m_waiting) {
            time = std::max(time, next.layer_time / ratio);
            ratio *= m_layer_time_ratio;
        }
        m_min_layer_time = time;
        if (time > layer.layer_time) {
            layer.stretched_time = stretch_inner_lines(layer.lines->by_extruder, time - layer.layer_time);
            layer.layer_time += layer.stretched_time;
        }
    }
    layer.fan_layer_time = fan_time(layer, layer.layer_time);
    if (m_wall_speed_ratio > 1.f) {
        float &shared_time = layer.fan_layer_time;
        if (layer.continues_below)
            shared_time = std::min(shared_time, m_fan_layer_time * m_wall_speed_ratio);
        float ratio     = m_wall_speed_ratio;
        bool  continues = layer.continues_above;
        for (auto next = m_waiting.begin(); next != m_waiting.end() && continues; ++next) {
            shared_time = std::min(shared_time, fan_time(*next, next->layer_time) * ratio);
            ratio    *= m_wall_speed_ratio;
            continues = next->continues_above;
        }
        m_fan_layer_time = shared_time;
    }
    return layer;
}

std::vector<CoolingBuffer::Job> CoolingBuffer::smooth(Job job, bool drains)
{
    const bool   last_layer = job.last_layer;
    const size_t kept       = job.drain && !m_waiting.empty() ? m_waiting.size() - 1 : last_layer && !drains ? 0 : m_lookahead;
    if (job.flush) {
        const bool relative_e  = m_config.use_relative_e_distances.value;
        bool       as_expected = job.lines != nullptr && job.extruder == m_current_extruder;
        for (size_t axis = 0; as_expected && axis < job.position.size(); ++axis)
            as_expected = job.position[axis] == m_current_pos[axis] || (axis == 3 && relative_e) || (axis > 4 && !job.reads_old_center);
        if (!as_expected) {
            job.position     = m_current_pos;
            job.extruder     = m_current_extruder;
            job.inverse_time = m_inverse_time;
            this->read_lines(job);
        }
        for (size_t axis = 0; axis < m_current_pos.size(); ++axis)
            if (axis < 5 || job.center_seen[axis - 5])
                m_current_pos[axis] = job.end_position[axis];
        m_current_extruder = job.extruder_after;
        m_inverse_time     = job.inverse_time;
        m_waiting.emplace_back(std::move(job));
        if (m_wall_speed_ratio > 1.f)
            this->connect_walls();
    }
    std::vector<Job> released;
    while (m_waiting.size() > kept)
        released.emplace_back(this->release_layer());
    return released;
}

void CoolingBuffer::write_layer(Job &job, const Fans *fans) const
{
    std::unique_ptr<Scratch> scratch = this->take_scratch();
    job.out     = this->apply_layer_cooldown(job, fans, job.lines->by_extruder, *scratch);
    job.capped  = job.out.find(ZaaMaxFeedTag) != std::string::npos;
    job.feeds   = last_feeds(job.out);
    job.written = true;
    this->give_scratch(std::move(scratch));
}

void CoolingBuffer::write(std::vector<Job> &jobs) const
{
    if (m_config.nonplanar_kinematics.value == RotaryLayout::None)
        tbb::parallel_for(size_t(0), jobs.size(), [this, &jobs](size_t i) { this->write_layer(jobs[i], nullptr); });
}

void CoolingBuffer::soften_layer(Job &job, const Fans &fans)
{
    if (job.lines->unslowed.empty()) {
        m_gentle_moves.follow(job.out);
        return;
    }
    const bool               in_band = m_belt_band_active;
    std::unique_ptr<Scratch> scratch = this->take_scratch();
    job.out = m_gentle_moves.soften(job.out, [&](double share) {
        std::vector<PerExtruderAdjustments> adjustments = job.lines->unslowed;
        for (PerExtruderAdjustments &adj : adjustments)
            adj.slow_down_layer_time = float(share) * std::min(adj.slow_down_layer_time, job.cooled_time);
        this->calculate_layer_slowdown(adjustments);
        if (m_wall_speed_ratio > 1.f)
            for (size_t i = 0; i < adjustments.size(); ++i) {
                adjustments[i].walls = job.lines->by_extruder[i].walls;
                limit_wall_speed(adjustments[i]);
            }
        if (job.stretched_time > 0.f)
            stretch_inner_lines(adjustments, float(share) * job.stretched_time);
        job.belt_band_active = in_band;
        return this->apply_layer_cooldown(job, &fans, adjustments, *scratch);
    });
    this->give_scratch(std::move(scratch));
    job.capped = job.out.find(ZaaMaxFeedTag) != std::string::npos;
    job.feeds  = last_feeds(job.out);
}

std::string CoolingBuffer::finish(std::vector<Job> jobs)
{
    std::string text;
    for (Job &job : jobs) {
        bool        as_expected = job.written && !m_belt_band_active;
        std::string first_commands;
        if (as_expected) {
            const Fans wanted = job.first_fans;
            if (wanted.speed != m_fans.speed || wanted.speed != m_fans.current)
                first_commands += GCodeWriter::set_fan(m_config.gcode_flavor, wanted.speed, part_cooling_fan_min_pwm(m_config));
            if (wanted.additional != m_fans.additional && m_config.auxiliary_fan.value)
                first_commands += GCodeWriter::set_additional_fan(wanted.additional);
            as_expected = job.whole_fan_speed && (first_commands.empty() || !job.bare_start);
        }
        if (as_expected) {
            if (!first_commands.empty())
                job.out.insert(0, first_commands);
        } else {
            job.belt_band_active = m_belt_band_active;
            this->write_layer(job, &m_fans);
        }
        if (m_config.gentle_slow_layers.value)
            this->soften_layer(job, m_fans);
        m_belt_band_active = job.belt_band_active;
        m_fans             = job.fans;
        std::string out    = this->apply_zaa_feed_limits(std::move(job.out), job.capped, job.feeds);
        if (text.empty())
            text = std::move(out);
        else
            text += out;
        std::unique_ptr<Scratch> scratch = this->take_scratch();
        if (scratch->gcode.capacity() < job.gcode.capacity())
            scratch->gcode = std::move(job.gcode);
        scratch->by_extruder.resize(job.lines->by_extruder.size());
        for (size_t i = 0; i < job.lines->by_extruder.size(); ++i)
            scratch->by_extruder[i] = std::move(job.lines->by_extruder[i].lines);
        this->give_scratch(std::move(scratch));
        job = {};
    }
    return text;
}

std::string CoolingBuffer::apply_zaa_feed_limits(std::string &&gcode, bool capped, const Feeds &feeds)
{
    const auto is_move = [](std::string_view line) { return line.size() > 2 && line[0] == 'G' && line[1] >= '0' && line[1] <= '3' && line[2] == ' '; };
    if ((m_nominal_feed <= 0. || m_nominal_feed == m_emitted_feed) && !capped) {
        if (feeds.found)
            m_nominal_feed = feeds.nominal;
        if (feeds.emitted > 0.)
            m_emitted_feed = feeds.emitted;
        return std::move(gcode);
    }

    std::string out;
    out.reserve(gcode.size());
    double cap = 0.;
    for (size_t start = 0; start < gcode.size();) {
        const size_t end = gcode.find('\n', start);
        std::string line = gcode.substr(start, end == std::string::npos ? end : end - start);
        start = end == std::string::npos ? gcode.size() : end + 1;
        if (boost::starts_with(line, ZaaMaxFeedTag)) {
            cap = atof_decimal_point(line.c_str() + std::strlen(ZaaMaxFeedTag));
            continue;
        }
        if (is_move(line)) {
            const size_t comment = line.find(';');
            const size_t f = line.find(" F");
            const bool has_f = f != std::string::npos && (comment == std::string::npos || f < comment);
            if (has_f)
                m_nominal_feed = atof_decimal_point(line.c_str() + f + 2);
            const double feed = cap > 0. ? std::min(m_nominal_feed, cap) : m_nominal_feed;
            if (feed > 0. && (has_f || feed != m_emitted_feed)) {
                if (has_f && feed != m_nominal_feed) {
                    const size_t word_end = line.find_first_of(" \t;", f + 2);
                    line.replace(f + 2, word_end == std::string::npos ? word_end : word_end - f - 2,
                                 std::to_string(static_cast<int>(std::floor(feed))));
                } else if (!has_f) {
                    const size_t insert = comment == std::string::npos ? line.size() : comment;
                    line.insert(insert, " F" + std::to_string(static_cast<int>(std::floor(feed))) + (comment == std::string::npos ? "" : " "));
                }
                m_emitted_feed = feed;
            }
            cap = 0.;
        }
        out += line;
        if (end != std::string::npos)
            out += '\n';
    }
    return out;
}

std::vector<PerExtruderAdjustments> CoolingBuffer::parse_layer_gcode(Job &job, Scratch &scratch) const
{
    const std::string    &gcode        = job.gcode;
    std::array<float, 7> &current_pos  = job.end_position;
    bool                 &inverse_time = job.inverse_time;
    std::vector<PerExtruderAdjustments> per_extruder_adjustments(m_extruder_ids.size());
    scratch.by_extruder.resize(m_extruder_ids.size());
    std::vector<size_t>                 map_extruder_to_per_extruder_adjustment(m_num_extruders, 0);
    for (size_t i = 0; i < m_extruder_ids.size(); ++ i) {
        PerExtruderAdjustments &adj         = per_extruder_adjustments[i];
        unsigned int            extruder_id = m_extruder_ids[i];
        adj.lines = std::move(scratch.by_extruder[i]);
        adj.lines.clear();
        adj.extruder_id               = extruder_id;
        adj.cooling_slow_down_enabled = m_config.slow_down_for_layer_cooling.get_at(extruder_id);
        adj.slow_down_layer_time = float(m_config.slow_down_layer_time.get_at(extruder_id));
        adj.slow_down_min_speed           = float(m_config.slow_down_min_speed.get_at(extruder_id));
        adj.dont_slow_down_outer_wall   = m_config.dont_slow_down_outer_wall.get_at(extruder_id);
        map_extruder_to_per_extruder_adjustment[extruder_id] = i;
    }

    unsigned int      current_extruder  = job.extruder;
    PerExtruderAdjustments *adjustment  = &per_extruder_adjustments[map_extruder_to_per_extruder_adjustment[current_extruder]];
    const char       *line_start = gcode.c_str();
    const char *const gcode_end  = line_start + std::strlen(line_start);
    const char       *line_end   = line_start;
    size_t            active_speed_modifier = size_t(-1);

    bool layer_had_extrusion = false;
    const bool rotary_printer  = m_config.nonplanar_kinematics.value != RotaryLayout::None;
    bool       nonplanar_block = false;

    const bool  relative_e = m_config.use_relative_e_distances.value;
    CoolingLine speed_line(0, 0, 0);
    for (; line_start != gcode_end; line_start = line_end)
    {
        if (line_start[0] == ';' && std::strncmp(line_start, SameSpeedLine.data(), SameSpeedLine.size()) == 0 && speed_line.type != 0) {
            line_end         = line_start + SameSpeedLine.size();
            CoolingLine line = speed_line;
            line.line_start  = line_start - gcode.c_str();
            line.line_end    = line_end - gcode.c_str();
            line.back        = uint32_t(line.line_start - speed_line.line_start);
            current_pos[4]   = speed_line.feedrate;
            if (line.wall >= 0)
                line.wall = adjustment->walls.add_wall();
            if (line.type & CoolingLine::TYPE_ADJUSTABLE)
                active_speed_modifier = adjustment->lines.size();
            adjustment->lines.emplace_back(line);
            continue;
        }
        if (!rotary_printer && line_start[0] == 'G' && line_start[1] == '1' && line_start[2] == ' ') {
            std::array<float, 5> to{ current_pos[0], current_pos[1], current_pos[2], relative_e ? 0.f : current_pos[3], current_pos[4] };
            const float          from_e = to[3];
            const char          *c      = line_start + 3;
            for (bool more = true; more;) {
                const size_t axis = *c >= 'X' && *c <= 'Z' ? size_t(*c - 'X') : *c == 'E' ? 3 : size_t(-1);
                double       value;
                const char  *next = axis == size_t(-1) ? nullptr : read_plain_decimal(c + 1, value);
                if (next == nullptr || (*next != ' ' && *next != '\n')) {
                    c = nullptr;
                    break;
                }
                to[axis] = float(value);
                more     = *next == ' ';
                c        = next + 1;
            }
            if (c != nullptr) {
                CoolingLine line(CoolingLine::TYPE_G1, line_start - gcode.c_str(), c - gcode.c_str());
                line_end            = c;
                const float dx      = to[0] - current_pos[0], dy = to[1] - current_pos[1], dz = to[2] - current_pos[2], de = to[3] - from_e;
                const float dxy2    = dx * dx + dy * dy;
                const float dxyz2   = dxy2 + dz * dz;
                if (dxyz2 > 0.f)
                    line.length = sqrt(dxyz2);
                else if (std::abs(de) > 0.f)
                    line.length = std::abs(de);
                line.feedrate = to[4];
                if (line.length > 0)
                    line.time = line.length / line.feedrate;
                line.time_max = line.time;
                if (active_speed_modifier < adjustment->lines.size() && adjustment->lines[active_speed_modifier].wall >= 0 && line.length > 0.f)
                    adjustment->walls.add_line(Vec2f(current_pos[0], current_pos[1]), Vec2f(to[0], to[1]), line.length);
                std::copy_n(to.begin(), 4, current_pos.begin());
                if (active_speed_modifier != size_t(-1))
                    line.time_max = (adjustment->slow_down_min_speed == 0.f) ? FLT_MAX : std::max(line.time, line.length / adjustment->slow_down_min_speed);
                if (active_speed_modifier < adjustment->lines.size()) {
                    CoolingLine &sm = adjustment->lines[active_speed_modifier];
                    sm.length += line.length;
                    sm.time += line.time;
                    if (sm.time_max != FLT_MAX) {
                        if (line.time_max == FLT_MAX)
                            sm.time_max = FLT_MAX;
                        else
                            sm.time_max += line.time_max;
                    }
                } else {
                    if (!layer_had_extrusion)
                        line.time = line.time_max = 0;
                    adjustment->lines.emplace_back(std::move(line));
                }
                continue;
            }
        }
        const char *const line_break = static_cast<const char *>(std::memchr(line_start, '\n', gcode_end - line_start));
        const char *const text_end   = line_break != nullptr ? line_break : gcode_end;
        line_end = line_break != nullptr ? line_break + 1 : gcode_end;
        const std::string_view sline(line_start, text_end - line_start);
        const auto starts_with = [&sline](std::string_view prefix) { return sline.compare(0, prefix.size(), prefix) == 0; };
        CoolingLine line(0, line_start - gcode.c_str(), line_end - gcode.c_str());
        if (starts_with("G1 "))
            line.type = CoolingLine::TYPE_G1;
        else if (starts_with("G0 "))
            line.type = CoolingLine::TYPE_G0;
        else if (starts_with("G92 "))
            line.type = CoolingLine::TYPE_G92;
        else if (starts_with("G2 "))
            line.type = CoolingLine::TYPE_G2;
        else if (starts_with("G3 "))
            line.type = CoolingLine::TYPE_G3;
        else if (starts_with("G93"))
            inverse_time = true;
        else if (starts_with("G94"))
            inverse_time = false;
        else if (boost::starts_with(sline, ";_NONPLANAR_BEGIN"))
            nonplanar_block = true;
        else if (boost::starts_with(sline, ";_NONPLANAR_END"))
            nonplanar_block = false;
        if (line.type) {
            if (m_config.use_relative_e_distances.value)
                current_pos[3] = 0.f;
            std::array<float, 7> new_pos;
            assert(current_pos.size() == new_pos.size());
            std::copy_n(current_pos.begin(), new_pos.size(), new_pos.begin());
            const char *c = sline.data() + 3;
            bool  rotary = false;
            float inline_f = 0.f;
            std::array<bool, 2> has_center{};
            for (;;) {
                for (; c != text_end && (*c == ' ' || *c == '\t'); ++ c);
                if (c == text_end || *c == ';')
                    break;

                size_t axis = (*c >= 'X' && *c <= 'Z') ? (*c - 'X') :
                              (*c == 'E') ? 3 : (*c == 'F') ? 4 :
                              (*c == 'I') ? 5 : (*c == 'J') ? 6 : size_t(-1);
                if (*c >= 'A' && *c <= 'C')
                    rotary = true;
                if (axis != size_t(-1)) {
                    ++ c;
                    new_pos[axis] = float(atof_decimal_point(std::string_view(c, text_end - c)));
                    if (axis == 4) {
                        inline_f = new_pos[4];
                        new_pos[4] /= 60.f;
                        if ((line.type & CoolingLine::TYPE_G92) == 0)
                            line.type |= CoolingLine::TYPE_HAS_F;
                    } else if (axis == 5 || axis == 6) {
                        new_pos[axis] += current_pos[axis - 5];
                        has_center[axis - 5] = true;
                    }
                }
                for (; c != text_end && *c != ' ' && *c != '\t'; ++ c);
            }
            if ((line.type & CoolingLine::TYPE_G92) == 0 && rotary_printer && (inverse_time || rotary || nonplanar_block)) {
                line.type = CoolingLine::TYPE_G1 | CoolingLine::TYPE_KEEP_VERBATIM;
                const float feed = inline_f > 0.f ? inline_f : 60.f * current_pos[4];
                if (inverse_time)
                    line.time = inline_f > 0.f ? 60.f / inline_f : 0.f;
                else if (feed > 0.f)
                    line.time = 60.f * Vec3f(new_pos[0] - current_pos[0], new_pos[1] - current_pos[1], new_pos[2] - current_pos[2]).norm() / feed;
                line.time_max = line.time;
                new_pos[4]    = current_pos[4];
                std::copy(new_pos.begin(), new_pos.end(), current_pos.begin());
                if (!layer_had_extrusion)
                    line.time = line.time_max = 0;
                adjustment->lines.emplace_back(std::move(line));
                continue;
            }
            for (size_t i = 0; i < has_center.size(); ++i) {
                job.reads_old_center |= (line.type & (CoolingLine::TYPE_G2 | CoolingLine::TYPE_G3)) != 0 && !has_center[i] && !job.center_seen[i];
                job.center_seen[i] |= has_center[i];
            }
            const size_t           comment_start = sline.find(';');
            const std::string_view comment       = comment_start == std::string_view::npos ? std::string_view() : sline.substr(comment_start);
            const auto             tagged        = [&comment](std::string_view tag) { return comment.size() >= tag.size() && comment.find(tag) != std::string_view::npos; };
            bool external_perimeter = tagged(";_EXTERNAL_PERIMETER");
            bool wipe               = tagged(";_WIPE");
            const bool set_speed    = tagged(";_EXTRUDE_SET_SPEED");
            if (external_perimeter)
                line.type |= CoolingLine::TYPE_EXTERNAL_PERIMETER;
            if (wipe)
                line.type |= CoolingLine::TYPE_WIPE;

            if (set_speed)
                layer_had_extrusion = true;
            
            bool adjust_external = true;
            if(adjustment->dont_slow_down_outer_wall && external_perimeter) adjust_external = false;
            
            if ((line.type & CoolingLine::TYPE_HAS_F) && ! set_speed)
                active_speed_modifier = size_t(-1);
            if (set_speed && ! wipe && adjust_external) {
                line.type |= CoolingLine::TYPE_ADJUSTABLE;
                active_speed_modifier = adjustment->lines.size();
                if (external_perimeter && m_wall_speed_ratio > 1.f)
                    line.wall = adjustment->walls.add_wall();
            }
            if ((line.type & CoolingLine::TYPE_G92) == 0) {
                float dif[4];
                for (size_t i = 0; i < 4; ++ i)
                    dif[i] = new_pos[i] - current_pos[i];
                float dxy2 = 0;
                if (line.type & CoolingLine::TYPE_G2 || line.type & CoolingLine::TYPE_G3) {
                    Vec3f start(current_pos[0], current_pos[1], 0);
                    Vec3f end(new_pos[0], new_pos[1], 0);
                    Vec3f center(new_pos[5], new_pos[6], 0);
                    bool is_ccw = line.type & CoolingLine::TYPE_G3;
                    float dxy = ArcSegment::calc_arc_length(start, end, center, is_ccw);
                    dxy2 = dxy * dxy;
                } else {
                    dxy2 = dif[0] * dif[0] + dif[1] * dif[1];
                }
                float dxyz2 = dxy2 + dif[2] * dif[2];
                if (dxyz2 > 0.f) {
                    line.length = sqrt(dxyz2);
                } else if (std::abs(dif[3]) > 0.f) {
                    line.length = std::abs(dif[3]);
                }
                line.feedrate = new_pos[4];
                assert((line.type & CoolingLine::TYPE_ADJUSTABLE) == 0 || line.feedrate > 0.f);
                if (line.length > 0)
                    line.time = line.length / line.feedrate;
                line.time_max = line.time;
                if ((line.type & CoolingLine::TYPE_ADJUSTABLE) || active_speed_modifier != size_t(-1))
                    line.time_max = (adjustment->slow_down_min_speed == 0.f) ? FLT_MAX : std::max(line.time, line.length / adjustment->slow_down_min_speed);
                if (active_speed_modifier < adjustment->lines.size() && ((line.type & CoolingLine::TYPE_G1) ||
                                                                         (line.type & CoolingLine::TYPE_G2) ||
                                                                         (line.type & CoolingLine::TYPE_G3))) {
                    assert((line.type & CoolingLine::TYPE_HAS_F) == 0);
                    CoolingLine &sm = adjustment->lines[active_speed_modifier];
                    if (sm.wall >= 0 && line.length > 0.f) {
                        const Vec2f from(current_pos[0], current_pos[1]);
                        if (line.type & (CoolingLine::TYPE_G2 | CoolingLine::TYPE_G3))
                            adjustment->walls.add_arc(from, Vec2f(new_pos[5], new_pos[6]), line.length, line.type & CoolingLine::TYPE_G3);
                        else
                            adjustment->walls.add_line(from, Vec2f(new_pos[0], new_pos[1]), line.length);
                    }
                    assert(sm.feedrate > 0.f);
                    sm.length   += line.length;
                    sm.time     += line.time;
                    if (sm.time_max != FLT_MAX) {
                        if (line.time_max == FLT_MAX)
                            sm.time_max = FLT_MAX;
                        else
                            sm.time_max += line.time_max;
                    }
                    line.type = 0;
                }
            }
            if (set_speed && (line.type & CoolingLine::TYPE_HAS_F) != 0) {
                speed_line       = line;
                speed_line.value = float(atoi(std::strstr(line_start + 2, " F") + 2));
            }
            std::copy(new_pos.begin(), new_pos.end(), current_pos.begin());
        } else if (boost::starts_with(sline, ";_EXTRUDE_END")) {
            line.type = CoolingLine::TYPE_EXTRUDE_END;
            active_speed_modifier = size_t(-1);
        } else if (boost::starts_with(sline, m_toolchange_prefix)) {
            unsigned int new_extruder = 0;
            auto ret = std::from_chars(sline.data() + m_toolchange_prefix.size(), sline.data() + sline.size(), new_extruder);
            if (std::errc::invalid_argument != ret.ec) {
                if (new_extruder < map_extruder_to_per_extruder_adjustment.size()) {
                    if (new_extruder != current_extruder) {
                        line.type        = CoolingLine::TYPE_SET_TOOL;
                        current_extruder = new_extruder;
                        adjustment       = &per_extruder_adjustments[map_extruder_to_per_extruder_adjustment[current_extruder]];
                    }
                } else {
                    if (map_extruder_to_per_extruder_adjustment.size() > 1)
                        BOOST_LOG_TRIVIAL(error) << "CoolingBuffer encountered an invalid toolchange, maybe from a custom gcode: " << sline;
                }
            }
        } else if (!starts_with(";_") && !starts_with("G4 ")) {
        } else if (boost::starts_with(sline, ";_OVERHANG_FAN_START")) {
            line.type = CoolingLine::TYPE_OVERHANG_FAN_START;
        } else if (boost::starts_with(sline, ";_OVERHANG_FAN_END")) {
            line.type = CoolingLine::TYPE_OVERHANG_FAN_END;
        } else if (boost::starts_with(sline, ";_INTERNAL_BRIDGE_FAN_START")) {
            line.type = CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START;
        } else if (boost::starts_with(sline, ";_INTERNAL_BRIDGE_FAN_END")) {
            line.type = CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_END;
        } else if (boost::starts_with(sline, ";_SUPP_INTERFACE_FAN_START")) {
            line.type = CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START;
        } else if (boost::starts_with(sline, ";_SUPP_INTERFACE_FAN_END")) {
            line.type = CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_END;
        } else if (boost::starts_with(sline, ";_IRONING_FAN_START")) {
            line.type = CoolingLine::TYPE_IRONING_FAN_START;
        } else if (boost::starts_with(sline, ";_IRONING_FAN_END")) {
            line.type = CoolingLine::TYPE_IRONING_FAN_END;
        } else if (boost::starts_with(sline, ";_BELT_BAND_START")) {
            line.type = CoolingLine::TYPE_BELT_BAND_START;
        } else if (boost::starts_with(sline, ";_BELT_BAND_END")) {
            line.type = CoolingLine::TYPE_BELT_BAND_END;
        } else if (boost::starts_with(sline, "G4 ")) {
            line.type = CoolingLine::TYPE_G4;
            const size_t pos_S = sline.find('S', 3);
            line.time = line.time_max = pos_S == std::string_view::npos ? 0.f : float(atof_decimal_point(sline.substr(pos_S + 1)));
        } else if (boost::starts_with(sline, ";_FORCE_RESUME_FAN_SPEED")) {
            line.type = CoolingLine::TYPE_FORCE_RESUME_FAN;
        } else if (boost::starts_with(sline, Nonplanar::NpFanTag)) {
            line.type  = CoolingLine::TYPE_NP_FAN;
            line.value = float(atof_decimal_point(sline.substr(std::char_traits<char>::length(Nonplanar::NpFanTag))));
        } else if (boost::starts_with(sline, Nonplanar::NpFanEndTag)) {
            line.type = CoolingLine::TYPE_NP_FAN_END;
        } else if (boost::starts_with(sline, Nonplanar::LoopFanTag)) {
            line.type  = CoolingLine::TYPE_LOOP_FAN;
            line.value = float(atof_decimal_point(sline.substr(std::char_traits<char>::length(Nonplanar::LoopFanTag))));
        } else if (boost::starts_with(sline, Nonplanar::LoopFanEndTag)) {
            line.type = CoolingLine::TYPE_LOOP_FAN_END;
        } else if (boost::starts_with(sline, ";_NONPLANAR_BEGIN")) {
            line.type = CoolingLine::TYPE_NP_PASS_BEGIN;
        } else if (boost::starts_with(sline, Nonplanar::NpPassHoldTag)) {
            line.type = CoolingLine::TYPE_NP_PASS_HOLD;
            const size_t z = sline.find(" Z"), f = sline.find(" F");
            if (z != std::string::npos && f != std::string::npos) {
                line.value  = float(atof_decimal_point(sline.substr(z + 2)));
                line.value2 = float(atof_decimal_point(sline.substr(f + 2)));
            } else
                line.type = 0;
        }

        if (!layer_had_extrusion) {
            assert((line.type & CoolingLine::TYPE_ADJUSTABLE) == 0);
            line.time = line.time_max = 0;
        }

        if (line.type != 0)
            adjustment->lines.emplace_back(std::move(line));
    }

    job.extruder_after = current_extruder;
    return per_extruder_adjustments;
}

static inline void extruder_range_slow_down_non_proportional(
    std::vector<PerExtruderAdjustments*>::iterator it_begin,
    std::vector<PerExtruderAdjustments*>::iterator it_end,
    float time_stretch)
{
    std::vector<PerExtruderAdjustments*> by_min_print_speed(it_begin, it_end);
    float feedrate = 0;
    for (PerExtruderAdjustments *adj : by_min_print_speed) {
        adj->idx_line_begin = 0;
        adj->idx_line_end   = 0;
        if (adj->idx_line_begin < adj->n_lines_adjustable && adj->lines[adj->idx_line_begin].feedrate> feedrate)
            feedrate = adj->lines[adj->idx_line_begin].feedrate;
    }
    assert(feedrate > 0.f);
    std::sort(by_min_print_speed.begin(), by_min_print_speed.end(),
        [](const PerExtruderAdjustments *p1, const PerExtruderAdjustments *p2){ return p1->slow_down_min_speed > p2->slow_down_min_speed; });
    for (;;) {
        for (PerExtruderAdjustments *adj : by_min_print_speed) {
            for (adj->idx_line_end = adj->idx_line_begin;
                adj->idx_line_end < adj->n_lines_adjustable && adj->lines[adj->idx_line_end].feedrate > feedrate - EPSILON;
                 ++ adj->idx_line_end) ;
        }
        float feedrate_next = 0.f;
        for (PerExtruderAdjustments *adj : by_min_print_speed)
            if (adj->idx_line_end < adj->n_lines_adjustable && adj->lines[adj->idx_line_end].feedrate > feedrate_next)
                feedrate_next = adj->lines[adj->idx_line_end].feedrate;
        for (auto adj = by_min_print_speed.begin(); adj != by_min_print_speed.end();) {
            if ((*adj)->slow_down_min_speed == 0.f) {
                float time_adjustable = 0.f;
                for (auto it = adj; it != by_min_print_speed.end(); ++ it)
                    time_adjustable += (*it)->adjustable_time(true);
                float rate = (time_adjustable + time_stretch) / time_adjustable;
                for (auto it = adj; it != by_min_print_speed.end(); ++ it)
                    (*it)->slow_down_proportional(rate, true);
                return;
            } else {
                float feedrate_limit = std::max(feedrate_next, (*adj)->slow_down_min_speed);
                bool  done           = false;
                float time_stretch_max = 0.f;
                for (auto it = adj; it != by_min_print_speed.end(); ++ it)
                    time_stretch_max += (*it)->time_stretch_when_slowing_down_to_feedrate(feedrate_limit);
                if (time_stretch_max >= time_stretch) {
                    feedrate_limit = new_feedrate_to_reach_time_stretch(adj, by_min_print_speed.end(), feedrate_limit, time_stretch, 20);
                    done = true;
                } else
                    time_stretch -= time_stretch_max;
                for (auto it = adj; it != by_min_print_speed.end(); ++ it)
                    (*it)->slow_down_to_feedrate(feedrate_limit);
                if (done)
                    return;
            }
            auto next = adj;
            for (++ next; next != by_min_print_speed.end() && (*next)->slow_down_min_speed > (*adj)->slow_down_min_speed - EPSILON; ++ next);
            adj = next;
        }
        if (feedrate_next == 0.f)
            break;
        for (PerExtruderAdjustments *adj : by_min_print_speed) {
            adj->idx_line_begin = adj->idx_line_end;
            feedrate = feedrate_next;
        }
    }
}

float CoolingBuffer::calculate_layer_slowdown(std::vector<PerExtruderAdjustments> &per_extruder_adjustments) const
{
    float elapsed_time = 0.f, longest_limit = 0.f;
    for (const PerExtruderAdjustments &adj : per_extruder_adjustments) {
        elapsed_time += adj.elapsed_time_total();
        longest_limit = std::max(longest_limit, adj.slow_down_layer_time);
    }
    for (const auto *limits : {&m_config.slow_down_layer_time, &m_config.fan_cooling_layer_time})
        for (const auto limit : limits->values)
            longest_limit = std::max(longest_limit, float(limit));
    if (elapsed_time > 1.05f * longest_limit)
        return elapsed_time;

    std::vector<PerExtruderAdjustments*> by_slowdown_time;
    by_slowdown_time.reserve(per_extruder_adjustments.size());
    float elapsed_time_total0 = 0.f;
    for (PerExtruderAdjustments &adj : per_extruder_adjustments) {
        adj.time_total  = adj.elapsed_time_total();
        adj.time_maximum = adj.maximum_time_after_slowdown(true);
        if (adj.cooling_slow_down_enabled && adj.lines.size() > 0) {
            by_slowdown_time.emplace_back(&adj);
            adj.sort_lines_by_decreasing_feedrate();
        } else
            elapsed_time_total0 += adj.elapsed_time_total();
    }

    std::sort(by_slowdown_time.begin(), by_slowdown_time.end(),
        [](const PerExtruderAdjustments *adj1, const PerExtruderAdjustments *adj2)
            { return adj1->slow_down_layer_time < adj2->slow_down_layer_time; });

    for (auto cur_begin = by_slowdown_time.begin(); cur_begin != by_slowdown_time.end(); ++ cur_begin) {
        PerExtruderAdjustments &adj = *(*cur_begin);
        float total = elapsed_time_total0;
        for (auto it = cur_begin; it != by_slowdown_time.end(); ++ it)
            total += (*it)->time_total;
        float slow_down_layer_time = adj.slow_down_layer_time * 1.001f;
        if (total > slow_down_layer_time) {
        } else {
            float max_time = elapsed_time_total0;
            for (auto it = cur_begin; it != by_slowdown_time.end(); ++ it)
                max_time += (*it)->time_maximum;
            if (max_time > slow_down_layer_time) {
                extruder_range_slow_down_non_proportional(cur_begin, by_slowdown_time.end(), slow_down_layer_time - total);
            } else {
                for (auto it = cur_begin; it != by_slowdown_time.end(); ++ it)
                    (*it)->slowdown_to_minimum_feedrate(true);
            }
        }
        elapsed_time_total0 += adj.elapsed_time_total();
    }

    return elapsed_time_total0;
}

float CoolingBuffer::apply_nonplanar_pass_time(std::vector<PerExtruderAdjustments> &per_extruder_adjustments) const
{
    if (!m_config.nonplanar_road_cooling.value)
        return 0.f;
    if (std::none_of(per_extruder_adjustments.begin(), per_extruder_adjustments.end(), [](const PerExtruderAdjustments &adj) {
            return std::any_of(adj.lines.begin(), adj.lines.end(), [](const CoolingLine &line) { return (line.type & CoolingLine::TYPE_NP_PASS_HOLD) != 0; });
        }))
        return 0.f;
    std::vector<std::pair<CoolingLine *, PerExtruderAdjustments *>> lines;
    for (PerExtruderAdjustments &adj : per_extruder_adjustments)
        for (CoolingLine &line : adj.lines)
            lines.emplace_back(&line, &adj);
    std::sort(lines.begin(), lines.end(), [](const auto &l1, const auto &l2) { return l1.first->line_start < l2.first->line_start; });

    float  added = 0.f;
    size_t begin = size_t(-1);
    for (size_t i = 0; i < lines.size(); ++i) {
        CoolingLine &line = *lines[i].first;
        if (line.type & CoolingLine::TYPE_NP_PASS_BEGIN) {
            begin = i;
            continue;
        }
        if (!(line.type & CoolingLine::TYPE_NP_PASS_HOLD) || begin == size_t(-1))
            continue;
        const PerExtruderAdjustments &adj = *lines[i].second;
        const size_t                  from = begin;
        begin                              = size_t(-1);
        if (!adj.cooling_slow_down_enabled || adj.slow_down_layer_time <= 0.f)
            continue;
        float elapsed = 0.f, adjustable = 0.f;
        for (size_t j = from; j < i; ++j) {
            elapsed += lines[j].first->time;
            if (lines[j].second == &adj && lines[j].first->adjustable())
                adjustable += lines[j].first->time;
        }
        const float need = adj.slow_down_layer_time - elapsed;
        if (need <= 0.f)
            continue;
        auto stretched = [&](float factor) {
            float t = 0.f;
            for (size_t j = from; j < i; ++j)
                if (lines[j].second == &adj && lines[j].first->adjustable())
                    t += std::min(lines[j].first->time_max, lines[j].first->time * factor) - lines[j].first->time;
            return t;
        };
        float stretch = 0.f;
        if (adjustable > 0.f) {
            float lo = 1.f, hi = 1.f + need / adjustable;
            while (stretched(hi) < need && hi < 1e3f) {
                lo = hi;
                hi *= 2.f;
            }
            for (int iter = 0; iter < 30 && hi - lo > 1e-4f * hi; ++iter) {
                const float mid = 0.5f * (lo + hi);
                (stretched(mid) < need ? lo : hi) = mid;
            }
            for (size_t j = from; j < i; ++j)
                if (CoolingLine &l = *lines[j].first; lines[j].second == &adj && l.adjustable()) {
                    const float t = std::min(l.time_max, l.time * hi);
                    stretch += t - l.time;
                    l.time     = t;
                    l.slowdown = true;
                    if (t > 0.f)
                        l.feedrate = l.length / t;
                }
        }
        added += stretch;
        if (need - stretch > 0.05f) {
            line.time = need - stretch;
            added += line.time;
        }
    }
    return added;
}

static void append_without_tags(std::string &out, std::string_view text, size_t type)
{
    for (size_t at = text.find(";_"); at != std::string_view::npos; at = text.find(";_", at)) {
        const auto tag = [&text, at](std::string_view name) { return text.compare(at, name.size(), name) == 0 ? name.size() : 0; };
        size_t     cut = tag(";_EXTRUDE_SET_SPEED");
        if (cut == 0 && (type & CoolingLine::TYPE_EXTERNAL_PERIMETER) != 0)
            cut = tag(";_EXTERNAL_PERIMETER");
        if (cut == 0 && (type & CoolingLine::TYPE_WIPE) != 0)
            cut = tag(";_WIPE");
        if (cut == 0) {
            ++ at;
            continue;
        }
        out.append(text.substr(0, at));
        text.remove_prefix(at + cut);
        at = 0;
    }
    out.append(text);
}

std::string CoolingBuffer::apply_layer_cooldown(
    Job                                    &job,
    const Fans                             *known_fans,
    std::vector<PerExtruderAdjustments>    &per_extruder_adjustments,
    Scratch                                &scratch) const
{
    const std::string &gcode            = job.gcode;
    const size_t       layer_id         = job.layer_id;
    const float        layer_time       = job.fan_layer_time;
    unsigned int       current_extruder = job.extruder;
    bool              &belt_band_active = job.belt_band_active;
    Fans              &fans             = job.fans;
    bool               fans_known       = known_fans != nullptr;
    if (fans_known)
        fans = *known_fans;
    std::vector<const CoolingLine*> &lines = scratch.sorted;
    lines.clear();
    {
        size_t n_lines = 0;
        for (const PerExtruderAdjustments &adj : per_extruder_adjustments)
            n_lines += adj.lines.size();
        lines.reserve(n_lines);
        for (const PerExtruderAdjustments &adj : per_extruder_adjustments)
            for (const CoolingLine &line : adj.lines)
                lines.emplace_back(&line);
        const auto ascending = [](const CoolingLine *ln1, const CoolingLine *ln2) { return ln1->line_start < ln2->line_start; };
        if (std::adjacent_find(lines.begin(), lines.end(), [&ascending](const CoolingLine *ln1, const CoolingLine *ln2) { return ! ascending(ln1, ln2); }) != lines.end())
            std::sort(lines.begin(), lines.end(), ascending);
    }
    std::string new_gcode = std::move(scratch.gcode);
    new_gcode.clear();
    new_gcode.reserve(gcode.size() + gcode.size() / 16);
    const unsigned int part_cooling_fan_min_pwm = Slic3r::part_cooling_fan_min_pwm(m_config);
    bool overhang_fan_control= false;
    int  overhang_fan_speed   = 0;
    bool internal_bridge_fan_control= false;
    int  internal_bridge_fan_speed   = 0;
    bool supp_interface_fan_control= false;
    int  supp_interface_fan_speed = 0;
    bool ironing_fan_control= false;
    int  ironing_fan_speed   = 0;
    int  np_fan_target = 0;
    int  np_hold_fan   = 0;
    auto change_extruder_set_fan = [ this, layer_id, layer_time, &new_gcode, part_cooling_fan_min_pwm, &job, &fans, &fans_known, &current_extruder,
        &np_fan_target, &np_hold_fan,
        &overhang_fan_control, &overhang_fan_speed,
        &internal_bridge_fan_control, &internal_bridge_fan_speed,
        &supp_interface_fan_control, &supp_interface_fan_speed,
        &ironing_fan_control, &ironing_fan_speed
    ](bool immediately_apply) {
#define EXTRUDER_CONFIG(OPT) m_config.OPT.get_at(current_extruder)
        const size_t config_index = m_gcodegen.get_filament_config_index(current_extruder, layer_id);
        float fan_min_speed = m_config.fan_min_speed.get_at(config_index);
        float fan_speed_new = EXTRUDER_CONFIG(reduce_fan_stop_start_freq) ? fan_min_speed : 0;
        int additional_fan_speed_new = m_config.additional_cooling_fan_speed.get_at(config_index);
        int close_fan_the_first_x_layers = EXTRUDER_CONFIG(close_fan_the_first_x_layers);
        int full_fan_speed_layer = EXTRUDER_CONFIG(full_fan_speed_layer);
        int initial_layer_fan_speed = EXTRUDER_CONFIG(initial_layer_fan_speed);
        const bool has_initial_layer_override = initial_layer_fan_speed >= 0 && close_fan_the_first_x_layers <= 0;
        supp_interface_fan_speed = EXTRUDER_CONFIG(support_material_interface_fan_speed);

        if (has_initial_layer_override && layer_id == 0) {
            fan_speed_new             = initial_layer_fan_speed;
            overhang_fan_speed        = initial_layer_fan_speed;
            overhang_fan_control      = false;
            internal_bridge_fan_speed   = initial_layer_fan_speed;
            internal_bridge_fan_control = false;
            supp_interface_fan_speed    = initial_layer_fan_speed;
            supp_interface_fan_control  = false;
            ironing_fan_speed           = initial_layer_fan_speed;
            ironing_fan_control         = false;
        } else if (int(layer_id) >= close_fan_the_first_x_layers) {
            float   fan_max_speed             = m_config.fan_max_speed.get_at(config_index);
            float slow_down_layer_time = float(EXTRUDER_CONFIG(slow_down_layer_time));
            float fan_cooling_layer_time      = float(EXTRUDER_CONFIG(fan_cooling_layer_time));
                if (layer_time < slow_down_layer_time) {
                    fan_speed_new = fan_max_speed;
                } else if (layer_time < fan_cooling_layer_time) {
                    assert(layer_time >= slow_down_layer_time);
                    double t = (layer_time - slow_down_layer_time) / (fan_cooling_layer_time - slow_down_layer_time);
                    fan_speed_new = int(floor(t * fan_min_speed + (1. - t) * fan_max_speed) + 0.5);
                }
            overhang_fan_speed   = EXTRUDER_CONFIG(overhang_fan_speed);
            if (int(layer_id) >= close_fan_the_first_x_layers && int(layer_id) + 1 < full_fan_speed_layer) {
                if (has_initial_layer_override && close_fan_the_first_x_layers == 0 && full_fan_speed_layer > 1) {
                    const float anchor = float(initial_layer_fan_speed);
                    const float denom  = float(full_fan_speed_layer - 1);
                    const float t      = float(int(layer_id)) / denom;
                    fan_speed_new      = std::clamp(int(anchor + t * (float(fan_speed_new) - anchor) + 0.5f), 0, 255);
                    overhang_fan_speed = std::clamp(int(anchor + t * (float(overhang_fan_speed) - anchor) + 0.5f), 0, 255);
                } else {
                    float factor = float(int(layer_id + 1) - close_fan_the_first_x_layers) / float(full_fan_speed_layer - close_fan_the_first_x_layers);
                    fan_speed_new    = std::clamp(int(float(fan_speed_new) * factor + 0.5f), 0, 255);
                    overhang_fan_speed = std::clamp(int(float(overhang_fan_speed) * factor + 0.5f), 0, 255);
                }
            }
            supp_interface_fan_speed = EXTRUDER_CONFIG(support_material_interface_fan_speed);
            supp_interface_fan_control = supp_interface_fan_speed >= 0;

            overhang_fan_control = overhang_fan_speed > fan_speed_new;
            
            internal_bridge_fan_speed   = EXTRUDER_CONFIG(internal_bridge_fan_speed);
            internal_bridge_fan_control = internal_bridge_fan_speed >=0;
            
            if( internal_bridge_fan_speed < 0 ) {
                internal_bridge_fan_speed = overhang_fan_speed;
                internal_bridge_fan_control = overhang_fan_control;
            }

            ironing_fan_speed   = EXTRUDER_CONFIG(ironing_fan_speed);
            ironing_fan_control = ironing_fan_speed >= 0;
#undef EXTRUDER_CONFIG
            
        } else {
            overhang_fan_control = false;
            overhang_fan_speed   = 0;
            fan_speed_new      = 0;
            additional_fan_speed_new = 0;
            supp_interface_fan_control = false; 
            supp_interface_fan_speed   = 0;
            internal_bridge_fan_control = false;
            internal_bridge_fan_speed = 0;
            ironing_fan_control = false;
            ironing_fan_speed = 0;
        }
        const bool fans_on = (has_initial_layer_override && layer_id == 0) || int(layer_id) >= close_fan_the_first_x_layers;
        np_fan_target      = fans_on && m_config.enable_overhang_bridge_fan.get_at(current_extruder) ? overhang_fan_speed : 0;
        np_hold_fan        = fans_on ? int(m_config.fan_max_speed.get_at(config_index)) : 0;
        if (!fans_known) {
            const int speed = int(fan_speed_new);
            fans = job.first_fans = { speed, additional_fan_speed_new, speed };
            job.whole_fan_speed   = float(speed) == fan_speed_new;
            fans_known            = true;
            return;
        }
        if (fan_speed_new != fans.speed || (immediately_apply && fans.current != fan_speed_new)) {
            fans.speed = fan_speed_new;
            fans.current = fan_speed_new;
            if (immediately_apply)
                new_gcode  += GCodeWriter::set_fan(m_config.gcode_flavor, fans.speed, part_cooling_fan_min_pwm);
        }
        if (additional_fan_speed_new != fans.additional) {
            fans.additional = additional_fan_speed_new;
            if (immediately_apply && m_config.auxiliary_fan.value)
                new_gcode += GCodeWriter::set_additional_fan(fans.additional);
        }
    };

    const char         *pos               = gcode.c_str();
    int                 current_feedrate  = 0;
    change_extruder_set_fan(true);

    std::unordered_map<int, bool> fan_speed_change_requests = {{CoolingLine::TYPE_OVERHANG_FAN_START, false},
                                                               {CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START, false},
                                                               {CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START, false},
                                                               {CoolingLine::TYPE_IRONING_FAN_START, false},
                                                               {CoolingLine::TYPE_FORCE_RESUME_FAN, false}};
    bool need_set_fan = belt_band_active;
    float np_level       = -1.f;
    int   np_aux_current = -1;
    int   loop_fan       = -1;
    auto  np_part_fan    = [&](int speed) {
        if (np_level <= 0.f || np_fan_target <= fans.speed)
            return speed;
        return std::max(speed, int(std::lround(fans.speed + np_level * (np_fan_target - fans.speed))));
    };
    auto  np_set_aux     = [&](float level) {
        if (!m_config.auxiliary_fan.value || fans.additional <= 0)
            return;
        const int target = level > 0.f && np_fan_target > fans.additional ?
                               int(std::lround(fans.additional + level * (np_fan_target - fans.additional))) : -1;
        if (target != np_aux_current) {
            new_gcode += GCodeWriter::set_additional_fan(target >= 0 ? target : fans.additional);
            np_aux_current = target;
        }
    };

    for (const CoolingLine *line : lines) {
        const char *line_start  = gcode.c_str() + line->line_start;
        const char *line_end    = gcode.c_str() + line->line_end;
        if (line_start > pos)
            new_gcode.append(pos, line_start - pos);
        if (line->type & CoolingLine::TYPE_SET_TOOL) {
            unsigned int new_extruder = 0;
            auto ret = std::from_chars(line_start + m_toolchange_prefix.size(), line_end, new_extruder);
            if (std::errc::invalid_argument != ret.ec) {
                if (new_extruder != current_extruder) {
                    current_extruder = new_extruder;
                    change_extruder_set_fan(true);
                    if (belt_band_active)
                        need_set_fan = true;
                }
            }
            new_gcode.append(line_start, line_end - line_start);
        } else if (line->type & CoolingLine::TYPE_OVERHANG_FAN_START) {
            if (overhang_fan_control && !fan_speed_change_requests[CoolingLine::TYPE_OVERHANG_FAN_START]) {
                need_set_fan = true;
                fan_speed_change_requests[CoolingLine::TYPE_OVERHANG_FAN_START] = true;
           }
        } else if (line->type & CoolingLine::TYPE_OVERHANG_FAN_END) {
            if (overhang_fan_control && fan_speed_change_requests[CoolingLine::TYPE_OVERHANG_FAN_START]) {
                fan_speed_change_requests[CoolingLine::TYPE_OVERHANG_FAN_START] = false;
            }
            need_set_fan = true;
        } else if (line->type & CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START) {
            if (internal_bridge_fan_control && !fan_speed_change_requests[CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START]) {
                need_set_fan = true;
                fan_speed_change_requests[CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START] = true;
           }
        } else if (line->type & CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_END) {
            if (internal_bridge_fan_control && fan_speed_change_requests[CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START]) {
                fan_speed_change_requests[CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START] = false;
            }
            need_set_fan = true;
        } else if (line->type & CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START) {
            if (supp_interface_fan_control && !fan_speed_change_requests[CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START]) {
                fan_speed_change_requests[CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START] = true;
                need_set_fan = true;
            }
        } else if (line->type & CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_END && fan_speed_change_requests[CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START]) {
            if (supp_interface_fan_control) {
                fan_speed_change_requests[CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START] = false;
            }
            need_set_fan = true;
        } else if (line->type & CoolingLine::TYPE_IRONING_FAN_START) {
            if (ironing_fan_control && !fan_speed_change_requests[CoolingLine::TYPE_IRONING_FAN_START]) {
                fan_speed_change_requests[CoolingLine::TYPE_IRONING_FAN_START] = true;
                need_set_fan = true;
            }
        } else if (line->type & CoolingLine::TYPE_IRONING_FAN_END) {
            if (ironing_fan_control && fan_speed_change_requests[CoolingLine::TYPE_IRONING_FAN_START]) {
                fan_speed_change_requests[CoolingLine::TYPE_IRONING_FAN_START] = false;
            }
            need_set_fan = true;
        } else if (line->type & CoolingLine::TYPE_FORCE_RESUME_FAN) {
            if (fans.speed != -1 && !std::any_of(fan_speed_change_requests.begin(), fan_speed_change_requests.end(), [](const std::pair<int, bool>& p) { return p.second; })){
                fan_speed_change_requests[CoolingLine::TYPE_FORCE_RESUME_FAN] = true;
                need_set_fan = true;
            }
            if (fans.additional != -1 && m_config.auxiliary_fan.value) {
                new_gcode += GCodeWriter::set_additional_fan(fans.additional);
                np_aux_current = -1;
                np_set_aux(np_level);
            }
        }
        else if (line->type & CoolingLine::TYPE_BELT_BAND_START) {
            belt_band_active = true;
            need_set_fan       = true;
        } else if (line->type & CoolingLine::TYPE_BELT_BAND_END) {
            belt_band_active = false;
            need_set_fan       = true;
        }
        else if (line->type & CoolingLine::TYPE_EXTRUDE_END) {
        } else if (line->type & CoolingLine::TYPE_NP_FAN) {
            np_level     = line->value;
            need_set_fan = true;
            np_set_aux(np_level);
        } else if (line->type & CoolingLine::TYPE_NP_FAN_END) {
            np_level     = -1.f;
            need_set_fan = true;
            np_set_aux(0.f);
        } else if (line->type & (CoolingLine::TYPE_LOOP_FAN | CoolingLine::TYPE_LOOP_FAN_END)) {
            loop_fan     = line->type & CoolingLine::TYPE_LOOP_FAN ? int(line->value) : -1;
            need_set_fan = true;
            if (m_config.auxiliary_fan.value && fans.additional > std::max(0, int(line->value)))
                new_gcode += GCodeWriter::set_additional_fan(loop_fan >= 0 ? loop_fan : fans.additional);
        } else if (line->type & CoolingLine::TYPE_NP_PASS_HOLD) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "G1 Z%.3f F%d ; hold for the minimum pass time\n", line->value, int(line->value2));
            new_gcode += buf;
            current_feedrate = 0;
            if (line->time > 0.f) {
                const int hold_fan = std::max(np_hold_fan, fans.current);
                new_gcode += GCodeWriter::set_fan(m_config.gcode_flavor, hold_fan, part_cooling_fan_min_pwm);
                fans.current = hold_fan;
                std::snprintf(buf, sizeof(buf), "G4 P%d\n", int(std::lround(1000. * line->time)));
                new_gcode += buf;
                need_set_fan = true;
            }
        } else if (line->type & CoolingLine::TYPE_KEEP_VERBATIM) {
            append_without_tags(new_gcode, std::string_view(line_start, line_end - line_start), 0);
            current_feedrate = 0;
        } else if (line->type & (CoolingLine::TYPE_ADJUSTABLE | CoolingLine::TYPE_EXTERNAL_PERIMETER | CoolingLine::TYPE_WIPE | CoolingLine::TYPE_HAS_F)) {
            if (line->back != 0) {
                if ((line->slowdown ? int(floor(60. * line->feedrate + 0.5)) : int(line->value)) == current_feedrate) {
                    pos = line_end;
                    continue;
                }
                line_start -= line->back;
                line_end = static_cast<const char *>(std::memchr(line_start, '\n', gcode.c_str() + gcode.size() - line_start)) + 1;
            }
            const char *end = std::find(line_start, line_end, ';');
            const char *fpos            = strstr(line_start + 2, " F") + 2;
            int         new_feedrate    = current_feedrate;
            bool        modify          = false;
            bool        remove          = false;
            assert(fpos != nullptr);
            new_feedrate = line->slowdown ? int(floor(60. * line->feedrate + 0.5)) : atoi(fpos);
            if (new_feedrate == current_feedrate) {
                if ((line->type & (CoolingLine::TYPE_ADJUSTABLE | CoolingLine::TYPE_EXTERNAL_PERIMETER | CoolingLine::TYPE_WIPE)) || line->length == 0.)
                    end = line_end;
                else
                    remove = true;
            } else if (line->slowdown) {
                modify = true;
            } else {
                new_gcode.append(line_start, end - line_start);
                current_feedrate = new_feedrate;
            }
            if (modify || remove) {
                if (modify) {
                    new_gcode.append(line_start, fpos - line_start);
                    current_feedrate = new_feedrate;
                    char buf[64];
                    new_gcode.append(buf, std::to_chars(buf, buf + sizeof(buf), int(current_feedrate)).ptr - buf);
                } else {
                    const char *f = fpos;
                    for (f -= 2; f > line_start && (*f == ' ' || *f == '\t'); -- f);

                    if ((f - line_start == 1) && *line_start == 'G' && (*f == '1' || *f == '0')) {
                    } else {
                        new_gcode.append(line_start, f - line_start + 1);
                    }
                }
                for (; fpos != end && *fpos != ' ' && *fpos != ';' && *fpos != '\n'; ++ fpos);
                if (fpos < end)
                    new_gcode.append(fpos, end - fpos);
                else if (remove && new_gcode == "G1") {
                    job.bare_start = true;
                    new_gcode.resize(new_gcode.size() - 2);
                    end = line_end;
                }
            }
            if (end < line_end) {
                if (line->type & (CoolingLine::TYPE_ADJUSTABLE | CoolingLine::TYPE_EXTERNAL_PERIMETER | CoolingLine::TYPE_WIPE)) {
                    append_without_tags(new_gcode, std::string_view(end, line_end - end), line->type);
                } else {
                    new_gcode.append(end, line_end - end);
                }
            }
        } else {
            new_gcode.append(line_start, line_end - line_start);
        }

        if (need_set_fan) {
            const auto set_fan = [&](int speed) {
                if (!belt_band_active)
                    speed = np_part_fan(speed);
                if (fans.current != speed) {
                    new_gcode += GCodeWriter::set_fan(m_config.gcode_flavor, speed, part_cooling_fan_min_pwm);
                    fans.current = speed;
                }
            };
            if (belt_band_active) {
                set_fan(0);
                fan_speed_change_requests[CoolingLine::TYPE_FORCE_RESUME_FAN] = false;
            } else if (loop_fan >= 0) {
                set_fan(loop_fan);
            } else if (fan_speed_change_requests[CoolingLine::TYPE_OVERHANG_FAN_START]){
                set_fan(overhang_fan_speed);
            } else if (fan_speed_change_requests[CoolingLine::TYPE_INTERNAL_BRIDGE_FAN_START]){
                set_fan(internal_bridge_fan_speed);
            }
            else if (fan_speed_change_requests[CoolingLine::TYPE_SUPPORT_INTERFACE_FAN_START]){
                set_fan(supp_interface_fan_speed);
            }
            else if (fan_speed_change_requests[CoolingLine::TYPE_IRONING_FAN_START]){
                set_fan(ironing_fan_speed);
            }
            else if(fan_speed_change_requests[CoolingLine::TYPE_FORCE_RESUME_FAN] && fans.current != -1){
                new_gcode += GCodeWriter::set_fan(m_config.gcode_flavor, fans.current, part_cooling_fan_min_pwm);
                fan_speed_change_requests[CoolingLine::TYPE_FORCE_RESUME_FAN] = false;
            }
            else {
                set_fan(fans.speed);
            }
            need_set_fan = false;
        }
        pos = gcode.c_str() + line->line_end;
    }
    const char *gcode_end = gcode.c_str() + gcode.size();
    if (pos < gcode_end)
        new_gcode.append(pos, gcode_end - pos);

    return new_gcode;
}

}
