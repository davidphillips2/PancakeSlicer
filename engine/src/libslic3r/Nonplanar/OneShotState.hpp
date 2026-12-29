#pragma once
#include "NpField.hpp"
#include "libslic3r/Exception.hpp"

#include <chrono>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r {
class PrintObject;
}

namespace Slic3r::Nonplanar {

struct MultiplanarPlan;
struct MeasuredPrint;

struct OneShotState
{
    static constexpr double MaxTimeRatio = 1.15;

    std::shared_ptr<const NpField> solved;
    struct RawSolve
    {
        NpField              field;
        std::vector<NpField> time_cut;
        double               cap_scale;
        bool                 anchor;
    };
    std::shared_ptr<const RawSolve> raw;
    bool                           z_only = false;
    std::string                    decision;
    std::string                    student = "none";
    int                            polish_k = 0;
    double                         max_time_ratio_override = -1.;
    std::shared_ptr<const MultiplanarPlan> route;
    std::string                    route_log;
    int                            plinth_layers = 0;
    bool                           plinth_applied = false;
    int                            plinth_user_layers = 0;
    double                         plinth_user_expansion = 0., plinth_user_first_expansion = 0.;
    bool                           injected = false;
    bool                           forced_arm = false;
    std::string                    forced_why;
    std::string                    route_cuts;
    double                         measured_ratio   = std::numeric_limits<double>::quiet_NaN();
    int                            measured_repicks = 0;
    bool                           measured_anchor  = false;
    double                         measured_seconds = 0.;
    std::chrono::steady_clock::time_point measure_deadline {};
    double                         measure_work_left = std::numeric_limits<double>::quiet_NaN();
    double                         cap_scale        = 1.;
    std::string                    time_cut_note;
    enum class Offer { Body, NormalSupport, Control, Auto, Planar };
    Offer                          offer            = Offer::Body;
    double                         measured_floating = std::numeric_limits<double>::quiet_NaN();
    double                         control_floating  = std::numeric_limits<double>::quiet_NaN();
    std::string                    auto_note;
    std::string                    band_note;
    bool                           auto_weighed = false;
    std::shared_ptr<const MeasuredPrint> auto_measured;
    bool                           auto_floats = false;
    bool                           auto_planar = false;
    double                         planar_air  = -1.;

    double max_time_ratio() const { return max_time_ratio_override > 0. ? max_time_ratio_override : MaxTimeRatio; }
    double measured_room() const { return max_time_ratio() / measured_ratio - 1.; }
    double time_ratio() const;
    double time_cap() const;
    bool combine_infill() const
    {
        if (solved)
            for (const auto &[key, value] : solved->terms)
                if (key == "stat_infill_separate")
                    return value < 0.5;
        return true;
    }
    std::string offers() const;
    std::string floating_decision() const;

    bool field() const { return solved != nullptr; }
    bool field_path() const { return field() && !z_only; }
};

inline const std::string FieldSolverOffer = "field solver ";
inline constexpr const char *OneShotUnavailable = "One-shot field isn't in this build—pick another mode.";

#ifdef PANCAKE_ENABLE_RESEARCH_OPTIMIZERS
inline constexpr bool OneShotBuilt = true;
bool oneshot_requested(const PrintObject &object);
void solve_oneshot(PrintObject &object);
#else
inline constexpr bool OneShotBuilt = false;
inline bool oneshot_requested(const PrintObject &) { return false; }
[[noreturn]] inline void solve_oneshot(PrintObject &)
{
    throw SlicingError(OneShotUnavailable);
}
#endif

}
