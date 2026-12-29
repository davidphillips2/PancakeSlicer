#pragma once

#include "Polygon.hpp"

#include <string>
#include <vector>

namespace Slic3r {

class Layer;
class LayerTools;
class Print;
class PrintObject;
class SupportLayer;
class ToolOrdering;
struct GCodeProcessorResult;

unsigned int own_filament(const PrintObject &object, const Layer *layer, const SupportLayer *support_layer);
std::string  colour_bands_blocked_by(const Print &print);
bool         colour_bands_enabled(const Print &print);
bool         prints_colour_bands(const Print &print);
void         refuse_colour_band_contacts(const Print &print, const GCodeProcessorResult &result);
void         refuse_colour_bands(const Print &print, const std::string &hits);
void         keep_loaded_filament_first(const Print &print, std::vector<LayerTools> &layers);
bool         gather_colour_bands(const Print &print, ToolOrdering &ordering, const Polygon &tower);

} // namespace Slic3r
