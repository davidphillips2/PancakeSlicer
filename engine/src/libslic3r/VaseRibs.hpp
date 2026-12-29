#pragma once

namespace Slic3r {

class PrintObject;

bool vase_ribs_enabled(const PrintObject &object);
void add_vase_ribs(PrintObject &object);

} // namespace Slic3r
