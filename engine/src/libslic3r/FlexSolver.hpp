#pragma once

#include <Eigen/Core>

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

namespace Slic3r {

using FlexVec = Eigen::Matrix<float, 3, 1, Eigen::DontAlign>;

struct FlexGrid
{
    std::array<int, 3> size{ 0, 0, 0 };
    double             cell{ 1. };
    std::vector<float> plastic;

    size_t index(int x, int y, int z) const { return size_t(x) + size_t(size[0]) * (size_t(y) + size_t(size[1]) * size_t(z)); }
    size_t cells() const { return size_t(size[0]) * size_t(size[1]) * size_t(size[2]); }
};

struct FlexLoads
{
    struct Push
    {
        std::vector<size_t> cells;
        FlexVec             force;
    };
    std::vector<size_t> held;
    std::vector<Push>   pushed;
};

constexpr float LeastPlastic = 0.05f;

using FlexTensor = std::array<float, 6>;

struct FlexSamples
{
    int                     cases{ 0 };
    bool                    both_ways{ false };
    std::vector<float>      weight;
    std::vector<FlexTensor> stress;
};

std::vector<float> flex_stress(const FlexGrid &grid, const FlexLoads &loads, const std::function<void()> &throw_if_canceled, FlexSamples *samples = nullptr);

float stress_above(const FlexGrid &grid, const std::vector<float> &stress, const std::vector<size_t> &cells, double share);

std::vector<FlexVec> flex_warp(const FlexGrid &grid, const std::vector<float> &turns, const std::function<void()> &throw_if_canceled);

}
