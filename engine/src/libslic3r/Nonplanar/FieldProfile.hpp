#pragma once
#include "libslic3r/Point.hpp"

#include <admesh/stl.h>

#include <utility>
#include <vector>

namespace Slic3r::Nonplanar {

struct NpField;

inline constexpr double PlanarFieldSpread = 0.05;
inline constexpr double TopSpreadLayers   = 6.;

bool smooth_layers();

double in_plane_spread(const NpField &field);

std::vector<double> layer_profile(const NpField &field, double first_layer, double top, double min_h, double max_h,
                                  const std::vector<std::pair<double, double>> &planar_bands = {}, double planar_h = 0.);

std::vector<std::pair<double, double>> supported_underside_bands(const indexed_triangle_set &mesh, int threshold_deg, double band);

}
