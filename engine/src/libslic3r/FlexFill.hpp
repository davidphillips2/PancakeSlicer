#pragma once

#include "FlexSolver.hpp"
#include "Point.hpp"
#include "StrengthOrient.hpp"
#include "Polyline.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r {

class BoundingBox;
class DynamicPrintConfig;
class ModelObject;
class PrintObject;
class PrintRegionConfig;

class FlexField
{
public:
    FlexField(const FlexGrid &grid, const Vec3d &corner, std::vector<float> turns, const std::function<void()> &throw_if_canceled);

    Polylines lines(const BoundingBox &box, double z) const;

private:
    std::array<int, 3> m_size;
    double             m_cell;
    Vec3d              m_corner;
    std::vector<Vec3f> m_phase;
};

using FlexFields = std::vector<std::shared_ptr<const FlexField>>;

bool flex_infill(const PrintRegionConfig &config);

struct FlexPlan
{
    FlexFields  fields;
    std::string no_infill;
    std::string no_walls;
    std::string guessed;
};

FlexPlan plan_flex(PrintObject &object, const std::string &blocked);

struct FlexPreview
{
    std::array<int, 3>   size;
    double               cell;
    Vec3d                corner;
    std::vector<uint8_t> stress;
    std::vector<uint8_t> level;
    std::vector<uint8_t> strips;
    std::string          no_strips;
    double               strength;
};

FlexPreview preview_flex(const ModelObject &object, const DynamicPrintConfig &config, std::string &why);

std::vector<StrengthPose> flex_poses(const ModelObject &object, const DynamicPrintConfig &config, std::string &why);

}
