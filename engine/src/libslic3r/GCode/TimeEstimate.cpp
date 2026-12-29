#include "TimeEstimate.hpp"
#include "libslic3r/Utils.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>
#include <type_traits>

#include <tbb/task_arena.h>

namespace Slic3r {

static float estimated_acceleration_distance(float initial_rate, float target_rate, float acceleration)
{
    return (acceleration == 0.0f) ? 0.0f : (sqr(target_rate) - sqr(initial_rate)) / (2.0f * acceleration);
}

static float intersection_distance(float initial_rate, float final_rate, float acceleration, float distance)
{
    return (acceleration == 0.0f) ? 0.0f : (2.0f * acceleration * distance - sqr(initial_rate) + sqr(final_rate)) / (4.0f * acceleration);
}

static float speed_from_distance(float initial_feedrate, float distance, float acceleration)
{
    const float value = std::max(0.0f, sqr(initial_feedrate) + 2.0f * acceleration * distance);
    return std::sqrt(value);
}

template<typename Coord>
static bool longer_than(Coord x, Coord y, double limit)
{
    const double squared = double(x) * double(x) + double(y) * double(y);
    const double limit_squared = limit * limit;
    if (squared > limit_squared * 1.000001)
        return true;
    if (squared < limit_squared * 0.999999)
        return false;
    return std::hypot(x, y) > limit;
}

static bool corner_keeps_feedrate(float chord, double length_squared, float acceleration, float feedrate)
{
    const double angle        = 1.012 * double(chord) + 2e-6;
    const double sine_squared = 0.25 * sqr(angle) + 1e-7;
    return sqr(0.5 * double(acceleration)) * length_squared > 1.0003 * sqr(sqr(double(feedrate))) * sine_squared;
}

static float max_allowable_speed(float acceleration, float target_velocity, float distance)
{
    const float value = std::max(0.0f, sqr(target_velocity) - 2.0f * acceleration * distance);
    return std::sqrt(value);
}

static float acceleration_time_from_distance(float initial_feedrate, float distance, float acceleration)
{
    return (acceleration != 0.0f) ? (speed_from_distance(initial_feedrate, distance, acceleration) - initial_feedrate) / acceleration : 0.0f;
}

float GCodeProcessor::Trapezoid::acceleration_time(float entry_feedrate, float acceleration) const
{
    return acceleration_time_from_distance(entry_feedrate, acceleration_distance(), acceleration);
}

float GCodeProcessor::Trapezoid::deceleration_time(float distance, float acceleration) const
{
    return acceleration_time_from_distance(cruise_feedrate, deceleration_distance(distance), -acceleration);
}

GCodeProcessor::Trapezoid GCodeProcessor::PlannedBlock::trapezoid() const
{
    Trapezoid trapezoid;
    const float cruise = smooth_cruise > 0.0f ? std::max(std::min(feedrate_profile.cruise, smooth_cruise),
                                                         std::max(feedrate_profile.entry, feedrate_profile.exit)) :
                                                feedrate_profile.cruise;
    float accelerate_distance = std::max(0.0f, estimated_acceleration_distance(feedrate_profile.entry, cruise, acceleration));
    const float decelerate_distance = std::max(0.0f, estimated_acceleration_distance(cruise, feedrate_profile.exit, -acceleration));
    float cruise_distance = distance - accelerate_distance - decelerate_distance;

    if (cruise_distance < 0.0f) {
        accelerate_distance = std::clamp(intersection_distance(feedrate_profile.entry, feedrate_profile.exit, acceleration, distance), 0.0f, distance);
        cruise_distance = 0.0f;
        trapezoid.cruise_feedrate = speed_from_distance(feedrate_profile.entry, accelerate_distance, acceleration);
    }
    else
        trapezoid.cruise_feedrate = cruise;

    trapezoid.accelerate_until = accelerate_distance;
    trapezoid.decelerate_after = accelerate_distance + cruise_distance;
    return trapezoid;
}

float GCodeProcessor::PlannedBlock::final_speed(const Trapezoid& trapezoid) const
{
    const bool has_deceleration = trapezoid.deceleration_distance(distance) > EPSILON;
    return (trapezoid.is_cruise_only(distance) || !has_deceleration) ? trapezoid.cruise_feedrate : feedrate_profile.exit;
}

void GCodeProcessor::TimeMachine::SpeedChange::place(GCodeProcessorResult::MoveVertex& move, float actual_feedrate, bool compact) const
{
    move.time = { compact ? fraction : 0.0f, 0.0f };
    move.position = position;
    move.actual_feedrate = actual_feedrate;
    move.delta_extruder = delta_extruder;
    move.width = width;
    move.height = height;
    move.internal_only = true;
    move.timing_only = true;
}

GCodeProcessor::TimeMachine::SpeedChange GCodeProcessor::TimeMachine::speed_change(const GCodeProcessorResult::MoveVertex& from, const GCodeProcessorResult::MoveVertex& to,
                                                                                 float from_temperature, float to_temperature, float t)
{
    const bool interpolate = from.type == to.type;
    SpeedChange change;
    change.position = from.position + t * (to.position - from.position);
    change.delta_extruder = interpolate ? lerp(from.delta_extruder, to.delta_extruder, t) : to.delta_extruder;
    change.width = interpolate ? lerp(from.width, to.width, t) : to.width;
    change.height = interpolate ? lerp(from.height, to.height, t) : to.height;
    change.temperature = interpolate ? lerp(from_temperature, to_temperature, t) : to_temperature;
    change.fraction = t;
    return change;
}

std::array<float, 2> GCodeProcessor::TimeMachine::speed_change_fractions(const PlannedBlock& block, const Trapezoid& trapezoid, const Vec3f& from, const Vec3f& to)
{
    std::array<float, 2> fractions{ 0.0f, 0.0f };
    const auto add = [&](size_t index, float t) {
        const Vec3f position = from + t * (to - from);
        if ((position - from).norm() > EPSILON && (position - to).norm() > EPSILON)
            fractions[index] = t;
    };
    if (EPSILON < trapezoid.accelerate_until && trapezoid.accelerate_until < block.distance - EPSILON)
        add(0, trapezoid.accelerate_until / block.distance);
    if (trapezoid.deceleration_distance(block.distance) > EPSILON && trapezoid.decelerate_after > trapezoid.accelerate_until + EPSILON)
        add(1, trapezoid.decelerate_after / block.distance);
    return fractions;
}

float GCodeProcessor::MotionSettings::axis_jerk_with_jd(size_t mode, Axis axis, float acceleration) const
{
    if (axis != X && axis != Y && axis != Z && axis != E)
        return 0.0f;

    const float jd = limits[mode].junction_deviation;
    if (jd <= 0.0f)
        return 0.0f;

    const float axis_max_acc = limits[mode].base_acceleration[axis];
    float effective_acc = acceleration;
    if (effective_acc <= 0.0f)
        effective_acc = limits[mode].acceleration;
    if (axis_max_acc > 0.0f)
        effective_acc = effective_acc > 0.0f ? std::min(effective_acc, axis_max_acc) : axis_max_acc;
    if (effective_acc <= 0.0f)
        return 0.0f;

    return std::sqrt(jd * effective_acc * 2.5f);
}

float GCodeProcessor::MotionSettings::axis_jerk(size_t mode, Axis axis) const
{
    if (flavor == gcfMarlinFirmware && limits[mode].junction_deviation > 0.0f)
        return axis_jerk_with_jd(mode, axis, limits[mode].acceleration);
    return limits[mode].max_jerk[axis];
}

Vec3f GCodeProcessor::MotionSettings::xyz_jerk(size_t mode) const
{
    return Vec3f(axis_jerk(mode, X), axis_jerk(mode, Y), axis_jerk(mode, Z));
}

inline float GCodeProcessor::MotionSettings::junction_deviation(size_t mode, float acceleration) const
{
    if (flavor == gcfKlipper) {
        const float scv = limits[mode].max_jerk[X];
        if (scv <= 0.0f || acceleration <= 0.0f)
            return 0.0f;
        return sqr(scv) * (std::sqrt(2.0f) - 1.0f) / acceleration;
    }

    if (flavor == gcfMarlinFirmware)
        return limits[mode].junction_deviation;

    return 0.0f;
}

float GCodeProcessor::MotionSettings::junction_acceleration(size_t mode, float acceleration, const Vec4f& junction_unit_vec) const
{
    for (unsigned char a = X; a <= E; ++a) {
        if (junction_unit_vec[a] == 0.0f)
            continue;
        const float axis_max_acceleration = limits[mode].max_acceleration[a];
        if (axis_max_acceleration > 0.0f)
            acceleration = std::min(acceleration, std::abs(axis_max_acceleration / junction_unit_vec[a]));
    }
    return acceleration;
}

static constexpr float KlipperExtruderCornerVelocity = 1.0f;

SLIC3R_ALWAYS_INLINE float GCodeProcessor::MotionSettings::junction_speed(size_t mode, const PlannedBlock& block, const TimeMachine::State& prev,
                                                     const TimeMachine::State& curr, bool has_prev_move, const PlannedBlock* prev_block) const
{
    const float deviation = junction_deviation(mode, block.acceleration);
    if (deviation <= 0.0f)
        return -1.0f;
    if (!has_prev_move)
        return 0.0f;
    float junction_cos_theta = (-prev.jd_unit_vec).dot(curr.jd_unit_vec);
    if (junction_cos_theta > 0.999999f)
        return 0.0f;
    junction_cos_theta = std::max(junction_cos_theta, -0.999999f);

    const float sin_theta_d2 = std::sqrt(0.5f * (1.0f - junction_cos_theta));
    const bool  klipper = flavor == gcfKlipper && prev_block != nullptr;
    const float scv = limits[mode].max_jerk[X];
    const float toolhead_accel = std::max(limits[mode].acceleration, block.acceleration);
    const float cos_theta_d2 = std::sqrt(0.5f * (1.0f + junction_cos_theta));
    const bool  klipper_corner = klipper && scv > 0.0f && toolhead_accel > 0.0f && cos_theta_d2 > 0.0f;

    float acceleration = 0.0f;
    float vmax_junction_sqr = 0.0f;
    if (!klipper_corner) {
        const Vec4f junction_vec = curr.jd_unit_vec - prev.jd_unit_vec;
        const float junction_vec_norm = junction_vec.norm();
        const Vec4f junction_unit_vec = (junction_vec_norm > 0.0f) ? Vec4f(junction_vec / junction_vec_norm)
                                                                   : Vec4f(0.0f, 0.0f, 0.0f, 0.0f);
        acceleration = junction_acceleration(mode, block.acceleration, junction_unit_vec);
        vmax_junction_sqr = (acceleration * deviation * sin_theta_d2) / (1.0f - sin_theta_d2);
    }

    if (klipper) {
        if (klipper_corner) {
            const float jd     = sqr(scv) * (std::sqrt(2.0f) - 1.0f) / toolhead_accel;
            const float r_jd   = sin_theta_d2 / (1.0f - sin_theta_d2);
            const float accel  = std::min(block.acceleration, prev_block->acceleration);
            const float q      = 0.25f * sin_theta_d2 / cos_theta_d2;
            vmax_junction_sqr  = std::min({ r_jd * jd * accel, 2.0f * block.distance * block.acceleration * q,
                                            2.0f * prev_block->distance * prev_block->acceleration * q });
        }
        if (curr.feedrate > 0.0f && prev.feedrate > 0.0f) {
            const float diff_r = std::abs(curr.axis_feedrate[E] / curr.feedrate - prev.axis_feedrate[E] / prev.feedrate);
            if (diff_r > 0.0f)
                vmax_junction_sqr = std::min(vmax_junction_sqr, sqr(KlipperExtruderCornerVelocity / diff_r));
        }
    }

    if (flavor != gcfKlipper && block.distance < 1.0f && junction_cos_theta < -0.7071067812f) {
        const float neg = junction_cos_theta < 0.0f ? -1.0f : 1.0f;
        const float t = neg * junction_cos_theta;
        const float asinx = 0.032843707f + t * (-1.451838349f + t * (29.66153956f + t * (-131.1123477f +
                            t * (262.8130562f + t * (-242.7199627f + t * (84.31466202f))))));
        const float junction_theta = float(0.5 * M_PI) + neg * asinx;
        vmax_junction_sqr = std::min(vmax_junction_sqr, (block.distance * acceleration) / junction_theta);
    }

    vmax_junction_sqr = std::min(vmax_junction_sqr, std::min(sqr(block.feedrate_profile.cruise), sqr(prev.feedrate)));
    return std::sqrt(vmax_junction_sqr);
}

GCodeProcessor::PlannedBlock GCodeProcessor::MotionSettings::plan(size_t mode, const AxisCoords& time_delta, float feedrate, EMoveType type,
                                                                 const TimeMachine::State& prev, TimeMachine::State& curr, const PlannedBlock* prev_block,
                                                                 const Rotary* rotary) const
{
    const Limits& own = limits[mode];
    auto move_length = [](const AxisCoords& time_delta) {
        float sq_xyz_length = sqr(time_delta[X]) + sqr(time_delta[Y]) + sqr(time_delta[Z]);
        return (sq_xyz_length > 0.0f) ? std::sqrt(sq_xyz_length) : std::abs(time_delta[E]);
    };

    auto is_extrusion_only_move = [](const AxisCoords& time_delta) {
        return time_delta[X] == 0.0f && time_delta[Y] == 0.0f && time_delta[Z] == 0.0f && time_delta[E] != 0.0f;
    };

    float distance = move_length(time_delta);
    if (rotary && rotary->delta->xyz.norm() < EPSILON &&
        (rotary->delta->rot[0] != 0. || rotary->delta->rot[1] != 0.))
        distance = float(std::hypot(rotary->delta->rot[0], rotary->delta->rot[1]));
    assert(distance != 0.0f);
    float inv_distance = 1.0f / distance;

    curr.feedrate = (time_delta[E] == 0.0f) ?
        (has_min_travel_rate ? std::max(feedrate, own.min_travel_rate) : feedrate) :
        (has_min_extruding_rate ? std::max(feedrate, own.min_extruding_rate) : feedrate);

    if (rotary)
        curr.feedrate = float(rotary->inverse_time ? distance * rotary->feed / 60. : rotary->feed / 60.);

    curr.enter_direction = { static_cast<float>(time_delta[X]), static_cast<float>(time_delta[Y]), static_cast<float>(time_delta[Z]) };
    float norm = curr.enter_direction.norm();
    if (norm > 0.f)
        curr.enter_direction = curr.enter_direction / norm;
    curr.exit_direction = curr.enter_direction;
    curr.jd_unit_vec = Vec4f(static_cast<float>(time_delta[X]),
                             static_cast<float>(time_delta[Y]),
                             static_cast<float>(time_delta[Z]),
                             static_cast<float>(time_delta[E])).normalized();

    PlannedBlock block;
    block.distance = distance;

    if ((!marlin_junctions || bambu) &&
        (prev.exit_direction(0) != 0.0f || prev.exit_direction(1) != 0.0f) &&
        (curr.enter_direction(0) != 0.0f || curr.enter_direction(1) != 0.0f) &&
        longer_than(time_delta[X], time_delta[Y], 1e-4)) {
        Vec3f v1 = prev.exit_direction;
        v1(2, 0) = 0.0f;
        v1.normalize();
        Vec3f v2 = curr.enter_direction;
        v2(2, 0) = 0.0f;
        v2.normalize();
        float norm_diff = (v2 - v1).norm();
        if (norm_diff < 0.5f && norm_diff > 0.00001f) {
            float acc = own.acceleration;
            if (!corner_keeps_feedrate(norm_diff, sqr(time_delta[X]) + sqr(time_delta[Y]), acc, curr.feedrate)) {
                float dot = v1(0) * v2(0) + v1(1) * v2(1);
                float cross = v1(0) * v2(1) - v1(1) * v2(0);
                float angle = float(std::atan2(double(cross), double(dot)));
                float sin_theta_2 = std::sqrt((1.0f - std::cos(angle)) * 0.5f);
                float r = std::sqrt(sqr(time_delta[X]) + sqr(time_delta[Y])) * 0.5 / sin_theta_2;
                curr.feedrate = std::min(curr.feedrate, std::sqrt(acc * r));
            }
        }
    }

    float min_feedrate_factor = 1.0f;
    for (unsigned char a = X; a <= E; ++a) {
        curr.axis_feedrate[a] = curr.feedrate * time_delta[a] * inv_distance;
        if (a == E)
            curr.axis_feedrate[a] *= own.extrude_factor;

        curr.abs_axis_feedrate[a] = std::abs(curr.axis_feedrate[a]);
        if (curr.abs_axis_feedrate[a] != 0.0f) {
            float axis_max_feedrate = own.max_speed[a];
            if (axis_max_feedrate != 0.0f) min_feedrate_factor = std::min<float>(min_feedrate_factor, axis_max_feedrate / curr.abs_axis_feedrate[a]);
        }
    }
    if (rotary)
        for (int axis = 0; axis < 2; ++axis) {
            const double rate = std::abs(curr.feedrate * rotary->delta->rot[axis] * inv_distance);
            const double limit = rotary->kinematics->rotary_axes()[axis].max_speed_deg_s;
            if (rate > 0. && limit > 0.)
                min_feedrate_factor = std::min(min_feedrate_factor, float(limit / rate));
        }
    curr.feedrate *= min_feedrate_factor;
    block.feedrate_profile.cruise = curr.feedrate;

    if (min_feedrate_factor < 1.0f) {
        for (unsigned char a = X; a <= E; ++a) {
            curr.axis_feedrate[a] *= min_feedrate_factor;
            curr.abs_axis_feedrate[a] *= min_feedrate_factor;
        }
    }

    float acceleration =
        (type == EMoveType::Travel) ? own.travel_acceleration :
        (is_extrusion_only_move(time_delta) ?
            own.retract_acceleration :
            own.acceleration);

    for (unsigned char a = X; a <= E; ++a) {
        float axis_max_acceleration = own.max_acceleration[a];
        if (acceleration * std::abs(time_delta[a]) * inv_distance > axis_max_acceleration)
            acceleration = axis_max_acceleration / (std::abs(time_delta[a]) * inv_distance);
    }

    if (rotary)
        for (int axis = 0; axis < 2; ++axis) {
            const float component = float(std::abs(rotary->delta->rot[axis]) * inv_distance);
            if (component > 0.f && rotary->acceleration[axis] > 0.f)
                acceleration = std::min(acceleration, rotary->acceleration[axis] / component);
            curr.rotary_feedrate[axis] = float(curr.feedrate * rotary->delta->rot[axis] * inv_distance);
        }
    block.acceleration = acceleration;
    if (flavor == gcfKlipper)
        block.smooth_acceleration = std::min(acceleration, own.acceleration *
                                                               (1.0f - klipper_min_cruise_ratio));

    static const float PREVIOUS_FEEDRATE_THRESHOLD = 0.0001f;
    const bool has_prev_move = prev_block != nullptr && prev.feedrate > PREVIOUS_FEEDRATE_THRESHOLD;

    const float vmax_junction_jd = junction_speed(mode, block, prev, curr, has_prev_move, prev_block);
    const bool use_junction_deviation = vmax_junction_jd >= 0.0f;

    curr.safe_feedrate = use_junction_deviation ? 0.0f : block.feedrate_profile.cruise;

    if (!use_junction_deviation) {
        for (unsigned char a = X; a <= E; ++a) {
            float axis_max_jerk = axis_jerk(mode, static_cast<Axis>(a));
            if (curr.abs_axis_feedrate[a] > axis_max_jerk)
                curr.safe_feedrate = std::min(curr.safe_feedrate, marlin_junctions ?
                    float(block.feedrate_profile.cruise * axis_max_jerk / curr.abs_axis_feedrate[a]) : axis_max_jerk);
        }
    }

    if (rotary)
        for (int axis = 0; axis < 2; ++axis)
            if (rotary->jerk[axis] > 0.f && std::abs(curr.rotary_feedrate[axis]) > rotary->jerk[axis])
                curr.safe_feedrate = std::min(curr.safe_feedrate,
                    curr.feedrate * rotary->jerk[axis] / std::abs(curr.rotary_feedrate[axis]));
    block.feedrate_profile.exit = curr.safe_feedrate;

    float vmax_junction = use_junction_deviation ? vmax_junction_jd : curr.safe_feedrate;
    if (!use_junction_deviation && has_prev_move) {
        bool prev_speed_larger = prev.feedrate > block.feedrate_profile.cruise;
        float smaller_speed_factor = prev_speed_larger ? (block.feedrate_profile.cruise / prev.feedrate) : (prev.feedrate / block.feedrate_profile.cruise);
        vmax_junction = prev_speed_larger ? block.feedrate_profile.cruise : prev.feedrate;

        float v_factor = 1.0f;
        bool limited = false;

        for (unsigned char a = X; a <= E; ++a) {
            if (a == X) {
                Vec3f exit_v = prev.feedrate * (prev.exit_direction);
                if (prev_speed_larger)
                    exit_v *= smaller_speed_factor;
                Vec3f entry_v = block.feedrate_profile.cruise * (curr.enter_direction);
                Vec3f max_xyz_jerk_v = xyz_jerk(mode);
                if (!marlin_junctions) {
                    Vec3f jerk_v = entry_v - exit_v;
                    jerk_v = Vec3f(std::abs(jerk_v.x()), std::abs(jerk_v.y()), std::abs(jerk_v.z()));
                    for (size_t k = 0; k < 3; k++)
                        if (jerk_v[k] > max_xyz_jerk_v[k]) {
                            v_factor *= max_xyz_jerk_v[k] / jerk_v[k];
                            jerk_v *= v_factor;
                            limited = true;
                        }
                }
                for (size_t k = 0; marlin_junctions && k < 3; k++) {
                    float v_exit = exit_v[k], v_entry = entry_v[k];
                    if (limited) {
                        v_exit *= v_factor;
                        v_entry *= v_factor;
                    }
                    const float jerk = bambu ? std::abs(v_entry - v_exit) :
                                       (v_exit > v_entry) ? ((v_entry > 0.0f || v_exit < 0.0f) ? v_exit - v_entry : std::max(v_exit, -v_entry)) :
                                                            ((v_entry < 0.0f || v_exit > 0.0f) ? v_entry - v_exit : std::max(-v_exit, v_entry));
                    if (jerk > max_xyz_jerk_v[k]) {
                        v_factor *= max_xyz_jerk_v[k] / jerk;
                        limited = true;
                    }
                }
            }
            else if (a == Y || a == Z) {
                continue;
            }
            else {
                float v_exit = prev.axis_feedrate[a];
                float v_entry = curr.axis_feedrate[a];

                if (prev_speed_larger)
                    v_exit *= smaller_speed_factor;

                if (limited) {
                    v_exit *= v_factor;
                    v_entry *= v_factor;
                }

                float jerk =
                    (v_exit > v_entry) ?
                    (((v_entry > 0.0f) || (v_exit < 0.0f)) ?
                        (v_exit - v_entry) :
                        std::max(v_exit, -v_entry)) :
                    (((v_entry < 0.0f) || (v_exit > 0.0f)) ?
                        (v_entry - v_exit) :
                        std::max(-v_exit, v_entry));


                float axis_max_jerk = axis_jerk(mode, static_cast<Axis>(a));
                if (jerk > axis_max_jerk) {
                    v_factor *= axis_max_jerk / jerk;
                    limited = true;
                }
            }
        }

        if (rotary)
            for (int axis = 0; axis < 2; ++axis) {
                float v_exit = prev.rotary_feedrate[axis] * (prev_speed_larger ? smaller_speed_factor : 1.f);
                float v_entry = curr.rotary_feedrate[axis];
                const float jerk = v_exit * v_entry >= 0.f ? std::abs(v_entry - v_exit) :
                                                                           std::max(std::abs(v_exit), std::abs(v_entry));
                if (rotary->jerk[axis] > 0.f && jerk * v_factor > rotary->jerk[axis]) {
                    v_factor = rotary->jerk[axis] / jerk;
                    limited = true;
                }
            }
        if (limited)
            vmax_junction *= v_factor;

        float vmax_junction_threshold = vmax_junction * 0.99f;

        if (prev.safe_feedrate > vmax_junction_threshold && curr.safe_feedrate > vmax_junction_threshold)
            vmax_junction = curr.safe_feedrate;
    }

    float v_allowable = max_allowable_speed(-acceleration, curr.safe_feedrate, block.distance);
    block.feedrate_profile.entry = std::min(vmax_junction, v_allowable);

    block.max_entry_speed = vmax_junction;
    block.nominal_length = (block.feedrate_profile.cruise <= v_allowable);
    block.recalculate = true;
    block.safe_feedrate = curr.safe_feedrate;
    return block;
}

void GCodeProcessor::add_flush(size_t keep_last_n_blocks, float additional_time, EMoveType target_move_type)
{
    size_t& open_blocks = m_estimator->open_blocks;
    if (open_blocks < 2 && additional_time <= 0.0f)
        return;
    const bool synchronize_at_end = m_result.nonplanar && additional_time > 0.0f && target_move_type == EMoveType::Noop && open_blocks > keep_last_n_blocks;
    m_scan->flushes.push_back({ m_scan->first_step + m_scan->steps, m_scan->records.end_id(), m_scan->states.size(), open_blocks, keep_last_n_blocks,
                                additional_time, target_move_type, synchronize_at_end, 0, 0 });
    if (open_blocks >= 2)
        open_blocks = keep_last_n_blocks;
}

unsigned int GCodeProcessor::add_style(EMoveType type, size_t axes)
{
    Estimator& scan = *m_estimator;
    if (scan.context_stale || m_scan->contexts.empty()) {
        static_assert(std::is_trivially_copyable_v<Estimate::Context>);
        Estimate::Context context;
        std::memset(static_cast<void*>(&context), 0, sizeof(context));
        context.motion = motion_settings();
        context.skippable_type = m_skippable_type;
        context.layer_id = std::max<unsigned int>(1, m_layer_id);
        context.feed_interval = m_nonplanar_feed_interval;
        context.prepare_stage = m_processing_start_custom_gcode;
        context.nonplanar = m_nonplanar_patch_shell != 0xFF;
        if (m_scan->contexts.empty() || std::memcmp(&m_scan->contexts.back(), &context, sizeof(context)) != 0)
            m_scan->contexts.push_back(context);
        scan.context_stale = false;
    }

    Estimate::Style style;
    style.move.extrusion_role = m_extrusion_role;
    style.move.extruder_id = static_cast<unsigned char>(get_filament_id());
    style.move.cp_color_id = m_cp_color.current;
    style.move.feedrate = m_feedrate;
    style.move.width = m_width;
    style.move.height = m_height;
    style.move.layer_id = std::max<unsigned int>(1, m_layer_id) - 1;
    style.move.state = intern_move_state(move_state(type, axes), true);
    style.context = static_cast<unsigned int>(m_scan->contexts.size() - 1);
    style.fixed_z = m_processing_start_custom_gcode && m_result.belt_tilt_angle == 0.f;
    m_scan->styles.push_back(style);
    return static_cast<unsigned int>(m_scan->styles.size() - 1);
}

Vec3f GCodeProcessor::last_move_position() const
{
    if (!m_scan)
        return m_result.moves.back().position;
    if (m_estimator->last_style == Estimator::NoStyle)
        return m_estimator->last_position;
    const Estimate::Style& style = m_scan->styles[m_estimator->last_style];
    return vertex_position(m_estimator->last_end, style.fixed_z, style.move.extruder_id);
}

bool GCodeProcessor::is_scanned(const Estimate& estimate) { return estimate.serial_from == size_t(-1); }

void GCodeProcessor::start_estimator()
{
    m_estimator = std::make_unique<Estimator>();
    Estimator& scan = *m_estimator;
    GCodeProcessorResult::Moves& moves = m_result.moves;
    const std::vector<TimeBlock>& open = m_time_processor.machines[0].blocks;
    const size_t kept_moves = open.empty() ? moves.size() : std::min<size_t>(moves.size(), open.front().move_id);
    if (m_tool_kinematics || m_options_z_corrector.move_id() || kept_moves == 0 ||
        std::any_of(open.begin(), open.end(), [](const TimeBlock& block) { return block.move_id == 0; })) {
        scan.serial = true;
        return;
    }

    Estimate::Carried& carried = scan.carried;
    scan.next_record = moves.size();
    scan.next_step = scan.open_blocks = open.size();
    scan.last_position = moves.back().position;
    scan.last_end.fill(std::numeric_limits<double>::max());
    carried.first_record = kept_moves - 1;
    for (size_t i = carried.first_record; i < moves.size(); ++i) {
        Estimate::Style& style = carried.styles.emplace_back();
        style.move = moves[i];
        style.move.state = static_cast<unsigned int>(carried.states.size());
        style.context = static_cast<unsigned int>(carried.contexts.size());
        carried.states.push_back(m_result.state(moves[i]));
        carried.contexts.emplace_back();
        Estimate::Record record{};
        record.style = static_cast<unsigned int>(carried.styles.size() - 1);
        record.type = moves[i].type;
        record.flags = StepFlags::OwnVertex;
        if (i < m_result.joints.size())
            for (size_t axis = 0; axis < 3; ++axis)
                record.end[axis] = m_result.joints[i].xyz[axis];
        carried.records.push_back(record);
    }
    for (size_t mode = 0; mode < 2; ++mode) {
        TimeMachine& machine = m_time_processor.machines[mode];
        scan.look_back.states[mode] = machine.prev;
        if (!machine.blocks.empty())
            scan.look_back.blocks[mode] = machine.blocks.back();
        assert(!machine.enabled || machine.blocks.size() == open.size());
        for (const TimeBlock& block : machine.blocks) {
            carried.blocks[mode].push_back(block);
            const bool on_previous = moves[block.move_id].type == EMoveType::Seam;
            Estimate::Record& record = carried.records[block.move_id + (on_previous ? 1 : 0) - carried.first_record];
            record.flags |= on_previous ? StepFlags::Step | StepFlags::OnPrevious : StepFlags::Step;
            record.g1_line_id = block.g1_line_id;
            record.remaining_internal_g1_lines = block.remaining_internal_g1_lines;
            if (block.arc_continuation)
                record.flags |= mode == 0 ? StepFlags::ArcContinuation : StepFlags::StealthArcContinuation;
            Estimate::Context& context = carried.contexts[carried.styles[record.style].context];
            context.skippable_type = block.skippable_type;
            context.layer_id = block.layer_id;
            context.feed_interval = block.feed_interval;
            context.prepare_stage = block.prepare_stage;
            context.nonplanar = block.nonplanar;
        }
    }
    for (TimeMachine& machine : m_time_processor.machines)
        machine.blocks.clear();
    scan.last_move = moves[kept_moves - 1];
    if (kept_moves <= m_result.joints.size())
        scan.last_tip = m_result.joints[kept_moves - 1].xyz;
    if (m_compact) {
        moves.resize(kept_moves);
        archive_finished_moves(false);
        moves.drop_spare_chunks();
        m_result.joints.drop_spare_chunks();
        if (const size_t used = (kept_moves - 1) % MoveArchive::block_size; used > 0) {
            scan.open_chunk = std::make_shared<Estimate::SharedChunk>();
            scan.open_chunk->missing = MoveArchive::block_size - used;
        }
    }
    moves.resize(kept_moves - 1);
    if (keep_joints())
        m_result.joints.resize(kept_moves - 1);
}

void GCodeProcessor::stop_estimator()
{
    if (!m_estimator)
        return;
    if (!m_estimator->serial)
        m_estimator->resume_serial(*this, m_estimator->carried);
    m_estimator.reset();
    settings_changed();
}

GCodeProcessorResult::MoveVertex GCodeProcessor::Estimate::vertex(const GCodeProcessor& processor, const Record& record, const Style& style, const AxisCoords& delta)
{
    Move move;
    write_vertex(move, vertex(processor, record, style), record, style, static_cast<float>(delta[E]));
    return move;
}

void GCodeProcessor::Estimator::resume_serial(GCodeProcessor& processor, const Estimate::Carried& open) const
{
    using Record = Estimate::Record;
    using Jump   = Estimate::Jump;
    GCodeProcessorResult& result = processor.m_result;
    result.moves.push_back(last_move);
    if (processor.keep_joints()) {
        result.joints.resize(result.moves.size());
        result.joints.back().xyz = last_tip;
    }
    auto jump = std::upper_bound(open.jumps.begin(), open.jumps.end(), open.first_record, [](size_t id, const Jump& jump) { return id < jump.id; });
    std::array<size_t, 2> next_block{ 0, 0 };
    for (size_t i = 1; i < open.records.size(); ++i) {
        const Record& record = open.records[i];
        const Estimate::Style& style = open.styles[record.style];
        const Estimate::Context& context = open.contexts[style.context];
        AxisCoords delta;
        for (size_t axis = 0; axis < 4; ++axis)
            delta[axis] = record.end[axis] - open.records[i - 1].end[axis];
        if (jump != open.jumps.end() && jump->id == open.first_record + i)
            delta = (jump++)->delta;
        result.moves.push_back(Estimate::vertex(processor, record, style, delta));
        result.moves.back().state = processor.intern_move_state(open.states[style.move.state], false);
        if (processor.keep_joints()) {
            result.joints.resize(result.moves.size());
            result.joints.back().xyz = Vec3d(record.end[X], record.end[Y], record.end[Z]);
        }
        if (!record.has(StepFlags::Step))
            continue;
        for (size_t mode = 0; mode < 2; ++mode) {
            if (open.blocks[mode].empty())
                continue;
            TimeBlock& block = processor.m_time_processor.machines[mode].blocks.emplace_back();
            static_cast<PlannedBlock&>(block) = open.blocks[mode][next_block[mode]++];
            block.move_type = record.type;
            block.skippable_type = context.skippable_type;
            block.move_id = static_cast<unsigned int>(result.moves.size() - (record.has(StepFlags::OnPrevious) ? 2 : 1));
            block.g1_line_id = record.g1_line_id;
            block.remaining_internal_g1_lines = record.remaining_internal_g1_lines;
            block.layer_id = context.layer_id;
            block.feed_interval = context.feed_interval;
            block.prepare_stage = context.prepare_stage;
            block.nonplanar = context.nonplanar;
            block.arc_continuation = record.has(mode == 0 ? StepFlags::ArcContinuation : StepFlags::StealthArcContinuation);
        }
    }
    for (const auto& [id, feedrate] : open.speeds)
        result.moves[result.moves.size() + id - open.first_record - open.records.size()].actual_feedrate = feedrate;
}

bool GCodeProcessor::Estimator::settles()
{
    const auto settled = [this]() { return settled_layers.load(std::memory_order_acquire) == handed_layers; };
    if (settled())
        return true;
    if (!waits || tbb::this_task_arena::max_concurrency() < 2)
        return false;
    for (const auto give_up = std::chrono::steady_clock::now() + std::chrono::milliseconds(100); std::chrono::steady_clock::now() < give_up;) {
        std::this_thread::sleep_for(std::chrono::microseconds(50));
        if (settled())
            return true;
    }
    waits = false;
    return false;
}

GCodeProcessor::EstimatePtr GCodeProcessor::scan_layer(GCodeReader::ParsedBuffer& buffer)
{
    if (m_estimator && m_estimator->serial && !m_tool_kinematics && m_estimator->settles())
        stop_estimator();
    if (!m_estimator)
        start_estimator();
    Estimator& scan = *m_estimator;
    ++scan.handed_layers;
    EstimatePtr estimate = std::make_shared<Estimate>();
    Estimate& e = *estimate;
    e.scanned = !scan.serial;
    if (scan.serial) {
        e.serial_from = 0;
        e.buffer = std::move(buffer);
        return estimate;
    }

    e.states.emplace_back();
    e.start = scan.last_end;
    e.before = scan.look_back;
    e.first_step = scan.next_step;
    e.records.start(scan.next_record, Estimator::CarriedRecords, buffer.lines.size());
    scan.recent_states = { 0, 0 };
    scan.state_ids.clear();
    scan.state_ids.try_emplace(e.states.front(), 0u);
    scan.last_style = Estimator::NoStyle;

    {
        const ScopeGuard done([this]() { m_scan = nullptr; });
        m_scan = &e;
        settings_changed();
        if (const size_t scanned = scan_lines(buffer); scanned < buffer.lines.size()) {
            scan.serial = true;
            e.serial_from = scanned;
        }
        scan.last_position = last_move_position();
    }
    if (scan.serial)
        e.buffer = std::move(buffer);

    scan.next_step = e.first_step + e.steps;
    scan.next_record = e.records.end_id();
    Estimate::LookBack& look_back = scan.look_back;
    size_t first = e.records.end_id();
    for (size_t seen = 0, found = 0; first > e.records.first_id() && found < 2;) {
        const Estimate::Record& record = e.records[--first];
        if (!record.has(StepFlags::Step))
            continue;
        if (seen++ == 0)
            look_back.after_tool_change = record.type == EMoveType::Tool_change;
        found += record.type != EMoveType::Tool_change;
    }
    Estimate::Deltas deltas(e, first);
    for (size_t id = first; id < e.records.end_id(); ++id) {
        const Estimate::Record& record = e.records[id];
        const AxisCoords delta = deltas.next(id, id == e.records.first_id() ? e.start : e.records[id - 1].end);
        if (!record.has(StepFlags::Step) || record.type == EMoveType::Tool_change)
            continue;
        if (look_back.steps.size() == 2)
            look_back.steps.erase(look_back.steps.begin());
        const Estimate::Style& style = e.styles[record.style];
        look_back.steps.push_back({ delta, style.move.feedrate, record.type, record.has(StepFlags::FollowsBlock), e.contexts[style.context] });
    }
    return estimate;
}

void GCodeProcessor::estimate_motion(Estimate& e) const
{
    if (!e.scanned)
        return;
    for (size_t mode = 0; mode < 2; ++mode) {
        if (!estimates(mode))
            continue;
        std::array<TimeMachine::State, 2> states{ e.before.states[mode], e.before.states[mode] };
        TimeMachine::State *prev = &states[0], *curr = &states[1];
        PlannedBlock before = e.before.blocks[mode];
        for (const Estimate::LookBack::Step& step : e.before.steps) {
            before = step.context.motion.plan(mode, step.delta, step.feedrate, step.type, *prev, *curr, step.follows_block ? &before : nullptr);
            std::swap(prev, curr);
        }
        if (e.before.after_tool_change)
            before = PlannedBlock();
        CarriedVector<PlannedBlock>& blocks = e.blocks[mode];
        blocks.start(e.first_step, Estimator::CarriedSteps, e.steps);
        const PlannedBlock* prev_block = &before;
        Estimate::Deltas deltas(e, 0);
        const AxisCoords* start = &e.start;
        for (size_t id = e.records.first_id(); id < e.records.end_id(); ++id) {
            const Estimate::Record& record = e.records[id];
            const AxisCoords delta = deltas.next(id, *start);
            start = &record.end;
            if (!record.has(StepFlags::Step))
                continue;
            if (record.type == EMoveType::Tool_change)
                prev_block = &blocks.push_back(PlannedBlock());
            else {
                const Estimate::Style& style = e.styles[record.style];
                prev_block = &blocks.push_back(e.contexts[style.context].motion.plan(mode, delta, style.move.feedrate, record.type, *prev, *curr,
                                                                                     record.has(StepFlags::FollowsBlock) ? prev_block : nullptr));
                std::swap(prev, curr);
            }
        }
        e.last_states[mode] = *prev;
    }
}

void GCodeProcessor::plan_speeds(Estimate& e)
{
    if (!e.scanned)
        return;
    Estimate::Carried& carried = m_estimator->carried;
    for (Estimate::Record& record : carried.records)
        record.style += static_cast<unsigned int>(e.styles.size());
    for (Estimate::Style& style : carried.styles) {
        style.context += static_cast<unsigned int>(e.contexts.size());
        style.move.state += static_cast<unsigned int>(e.states.size());
    }
    e.styles.insert(e.styles.end(), carried.styles.begin(), carried.styles.end());
    e.contexts.insert(e.contexts.end(), carried.contexts.begin(), carried.contexts.end());
    e.states.insert(e.states.end(), carried.states.begin(), carried.states.end());
    e.jumps.insert(e.jumps.begin(), carried.jumps.begin(), carried.jumps.end());
    e.speeds = carried.speeds;
    e.records.prepend(carried.records);
    for (size_t mode = 0; mode < 2; ++mode)
        if (estimates(mode))
            e.blocks[mode].prepend(carried.blocks[mode]);

    const size_t end_step = e.first_step + e.steps;
    e.first_step = e.blocks[0].first_id();
    e.steps = end_step - e.first_step;
    size_t first = e.first_step;
    const Estimate::Flush* last_flush = nullptr;
    for (Estimate::Flush& flush : e.flushes) {
        assert(flush.count == flush.steps - first);
        if (flush.count >= 2) {
            const size_t next = flush.steps - flush.keep;
            for (size_t mode = 0; mode < 2; ++mode)
                if (estimates(mode)) {
                    plan_block_speeds(&e.blocks[mode][first], flush.count);
                    if (flush.keep > 0)
                        e.blocks[mode][next].max_entry_speed = e.blocks[mode][next].feedrate_profile.entry;
                }
            first = next;
            last_flush = &flush;
        }
        flush.finished = first;
    }

    size_t record = e.records.end_id();
    const auto step_back = [&e, &record]() {
        while (!e.records[--record].has(StepFlags::Step)) {}
        return record - (e.records[record].has(StepFlags::OnPrevious) ? 1 : 0);
    };
    e.finished_records = e.records.end_id();
    for (size_t step = end_step; step > first; --step)
        e.finished_records = step_back();
    carried.first_record = e.finished_records - 1;
    carried.speeds.erase(std::remove_if(carried.speeds.begin(), carried.speeds.end(), [&e](const auto& speed) { return speed.first < e.finished_records; }),
                         carried.speeds.end());
    if (last_flush != nullptr) {
        const size_t last = step_back();
        const PlannedBlock& block = e.blocks[0][first - 1];
        if (last + 1 == e.finished_records && last + 1 < last_flush->moves && e.records[last + 1].type == EMoveType::Seam && is_timed_move(e.records[last].type))
            carried.speeds.emplace_back(last + 1, block.final_speed(block.trapezoid()));
    }

    e.records.copy_from(carried.first_record, carried.records);
    carried.jumps.assign(std::lower_bound(e.jumps.begin(), e.jumps.end(), carried.first_record,
                                          [](const Estimate::Jump& jump, size_t id) { return jump.id < id; }), e.jumps.end());
    if (carried.first_record > e.records.first_id() && (carried.jumps.empty() || carried.jumps.front().id != carried.first_record)) {
        const AxisCoords& start = e.records[carried.first_record - 1].end;
        carried.jumps.insert(carried.jumps.begin(), { carried.first_record, start, Estimate::Deltas(e, carried.first_record).next(carried.first_record, start) });
    }
    for (size_t mode = 0; mode < 2; ++mode)
        if (estimates(mode))
            e.blocks[mode].copy_from(first, carried.blocks[mode]);
    const auto carry_used = [](auto& items, auto index_of, const auto& from, auto& to) {
        to.clear();
        unsigned int last = 0;
        for (auto& item : items) {
            unsigned int& index = index_of(item);
            if (to.empty() || index != last) {
                last = index;
                to.push_back(from[index]);
            }
            index = static_cast<unsigned int>(to.size() - 1);
        }
    };
    carry_used(carried.records, [](Estimate::Record& record) -> unsigned int& { return record.style; }, e.styles, carried.styles);
    carry_used(carried.styles, [](Estimate::Style& style) -> unsigned int& { return style.context; }, e.contexts, carried.contexts);
    carry_used(carried.styles, [](Estimate::Style& style) -> unsigned int& { return style.move.state; }, e.states, carried.states);

    if (e.serial_from != size_t(-1))
        e.tail = std::move(carried);
}

void GCodeProcessor::finish_moves(Estimate& e) const
{
    if (!e.scanned)
        return;
    const bool stealth = estimates(1);
    const size_t finished_steps = e.flushes.empty() ? e.first_step : e.flushes.back().finished;
    e.results.reserve(finished_steps - e.first_step);
    e.boundary = e.records.first_id();
    e.finished_moves = e.finished_records - e.boundary - 1;

    size_t known_states = e.states.size();
    const auto add_state = [&](unsigned int state, float temperature) {
        const auto [it, inserted] = e.temperature_states.try_emplace(Estimate::temperature_key(state, temperature), static_cast<unsigned int>(e.states.size()));
        if (inserted) {
            Estimate::State changed = e.states[state];
            changed.temperature = temperature;
            e.states.push_back(changed);
        }
        if (it->second >= known_states)
            e.changed_states.push_back(it->second);
    };

    size_t step = e.first_step;
    size_t id = e.records.first_id();
    const Estimate::Flush* seam_flush = nullptr;
    Estimate::Vertex from, to = Estimate::vertex(*this, e.records[id], e.styles[e.records[id].style]);
    for (Estimate::Flush& flush : e.flushes) {
        while (step < flush.finished) {
            const Estimate::Record& record = e.records[++id];
            const Estimate::Style& style = e.styles[record.style];
            from = to;
            to = Estimate::vertex(*this, record, style);
            if (!record.has(StepFlags::Step))
                continue;

            const PlannedBlock& block = e.blocks[0][step];
            const Trapezoid trapezoid = block.trapezoid();
            Estimate::Result result;
            result.time[0] = block.time(trapezoid);
            if (stealth) {
                const PlannedBlock& stealth_block = e.blocks[1][step];
                result.time[1] = stealth_block.time(stealth_block.trapezoid());
            }
            result.g1_line_id = record.g1_line_id;
            result.remaining_internal_g1_lines = record.remaining_internal_g1_lines;
            result.context = style.context;
            result.type = record.type;
            result.flags = record.flags;
            if (!record.has(StepFlags::OnPrevious) && is_timed_move(record.type)) {
                result.flags |= StepFlags::Timed;
                if (!is_timed_move(from.type) && !(seam_flush == &flush && e.speeds.back().first == id - 1))
                    e.speeds.emplace_back(id - 1, block.feedrate_profile.entry);
                result.cruise_feedrate = trapezoid.cruise_feedrate;
                result.final_feedrate = block.final_speed(trapezoid);
                result.changes = TimeMachine::speed_change_fractions(block, trapezoid, from.position, to.position);
                const float from_temperature = e.states[from.state].temperature, to_temperature = e.states[to.state].temperature;
                for (float change : result.changes)
                    if (change != 0.0f) {
                        ++e.finished_moves;
                        if (from.type == to.type)
                            if (const float temperature = lerp(from_temperature, to_temperature, change); temperature != to_temperature)
                                add_state(to.state, temperature);
                    }
                if (id + 1 < flush.moves && id + 1 < e.finished_records && e.records[id + 1].type == EMoveType::Seam) {
                    e.speeds.emplace_back(id + 1, result.final_feedrate);
                    seam_flush = &flush;
                }
            }
            e.results.push_back(result);
            ++step;
        }
        known_states = e.states.size();
        flush.changed_states = e.changed_states.size();
    }
    e.blocks = {};
}

void GCodeProcessor::commit(Estimate& e)
{
    if (!e.scanned)
        return;
    for (size_t mode = 0; mode < 2; ++mode)
        if (estimates(mode))
            m_time_processor.machines[mode].prev = e.last_states[mode];
    size_t first = e.first_step;
    for (const Estimate::Flush& flush : e.flushes) {
        for (size_t mode = 0; mode < 2; ++mode)
            if (estimates(mode))
                e.commit_times(m_result, m_time_processor.machines[mode], flush, mode, first);
        first = flush.finished;
    }

    constexpr unsigned int unknown = static_cast<unsigned int>(-1);
    e.state_ids.assign(e.states.size(), unknown);
    const auto add_state = [&](size_t state) {
        if (e.state_ids[state] == unknown)
            e.state_ids[state] = intern_move_state(e.states[state], false);
    };
    size_t scanned_states = 0, changed_states = 0;
    for (const Estimate::Flush& flush : e.flushes) {
        for (; scanned_states < flush.states; ++scanned_states)
            add_state(scanned_states);
        for (size_t i = flush.changed_states; i > changed_states; --i)
            add_state(e.changed_states[i - 1]);
        changed_states = flush.changed_states;
    }
    for (; scanned_states < e.states.size(); ++scanned_states)
        add_state(scanned_states);

    e.previous_move = m_estimator->last_move;
    e.previous_tip = m_estimator->last_tip;
    if (e.finished_moves == 0)
        return;
    for (const auto& [id, feedrate] : e.speeds)
        if (id == e.boundary)
            e.previous_move.actual_feedrate = feedrate;
    const size_t last = e.finished_records - 1;
    const Estimate::Record& record = e.records[last];
    Estimate::Move& move = m_estimator->last_move;
    move = Estimate::vertex(*this, record, e.styles[record.style], Estimate::Deltas(e, last).next(last, e.records[last - 1].end));
    move.state = e.state_ids[move.state];
    for (const auto& [id, feedrate] : e.speeds)
        if (id == last)
            move.actual_feedrate = feedrate;
    if (e.holds_step(last)) {
        move.time = e.results.back().time;
        if (e.results.back().has(StepFlags::Timed))
            move.actual_feedrate = e.results.back().final_feedrate;
    }
    m_estimator->last_tip = Vec3d(record.end[X], record.end[Y], record.end[Z]);
    add_parts(e);
}

void GCodeProcessor::add_parts(Estimate& e)
{
    GCodeProcessorResult::Moves& moves = m_result.moves;
    auto& joints = m_result.joints;
    constexpr size_t chunk_size = GCodeProcessorResult::Moves::chunk_size;
    static_assert(chunk_size == std::decay_t<decltype(joints)>::chunk_size && chunk_size == MoveArchive::block_size);
    const bool with_joints = keep_joints();
    for (size_t begin = moves.size(), end = begin + e.finished_moves; begin < end;) {
        const size_t chunk = begin / chunk_size, part_end = std::min(end, (chunk + 1) * chunk_size);
        const bool starts = begin % chunk_size == 0, completes = part_end == (chunk + 1) * chunk_size;
        const bool packs_alone = m_compact && starts && completes;
        if (m_compact && starts) {
            if (moves.capacity() < part_end)
                moves.add_spare_chunk(packs_alone ? nullptr : m_result.archive ? m_result.archive->take_moves() : GCodeProcessorResult::Moves::make_chunk());
            else if (packs_alone)
                moves.take_chunk(chunk);
            if (with_joints && joints.capacity() < part_end)
                joints.add_spare_chunk(packs_alone ? nullptr : m_result.archive ? m_result.archive->take_joints() : std::decay_t<decltype(joints)>::make_chunk());
            else if (with_joints && packs_alone)
                joints.take_chunk(chunk);
        }
        moves.resize(part_end);
        if (with_joints)
            joints.resize(part_end);
        Estimate::Part& part = e.parts.emplace_back();
        part.count = part_end - begin;
        part.moves = packs_alone ? nullptr : &moves[begin];
        part.joints = packs_alone || !with_joints ? nullptr : &joints[begin];
        part.block = nullptr;
        if (m_compact) {
            if (starts && !completes) {
                m_estimator->open_chunk = std::make_shared<Estimate::SharedChunk>();
                m_estimator->open_chunk->missing = chunk_size;
            }
            if (!packs_alone)
                part.shared = m_estimator->open_chunk;
            if (completes) {
                MoveArchive& archive = move_archive();
                assert(archive.blocks() == chunk);
                part.block = &archive.open(packs_alone ? nullptr : moves.take_chunk(chunk), packs_alone || !with_joints ? nullptr : joints.take_chunk(chunk));
                if (part.shared)
                    part.shared->block = part.block;
                m_estimator->open_chunk.reset();
            }
        }
        begin = part_end;
    }
}

void GCodeProcessor::Estimate::commit_times(GCodeProcessorResult& result, TimeMachine& machine, const Flush& flush, size_t mode, size_t first)
{
    if (flush.count < 2) {
        if (flush.additional_time > 0.0f)
            machine.m_additional_time_buffer.emplace_back(flush.target_move_type, flush.additional_time);
        return;
    }
    TimeMachine::AdditionalTimes additional_times = machine.take_additional_times(flush.synchronize_at_end ? 0.0f : flush.additional_time, flush.target_move_type);
    for (size_t id = first; id < flush.finished; ++id) {
        Result& step = results[id - first_step];
        const Context& context = contexts[step.context];
        const float own_time = step.time[mode];
        float block_time = own_time + machine.host_feed.stall(context.feed_interval, context.nonplanar,
                                                              step.has(mode == 0 ? StepFlags::ArcContinuation : StepFlags::StealthArcContinuation), machine.time);
        if (flush.synchronize_at_end && id + 1 == flush.finished)
            block_time += flush.additional_time;
        block_time = additional_times.add_to(block_time, step.type);
        machine.add_block_time(block_time, context.prepare_stage, context.layer_id);
        if (context.skippable_type != SkipType::stNone)
            result.skippable_part_time[context.skippable_type] += own_time;
        step.time[mode] = block_time;
        if (mode != 0 || step.has(StepFlags::Timed))
            machine.cache_line_time(step.g1_line_id, step.remaining_internal_g1_lines);
    }
    machine.m_additional_time_buffer.assign(additional_times.buffer.begin() + additional_times.next, additional_times.buffer.end());
}

void GCodeProcessor::place_moves(Estimate& e) const
{
    if (!e.scanned)
        return;
    if (e.finished_moves > 0) {
        const bool with_joints = keep_joints();
        auto part = e.parts.begin();
        size_t next = 0;
        const auto place = [&](const Vec3d& tip, const auto& write) {
            if (next == 0 && part->moves == nullptr) {
                part->block->open_moves = m_result.archive->take_moves();
                part->block->open_joints = m_result.archive->take_joints();
                part->moves = part->block->open_moves.get();
                part->joints = part->block->open_joints.get();
            }
            write(part->moves[next]);
            if (with_joints) {
                part->joints[next] = JointPose();
                part->joints[next].xyz = tip;
            }
            if (++next < part->count)
                return;
            if (part->shared) {
                if (part->shared->missing.fetch_sub(next, std::memory_order_acq_rel) == next)
                    m_result.archive->close(*part->shared->block, false);
            } else if (part->block != nullptr)
                m_result.archive->close(*part->block, false);
            ++part;
            next = 0;
        };
        struct Point
        {
            Estimate::Vertex vertex;
            float            delta_extruder{ 0.0f };
            float            width{ 0.0f };
            float            height{ 0.0f };
        };
        Estimate::Deltas deltas(e, e.boundary);
        const auto point = [&](size_t id, const AxisCoords& start) {
            const Estimate::Record& record = e.records[id];
            const Estimate::Style& style = e.styles[record.style];
            const float delta_extruder = static_cast<float>(deltas.next(id, start)[E]);
            return Point{ Estimate::vertex(*this, record, style), record.has(StepFlags::OwnVertex) ? style.move.delta_extruder : delta_extruder,
                          style.move.width, style.move.height };
        };

        place(e.previous_tip, [&e](GCodeProcessorResult::MoveVertex& move) { move = e.previous_move; });
        size_t id = e.boundary;
        auto speed = e.speeds.cbegin();
        auto result = e.results.cbegin();
        while (speed != e.speeds.cend() && speed->first == id)
            ++speed;
        Point from, to = point(id, e.records[id].end);
        for (++id; id < e.finished_records; ++id) {
            const Estimate::Record& record = e.records[id];
            const Estimate::Style& style = e.styles[record.style];
            const Vec3d tip(record.end[X], record.end[Y], record.end[Z]);
            from = to;
            to = point(id, e.records[id - 1].end);
            const unsigned int state = e.state_ids[to.vertex.state];
            float actual_feedrate = style.move.actual_feedrate;
            std::array<float, 2> time = style.move.time;
            for (; speed != e.speeds.cend() && speed->first == id; ++speed)
                actual_feedrate = speed->second;
            if (e.holds_step(id)) {
                const Estimate::Result& step = *result++;
                if (step.has(StepFlags::Timed)) {
                    const float from_temperature = e.states[from.vertex.state].temperature, to_temperature = e.states[to.vertex.state].temperature;
                    const bool interpolate = from.vertex.type == to.vertex.type;
                    for (float t : step.changes)
                        if (t != 0.0f)
                            place(tip, [&](GCodeProcessorResult::MoveVertex& move) {
                                Estimate::write_vertex(move, to.vertex, record, style, to.delta_extruder);
                                move.state = state;
                                TimeMachine::SpeedChange change;
                                change.position = from.vertex.position + t * (to.vertex.position - from.vertex.position);
                                change.delta_extruder = interpolate ? lerp(from.delta_extruder, to.delta_extruder, t) : to.delta_extruder;
                                change.width = interpolate ? lerp(from.width, to.width, t) : to.width;
                                change.height = interpolate ? lerp(from.height, to.height, t) : to.height;
                                change.fraction = t;
                                change.place(move, step.cruise_feedrate, m_compact);
                                const float temperature = interpolate ? lerp(from_temperature, to_temperature, t) : to_temperature;
                                if (temperature != to_temperature)
                                    move.state = e.state_ids[e.temperature_states.find(Estimate::temperature_key(to.vertex.state, temperature))->second];
                            });
                    actual_feedrate = step.final_feedrate;
                }
                time = step.time;
            }
            if (id + 1 < e.finished_records)
                place(tip, [&](GCodeProcessorResult::MoveVertex& move) {
                    Estimate::write_vertex(move, to.vertex, record, style, to.delta_extruder);
                    move.state = state;
                    move.actual_feedrate = actual_feedrate;
                    move.time = time;
                });
        }
        assert(part == e.parts.end() && result == e.results.cend());
    }
    e.records = {};
    e.results = {};
}

void GCodeProcessor::settle(Estimate& e)
{
    if (e.serial_from != size_t(-1))
        process_serially(e);
    m_estimator->settled_layers.fetch_add(1, std::memory_order_release);
}

void GCodeProcessor::process_serially(Estimate& e)
{
    if (e.scanned)
        m_estimator->resume_serial(*this, e.tail);
    settings_changed();
    size_t line_id = 0;
    GCodeReader::replay(e.buffer,
        [&](const GCodeReader::ParsedBuffer::Line& line) {
            if (line_id < e.serial_from) {
                ++line_id;
                return true;
            }
            if (m_tool_kinematics)
                return false;
            ++m_line_id;
            m_start_position = m_end_position;
            process_G1(MoveTarget(line));
            return true;
        },
        [&](const GCodeReader::GCodeLine& line) {
            if (line_id < e.serial_from)
                ++line_id;
            else
                process_gcode_line(line, false);
        });
}

void GCodeProcessor::add_object_masses(const Estimate& e)
{
    if (!e.scanned)
        return;
    Estimate::Deltas deltas(e, 0);
    auto jump = e.jumps.cbegin();
    const AxisCoords* previous = &e.start;
    unsigned int last_style = Estimator::NoStyle;
    MassStyle style;
    float area = 0.0f;
    for (size_t id = e.records.first_id(); id < e.records.end_id(); ++id) {
        const Estimate::Record& record = e.records[id];
        const AxisCoords delta = deltas.next(id, *previous);
        const AxisCoords& start = jump != e.jumps.cend() && jump->id == id ? (jump++)->start : *previous;
        previous = &record.end;
        if (record.type != EMoveType::Extrude)
            continue;
        const GCodeProcessorResult::MoveVertex& move = e.styles[record.style].move;
        if (record.style != last_style) {
            last_style = record.style;
            style = mass_style(move.extruder_id, move.extrusion_role, move.height, move.layer_id);
            area = filament_section(move.extruder_id).area;
        }
        const float volume = area * delta[E];
        if (has_object_mass(move.extrusion_role, volume))
            add_object_mass(style, Vec3d(start[X], start[Y], start[Z]) + style.offset, Vec3d(record.end[X], record.end[Y], record.end[Z]) + style.offset, volume);
    }
}

}
