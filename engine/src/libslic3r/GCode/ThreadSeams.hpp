#pragma once

#include "SeamPlacer.hpp"

namespace Slic3r::SeamPlacerImpl {

void sink_seams_into_threads(const PrintObject &po, std::vector<PrintObjectSeamData::LayerSeams> &layers);

} // namespace Slic3r::SeamPlacerImpl
