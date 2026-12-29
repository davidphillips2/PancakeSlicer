#pragma once

#include "ExtrusionEntity.hpp"

namespace Slic3r {

class BoundingBox;
class ExPolygon;
class Layer;

Polygons outlines_near(const Layer &layer, const BoundingBox &box);
void fit_supported_bridge_lines(const Layer &layer, const ExPolygon &area, double spacing, ExtrusionEntity *lines);

} // namespace Slic3r
