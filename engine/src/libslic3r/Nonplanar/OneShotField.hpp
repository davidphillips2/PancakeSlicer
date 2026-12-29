#pragma once
#include <chrono>
#include "FieldObjective.hpp"
#include "NpField.hpp"
#include "OneShotState.hpp"
#include "Rests.hpp"
#include "libslic3r/Point.hpp"

#include <admesh/stl.h>

#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r {
class PrintObject;
}

namespace Slic3r::Nonplanar {

constexpr double MeasureWorkBudget   = 15000.;
constexpr double MeasureWorkFacets   = 50000.;
constexpr double MeasureWorkMaxScale = 10.;
constexpr double MeasureSafetyNet    = 7200.;
double                               *measure_work(const PrintObject &object, OneShotState &state);
std::chrono::steady_clock::time_point measure_deadline(OneShotState &state);

constexpr int MaxRepicks = 2;
void measured_export_check(PrintObject &object, OneShotState &state, const std::function<void()> &resolve);
bool measured_repick(const PrintObject &object, OneShotState &state, double ratio, const Floating &floating, bool support);
bool band_control(const PrintObject &object, OneShotState &state);
bool control_past_cap(const PrintObject &object, OneShotState &state);
bool body_earns_control(const PrintObject &object, OneShotState &state, const Floating &floating);
bool planar_keeps_pick(const PrintObject &object, OneShotState &state, const Floating &floating, double net);
bool past_floating_bar(const PrintObject &object, OneShotState &state, const Floating &floating);
bool auto_offer(const PrintObject &object, OneShotState &state, double t_ps, double pick_rms, double pick_time);

bool route_forced(const std::string &cuts);

ObjectiveGeometry objective_geometry(const indexed_triangle_set &mesh, int wall_loops, int top_shell_layers, double line_width,
                                     double layer_height, const std::function<bool(const std::array<Vec3d, 3> &)> &unsampled = {});

ObjectiveMachine objective_machine(const PrintObject &object, const ObjectiveGeometry &geom, double tilt_max);

enum class OneShotAbort { None, CpuTime, WallTime, Infeasible };
struct OneShotAbortReason
{
    OneShotAbort kind = OneShotAbort::None;
    std::string  what;
};

NpField one_shot_field(const PrintObject &object, const indexed_triangle_set &mesh, double tilt_max, const std::function<void()> &cancel,
                       std::string &student, int &polish_k, OneShotAbortReason &abort, std::vector<NpField> *time_cut = nullptr,
                       const std::function<bool(const std::array<Vec3d, 3> &)> &unsampled = {});

void choose_route(PrintObject &object, OneShotState &state);

bool admit_time_cut(const PrintObject &object, OneShotState &state, std::vector<NpField> &cuts);
bool admit_lean_offer(const PrintObject &object, OneShotState &state, std::vector<NpField> &cuts);

double max_time_ratio_override();

}
