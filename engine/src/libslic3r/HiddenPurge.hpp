#pragma once

#include <functional>
#include <optional>
#include <vector>

namespace Slic3r {

class ExtrusionEntityCollection;
class LayerTools;
class Print;
class PrintObject;
class ToolOrdering;

struct HiddenLines
{
    const ExtrusionEntityCollection *infill = nullptr;
    const PrintObject               *object = nullptr;
    size_t                           copy = 0;
};

bool              hidden_purge_enabled(const Print &print);
const LayerTools &layer_after_swap(const Print &print, const LayerTools &swap, unsigned int to);
float             hide_purge(const Print &print, const LayerTools &tools, unsigned int from, unsigned int to, float needed,
                             const std::function<bool(const HiddenLines &)> &taken, std::vector<HiddenLines> &chosen);
void              forget_hidden_purges(const Print &print);
void              plan_hidden_purges(const Print &print, ToolOrdering &ordering);
std::optional<float> planned_purge(const Print &print, double print_z, unsigned int to);

} // namespace Slic3r
