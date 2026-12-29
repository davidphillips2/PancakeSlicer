#pragma once

namespace Slic3r {

class Layer;
class PrintObject;

enum class VaseEnds { Open, Level, Flat };

bool meets_curved_top(const Layer &layer);
void plan_vase_slopes(PrintObject &object);
void close_vase_slopes(PrintObject &object);
VaseEnds vase_ends(const Layer &layer);

} // namespace Slic3r
