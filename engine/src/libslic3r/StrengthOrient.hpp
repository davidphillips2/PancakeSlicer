#pragma once

#include "FlexSolver.hpp"
#include "Point.hpp"

#include <vector>

namespace Slic3r {

class TriangleMesh;

struct StrengthPose
{
    Vec3d  up{ 0., 0., 1. };
    bool   current{ false };
    bool   best{ false };
    bool   steady{ false };
    double strength{ 0. };
    double pull{ 0. };
    double cost{ 0. };
    double support_area{ 0. };
    double bed_area{ 0. };
    double height{ 0. };
};

double layer_strength(const FlexSamples &samples, const Vec3d &up, double *pull = nullptr);

std::vector<StrengthPose> rank_for_strength(const TriangleMesh &mesh, const Matrix3d &turn, const FlexSamples &samples, double overhang_angle);

}
