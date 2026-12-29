#pragma once

#include "ExPolygon.hpp"

#include <cstddef>
#include <vector>

namespace Slic3r {

class Layer;
class NonplanarSurface;
class PrintObject;

struct TurnedLines
{
    float      angle;
    ExPolygons area;
};

bool shows_colours_by_lines(const PrintObject &object);
int  printed_filament(const PrintObject &object, int filament);
std::vector<size_t> regions_printed_as(const PrintObject &object);
void turn_colours_into_line_directions(PrintObject &object);
std::vector<TurnedLines> turned_lines(const Layer &layer, const NonplanarSurface &surface);
std::vector<TurnedLines> split_by_direction(const std::vector<TurnedLines> &turned, ExPolygons area, float narrowest);

} // namespace Slic3r
