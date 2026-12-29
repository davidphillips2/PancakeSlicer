#pragma once

#include <cstddef>
#include <vector>

namespace Slic3r {

class Layer;
class PrintObject;

std::vector<size_t> find_layer_sources(const PrintObject &object);
void                copy_perimeters(Layer &layer, const Layer &same);

}
