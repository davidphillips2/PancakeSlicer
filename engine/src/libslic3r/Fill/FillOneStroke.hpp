#ifndef slic3r_FillOneStroke_hpp_
#define slic3r_FillOneStroke_hpp_

#include "FillBase.hpp"

namespace Slic3r {

class FillOneStroke : public Fill
{
public:
    Fill *clone() const override { return new FillOneStroke(*this); }
    bool is_self_crossing() override { return false; }
    bool aligned_to_origin() const override { return true; }
    void fill_surface_extrusion(const Surface *surface, const FillParams &params, ExtrusionEntitiesPtr &out) override;

protected:
    void _fill_surface_single(const FillParams &params, unsigned int thickness_layers, const std::pair<float, Point> &direction,
                              ExPolygon expolygon, Polylines &polylines_out) override;
};

}

#endif
