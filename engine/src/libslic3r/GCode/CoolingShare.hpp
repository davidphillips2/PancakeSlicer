#pragma once

#include <vector>

namespace Slic3r {

class Layer;

double cooling_share(const std::vector<const Layer *> &layers);

}
