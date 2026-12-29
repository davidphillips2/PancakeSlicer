#include "JointGaps.hpp"

#include "AABBMesh.hpp"
#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "Layer.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "TriangleMesh.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace Slic3r {

static double drawn_gap(const AABBMesh &mesh, const ExPolygon &underside, double z)
{
    ExPolygons inside = offset_ex(underside, -float(scale_(0.2)));
    if (inside.empty())
        inside = { underside };
    double least = 0.;
    for (const ExPolygon &part : inside) {
        const Points &outline = part.contour.points;
        for (size_t i = 0; i < 8; ++i) {
            const Vec2d at   = unscale(outline[i * outline.size() / 8]);
            const auto  up   = mesh.query_ray_hit(Vec3d(at.x(), at.y(), z), Vec3d::UnitZ());
            const auto  down = mesh.query_ray_hit(Vec3d(at.x(), at.y(), z), -Vec3d::UnitZ());
            if (!up.is_hit() || !down.is_hit() || up.is_inside() || down.is_inside() || std::abs(up.normal().z()) < 0.999 || std::abs(down.normal().z()) < 0.999)
                return 0.;
            const double gap = up.distance() + down.distance();
            least            = least == 0. ? gap : std::min(least, gap);
        }
    }
    return least;
}

void keep_joint_gaps(PrintObject &object)
{
    if (!object.config().keep_joint_gaps.value)
        return;
    const LayerPtrs          &layers = object.layers();
    TriangleMesh              drawn;
    std::unique_ptr<AABBMesh> mesh;
    const auto bottom = [&](size_t k) { return layers[k]->slice_z - 0.5 * layers[k]->height; };
    for (size_t k = layers.size(); k-- > 3;) {
        if (k + 2 >= layers.size())
            continue;
        ExPolygons held;
        for (const ExPolygon &island : layers[k]->lslices)
            if (!intersection_ex(ExPolygons{ island }, layers[k - 1]->lslices).empty())
                held.emplace_back(island);
        ExPolygons underside = opening_ex(diff_ex(held, layers[k - 1]->lslices), float(scale_(0.3)));
        ExPolygons cut;
        for (size_t below = k - 2; !underside.empty() && below > 0 && bottom(k) - bottom(below + 1) < 0.65; --below) {
            const double printed = bottom(k) - bottom(below + 1);
            for (const ExPolygon &part : opening_ex(intersection_ex(underside, layers[below]->lslices), float(scale_(0.3)))) {
                if (!opening_ex(diff_ex(ExPolygons{ part }, intersection_ex(layers[k + 1]->lslices, layers[k + 2]->lslices)), float(scale_(0.1))).empty())
                    continue;
                if (!mesh) {
                    drawn = object.model_object()->raw_mesh();
                    drawn.transform(object.trafo_centered(), true);
                    mesh = std::make_unique<AABBMesh>(drawn);
                }
                const double gap = drawn_gap(*mesh, part, bottom(k) - 0.5 * printed);
                if (gap > printed + 0.02 && gap < printed + layers[k]->height + EPSILON)
                    cut.emplace_back(part);
            }
            underside = diff_ex(underside, layers[below]->lslices);
        }
        if (cut.empty())
            continue;
        const ExPolygons removed = offset_ex(cut, float(scale_(0.35)));
        for (LayerRegion *layerm : layers[k]->regions()) {
            const ExPolygons hanging = diff_ex(intersection_ex(to_expolygons(layerm->slices.surfaces), removed), layers[k - 1]->lslices);
            layerm->slices.set(opening_ex(diff_ex(to_expolygons(layerm->slices.surfaces), hanging), float(scale_(0.05))), stInternal);
        }
        layers[k]->make_slices();
    }
}

} // namespace Slic3r
