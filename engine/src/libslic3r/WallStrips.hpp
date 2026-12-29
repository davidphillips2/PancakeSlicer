#pragma once

#include "ExPolygon.hpp"
#include "Polygon.hpp"

#include <functional>
#include <string>
#include <vector>

namespace Slic3r {

class ExtrusionEntity;
class Layer;
class PrintObject;
class PrintObjectConfig;
class PrintRegionConfig;

using StressMask = std::function<Polygons(double z, float above)>;

struct StripRoom
{
    double                  z;
    double                  thick;
    std::vector<ExPolygons> rings;
};

int strip_pairs(const PrintObjectConfig &config);

std::string why_no_wall_strips(const PrintRegionConfig &config);

std::string why_no_wall_strips(const PrintObject &object);

std::vector<ExPolygons> strip_rings(const ExPolygons &inside, double line, int pairs);

std::vector<float> strip_levels(int pairs, double raise);

double raise_for_budget(const std::vector<StripRoom> &rooms, const StressMask &mask, int pairs, double plastic);

void plan_wall_strips(PrintObject &object, const StressMask &mask, bool capped);

void print_wall_strips(Layer &layer);

bool is_wall_strip(const ExtrusionEntity &entity);

}
