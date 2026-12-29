#ifndef slic3r_ArrangeGrid_hpp_
#define slic3r_ArrangeGrid_hpp_

#include "Arrange.hpp"
#include "Polygon.hpp"

namespace Slic3r { namespace arrangement {

bool grid_arrange(ArrangePolygons &items, const ArrangePolygons &fixed, const Polygon &bed, bool rect_bed, const ArrangeParams &params);

}}

#endif
