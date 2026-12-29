#include "GentleMoves.hpp"

#include "../LocalesUtils.hpp"
#include "../PrintConfig.hpp"
#include "../libslic3r.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace Slic3r {

static constexpr double LowestAcceleration = 500.;
static constexpr double LeastShare         = 0.7;

static double gentler(double acceleration, double scale)
{
    return std::max(std::min(acceleration, LowestAcceleration), acceleration * scale);
}

static bool word(std::string_view line, std::string_view key, double &value)
{
    const size_t at = line.find(key);
    if (at == std::string_view::npos)
        return false;
    value = atof_decimal_point(line.substr(at + key.size()));
    return true;
}

template<class Fn> static void each_line(const std::string &gcode, Fn fn)
{
    for (size_t start = 0; start < gcode.size();) {
        const size_t end = std::min(gcode.find('\n', start), gcode.size() - 1);
        fn(std::string_view(gcode).substr(start, end + 1 - start));
        start = end + 1;
    }
}

GentleMoves::GentleMoves(const PrintConfig &config)
    : m_klipper(config.gcode_flavor.value == gcfKlipper), m_max_z_acceleration(config.machine_max_acceleration_z.values.empty() ? 500. : config.machine_max_acceleration_z.values.front())
{
    if (!config.machine_max_jerk_x.values.empty())
        m_state.jerk = config.machine_max_jerk_x.values.front();
    if (config.gcode_flavor.value == gcfMarlinFirmware && !config.machine_max_junction_deviation.values.empty())
        m_junction_deviation = config.machine_max_junction_deviation.values.front();
}

std::vector<GentleMoves::Move> GentleMoves::parse(const std::string &gcode, State &state)
{
    std::vector<Move> moves;
    each_line(gcode, [&](std::string_view full) {
        const std::string_view line = full.substr(0, full.find(';'));
        if (line.substr(0, 5) == "M204 ") {
            double value = 0.;
            if (word(line, " S", value))
                state.print = state.travel = value;
            if (word(line, " P", value))
                state.print = value;
            if (word(line, " T", value))
                state.travel = value;
            state.separate |= line.find(" T") != std::string_view::npos;
        } else if (line.substr(0, 5) == "M205 ") {
            word(line, " X", state.jerk);
        } else if (line.substr(0, 18) == "SET_VELOCITY_LIMIT") {
            if (word(line, " ACCEL=", state.print))
                state.travel = state.print;
            word(line, " ACCEL_TO_DECEL=", state.to_decel);
            word(line, " SQUARE_CORNER_VELOCITY=", state.jerk);
        } else if (line.size() > 3 && line[0] == 'G' && line[1] >= '0' && line[1] <= '3' && line[2] == ' ') {
            std::array<double, 3> to = state.pos;
            word(line, " X", to[0]);
            word(line, " Y", to[1]);
            word(line, " Z", to[2]);
            double feed = 60. * state.speed, e = 0., i = 0., j = 0.;
            word(line, " F", feed);
            word(line, " E", e);
            state.speed = feed / 60.;
            const std::array<double, 3> d{ to[0] - state.pos[0], to[1] - state.pos[1], to[2] - state.pos[2] };
            double                      length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            Move move{ length, state.speed, e > 0. || !state.separate ? state.print : state.travel, state.jerk, d, d, false };
            if (line[1] >= '2') {
                word(line, " I", i);
                word(line, " J", j);
                const double side = line[1] == '2' ? 1. : -1., radius = std::hypot(i, j);
                const double ex = i - d[0], ey = j - d[1];
                double       turn = side * (std::atan2(-j, -i) - std::atan2(-ey, -ex));
                if (turn <= 1e-9)
                    turn += 2. * PI;
                move.from   = { -side * j, side * i, 0. };
                move.to     = { -side * ey, side * ex, 0. };
                move.length = length = std::hypot(turn * radius, d[2]);
            }
            if (length > 1e-6) {
                for (std::array<double, 3> *v : { &move.from, &move.to })
                    if (const double n = std::sqrt((*v)[0] * (*v)[0] + (*v)[1] * (*v)[1] + (*v)[2] * (*v)[2]); n > 0.)
                        for (double &c : *v)
                            c /= n;
                moves.emplace_back(move);
            } else if (e != 0. && !moves.empty())
                moves.back().stop = true;
            state.pos = to;
        }
    });
    return moves;
}

