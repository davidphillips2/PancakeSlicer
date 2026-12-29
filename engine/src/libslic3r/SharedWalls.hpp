#pragma once

#include "Layer.hpp"

#include <vector>

namespace Slic3r {

class PrintObject;

SurfaceCollection reach_neighbours(const Layer &layer, const LayerRegionPtrs &group, const SurfaceCollection &slices);
void share_walls(Layer &layer, std::vector<unsigned char> &done);
void share_hidden_infill(PrintObject &object);

}
