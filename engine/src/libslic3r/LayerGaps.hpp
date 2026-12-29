#pragma once

#include "Slicing.hpp"

#include <vector>

namespace Slic3r {

class Layer;
class PrintObject;

constexpr double WidestLayerGap = 0.5;

std::vector<coordf_t> generate_object_layers(const PrintObject &object, const SlicingParameters &params, const std::vector<coordf_t> &profile);

void keep_layer_gaps_open(const PrintObject &object, const std::vector<Layer *> &layers);

const Layer *layer_rested_on(const Layer &layer);

bool is_layer_gap(const PrintObject &object, double from, double to);

} // namespace Slic3r
