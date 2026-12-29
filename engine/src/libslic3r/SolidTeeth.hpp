#pragma once

#include "Polygon.hpp"

namespace Slic3r {

class Layer;
class PrintObject;

Polygons narrow_teeth(const Layer &layer);
void     reinforce_teeth(PrintObject &object);

} // namespace Slic3r
