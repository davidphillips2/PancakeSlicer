#pragma once
#include "LayerField.hpp"
#include "LayerFieldOpt.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/FlexSolver.hpp"
#include "libslic3r/Point.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r {
class ModelObject;
class PrintObject;
struct GCodeProcessorResult;
}

namespace Slic3r::Nonplanar {

struct FrdResult
{
    std::vector<int>                   ids;
    std::vector<Vec3d>                 nodes;
    std::vector<std::array<int, 4>>    tets;
    std::vector<std::array<double, 6>> stress;
    std::vector<char>                  has_stress;
    size_t                             stress_blocks    = 0;
    size_t                             skipped_elements = 0;

    BoundingBoxf3 bbox() const;
};

FrdResult parse_frd(const std::string &path);

struct StressSummary
{
    size_t nodes = 0, elements = 0, skipped_elements = 0, stress_blocks = 0, loaded_nodes = 0;
    double loaded_pct = 0., tension_pct = 0., low_confidence_pct = 0.;
    double ref_p95_mpa = 0., threshold_mpa = 0., peak_mpa = 0.;
};

struct PrincipalStress
{
    std::vector<Vec3d>  dir;
    std::vector<double> mag;
    std::vector<double> confidence;
    std::vector<int>    sign;
    std::vector<char>   loaded;
    StressSummary       summary;
};

PrincipalStress compute_principal_stress(const FrdResult &frd, double threshold, double tension_ratio);

std::string inspect_frd_json(const std::string &path, double threshold, double tension_ratio);

struct StressTets
{
    std::vector<Vec3d>                nodes;
    std::vector<std::array<int, 4>>   tets;
    std::vector<std::array<Vec3d, 4>> grad;
    std::vector<double>               volume;
    std::vector<Vec3d>                dir;
    std::vector<double>               mag;
    std::vector<char>                 loaded;

    Vec3d centroid(size_t tet) const;
};

struct StressAlignmentStats
{
    StressSummary summary;
    double layer_angle_median_deg = 0., layer_angle_p90_deg = 0.;
    double flat_layer_angle_median_deg = 0., flat_layer_angle_p90_deg = 0.;
    double bead_angle_median_deg = 0., bead_angle_p90_deg = 0.;
    double bead_aligned_pct = 0., bead_alignment_score = 0.;
    double flat_bead_angle_median_deg = 0., flat_bead_angle_p90_deg = 0.;
    double flat_bead_aligned_pct = 0., flat_bead_alignment_score = 0.;
};

class StressLayerField final : public LayerField
{
public:
    StressLayerField(StackLayerField levels, double base, double offset, double slope, bool whole_levels, StressTets tets, const StressSummary &summary);

    double phi(const Vec3d &p) const override;
    double z_at(const Vec2d &xy, double level) const override;
    Vec3d  gradient(const Vec3d &p) const override;
    double identity_below() const override { return m_base; }
    double max_slope_near(const Vec2d &, double level) const override { return level <= m_base ? 0. : m_slope; }
    bool   whole_levels() const override { return m_whole_levels; }

    double               dominant_fill_angle() const { return m_fill_angle; }
    StressAlignmentStats evaluate_alignment(const GCodeProcessorResult &result, const Vec3d &plate_offset) const;

private:
    StackLayerField m_levels;
    double          m_base, m_offset, m_slope;
    bool            m_whole_levels;
    StressTets      m_tets;
    StressSummary   m_summary;
    double          m_fill_angle = 0.;
};

Matrix3d part_turn(const ModelObject &object);

FlexSamples stress_tensors(const std::string &path, const Matrix3d &turn, const BoundingBoxf3 &part);

std::vector<float> sample_stress(const std::string &path, const Matrix3d &turn, const BoundingBoxf3 &part, const Vec3d &corner, double cell, const std::array<int, 3> &size);

std::shared_ptr<const StressLayerField> build_stress_field(const PrintObject &object, std::string *why = nullptr);

}