double GentleMoves::duration(const std::vector<Move> &moves, double scale) const
{
    const size_t        n = moves.size();
    std::vector<double> entry(n + 1, 0.), acceleration(n);
    for (size_t i = 0; i < n; ++i) {
        const double z  = std::abs(moves[i].from[2]);
        acceleration[i] = gentler(moves[i].acceleration, scale);
        if (z > 0.)
            acceleration[i] = std::min(acceleration[i], m_max_z_acceleration / z);
    }
    for (size_t i = 1; i < n; ++i) {
        const Move &a = moves[i - 1], &b = moves[i];
        if (a.stop && m_klipper)
            continue;
        double speed = std::min(a.speed, b.speed);
        if (const double corner = m_klipper ? (std::sqrt(2.) - 1.) * a.jerk * a.jerk : m_junction_deviation * std::min(acceleration[i - 1], acceleration[i]); corner > 0.) {
            const double cosine = a.stop ? 0. : -(a.to[0] * b.from[0] + a.to[1] * b.from[1] + a.to[2] * b.from[2]);
            const double sine   = std::sqrt(std::max(0., 0.5 * (1. - cosine)));
            const double around = std::min(acceleration[i - 1] * a.length, acceleration[i] * b.length);
            if (sine < 1. - 1e-9)
                speed = std::min({ speed, std::sqrt(corner * sine / (1. - sine)), std::sqrt(0.5 * around * sine / std::sqrt(1. - sine * sine)) });
        } else {
            double change = 0.;
            for (size_t k = 0; k < 2; ++k)
                change = a.stop ? std::max({ change, std::abs(a.to[k]), std::abs(b.from[k]) }) : std::max(change, std::abs(a.to[k] - b.from[k]));
            if (change * speed > a.jerk)
                speed = a.jerk / change;
        }
        entry[i] = speed;
    }
    for (size_t i = n; i-- > 1;)
        entry[i] = std::min(entry[i], std::sqrt(entry[i + 1] * entry[i + 1] + 2. * acceleration[i] * moves[i].length));
    double time = 0.;
    for (size_t i = 0; i < n; ++i) {
        const double a = acceleration[i], v0 = entry[i], length = moves[i].length;
        entry[i + 1]    = std::min(entry[i + 1], std::sqrt(v0 * v0 + 2. * a * length));
        const double v1 = entry[i + 1];
        const double v  = std::max({ v0, v1, std::min(moves[i].speed, std::sqrt(a * length + 0.5 * (v0 * v0 + v1 * v1))) });
        if (v <= 0. || a <= 0.)
            continue;
        time += (2. * v - v0 - v1) / a + std::max(0., length - (v * v - 0.5 * (v0 * v0 + v1 * v1)) / a) / v;
    }
    return time;
}

std::string GentleMoves::acceleration(const State &state, double scale) const
{
    const auto text = [scale](double acceleration) { return std::to_string(int(gentler(acceleration, scale) + 0.5)); };
    if (m_klipper)
        return "SET_VELOCITY_LIMIT ACCEL=" + text(state.print) + (state.to_decel > 0. ? " ACCEL_TO_DECEL=" + text(state.to_decel) : "") + "\n";
    return state.separate ? "M204 P" + text(state.print) + "\nM204 T" + text(state.travel) + "\n" : "M204 S" + text(state.print) + "\n";
}

void GentleMoves::follow(const std::string &gcode)
{
    parse(gcode, m_state);
}

std::string GentleMoves::soften(const std::string &slowed, const std::function<std::string(double)> &with_share_of_time)
{
    const State  before = m_state;
    const double target = duration(parse(slowed, m_state), 1.);
    if (before.print <= 0. || before.travel <= 0.)
        return slowed;
    std::string       faster;
    std::vector<Move> moves;
    const auto        too_long = [&](double share, double scale) {
        State start = before;
        faster      = with_share_of_time(share);
        moves       = parse(faster, start);
        return duration(moves, scale) > target;
    };
    double scale = 0.;
    if (too_long(LeastShare, scale)) {
        for (double step = 0.5; step > 1e-3; step *= 0.5)
            if (duration(moves, scale + step) > target)
                scale += step;
    } else {
        double share = LeastShare;
        for (double step = 0.5 * (1. - LeastShare); step > 1e-3; step *= 0.5)
            if (!too_long(share + step, scale))
                share += step;
        too_long(share + 2e-3, scale);
    }
    if (scale > 0.8)
        return slowed;

    std::string out = acceleration(before, scale);
    out.reserve(faster.size() + 256);
    each_line(faster, [&](std::string_view line) {
        const bool m204 = line.substr(0, 5) == "M204 ";
        if (!m204 && line.substr(0, 18) != "SET_VELOCITY_LIMIT" && line.substr(0, 11) != "; PA_CHANGE") {
            out += line;
            return;
        }
        for (size_t i = 0, end; i < line.size(); i = end) {
            end = std::min(line.find(' ', i), line.size() - 1) + 1;
            const std::string_view word = line.substr(i, end - i), key = word.substr(0, word.find_first_of("0123456789"));
            if (key == "ACCEL=" || key == "ACCEL_TO_DECEL=" || key == "ACCEL:" || (m204 && (key == "S" || key == "P" || key == "T"))) {
                out += key;
                out += std::to_string(int(gentler(atof_decimal_point(word.substr(key.size())), scale) + 0.5));
                out += word.substr(word.find_last_of("0123456789") + 1);
            } else
                out += word;
        }
    });
    return out + acceleration(m_state, 1.);
}

} // namespace Slic3r
