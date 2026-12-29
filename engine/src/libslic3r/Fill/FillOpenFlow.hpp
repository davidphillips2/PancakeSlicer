#ifndef slic3r_FillOpenFlow_hpp_
#define slic3r_FillOpenFlow_hpp_

#include <utility>

#include "libslic3r/ExPolygon.hpp"
#include "FillBase.hpp"
#include "libslic3r/Polyline.hpp"

namespace Slic3r {

class Point;

class FillOpenFlow : public Fill
{
public:
    Fill *clone() const override { return new FillOpenFlow(*this); }
    ~FillOpenFlow() override {}
    bool is_self_crossing() override { return false; }
    bool aligned_to_origin() const override { return true; }

protected:
    void _fill_surface_single(
        const FillParams                &params,
        unsigned int                     thickness_layers,
        const std::pair<float, Point>   &direction,
        ExPolygon                        expolygon,
        Polylines                       &polylines_out) override;
};

}

#endif
