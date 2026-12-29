#pragma once

#include "../ExPolygon.hpp"
#include "../PrintConfig.hpp"

namespace Slic3r {

class Layer;

inline double support_span(const PrintObjectConfig &config)
{
    if (!config.support_strips.value || !config.enable_support.value || !is_auto(config.support_type.value) ||
        config.support_on_build_plate_only.value || config.support_critical_regions_only.value || config.support_top_z_distance.value == 0. ||
        config.support_style.value == smsNative)
        return 0.;
    return config.max_bridge_length.value > 0. ? config.max_bridge_length.value : 10.;
}

Polygons gaps_between_strips(const Layer &layer, double span);
bool     is_support_strip(const ExPolygon &area);

}
