#ifndef slic3r_FillStaggered_hpp_
#define slic3r_FillStaggered_hpp_

#include "FillRectilinear.hpp"

#include <memory>
#include <optional>

namespace Slic3r {

class Layer;
class StaggeredHeights;

class FillStaggered : public FillTriangles
{
public:
    const Layer          *layer = nullptr;
    std::optional<double> ceiling;

    Fill* clone() const override { return new FillStaggered(*this); }
    ~FillStaggered() override = default;
    void fill_surface_extrusion(const Surface *surface, const FillParams &params, ExtrusionEntitiesPtr &out) override;

private:
    std::shared_ptr<const StaggeredHeights> m_heights;
};

}

#endif
