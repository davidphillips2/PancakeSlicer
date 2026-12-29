#pragma once

#include "ExPolygon.hpp"
#include "Polyline.hpp"

#include <cstddef>

namespace Slic3r {

class Layer;

ExPolygons bands_of(const Layer &layer);
void       spread_ring_starts(ThickPolylines &rings, size_t first, size_t layer_id);

} // namespace Slic3r
