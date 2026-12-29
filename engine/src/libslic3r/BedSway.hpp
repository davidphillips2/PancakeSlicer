#pragma once

#include <string>
#include <vector>

namespace Slic3r {

class PrintObject;

struct BedSway
{
    std::vector<float> lean;
    int                turn = 0;
};

double  stiffness_of_filament(const std::string &type);
BedSway bed_sway(const PrintObject &object, double stiffness, double density);

} // namespace Slic3r
