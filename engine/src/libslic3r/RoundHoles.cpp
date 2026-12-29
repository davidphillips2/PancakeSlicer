#include "RoundHoles.hpp"

#include "Geometry.hpp"
#include "Geometry/Circle.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "TriangleMesh.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Slic3r {

static void find_round_holes(const ModelVolume &volume, const Transform3d &trafo, std::vector<RoundHole> &found)
{
    indexed_triangle_set its = volume.mesh().its;
    its_transform(its, trafo * volume.get_matrix(), true);
    const std::vector<Vec3f>   normals   = its_face_normals(its);
    const std::vector<Vec3i32> neighbors = its_face_neighbors_par(its);
    const double               hollow    = volume.is_negative_volume() ? -1. : 1.;
    std::vector<char>          used(its.indices.size(), 0);
    const auto corner = [&](int facet, int k) -> Vec3d { return its.vertices[its.indices[facet][k]].cast<double>(); };
    const auto wraps  = [&](int a, int b, const Vec3d &axis) {
        const Vec3d na = normals[a].cast<double>(), nb = normals[b].cast<double>();
        if (used[b] || std::abs(nb.dot(axis)) > 0.02 || na.dot(nb) < std::cos(Geometry::deg2rad(50.)))
            return false;
        for (int k = 0; k < 3; ++k)
            if (hollow * na.dot(corner(b, k) - corner(a, 0)) < -0.001)
                return false;
        return true;
    };
    for (int seed = 0; seed < int(its.indices.size()); ++seed)
        for (int side = 0; side < 3 && !used[seed]; ++side) {
            const int   next = neighbors[seed][side];
            const Vec3d edge = corner(seed, (side + 1) % 3) - corner(seed, side);
            if (next < 0 || edge.norm() < 0.3 || normals[seed].dot(normals[next]) > 0.9999f || !wraps(seed, next, edge.normalized()))
                continue;
            const Vec3d      axis = edge.normalized();
            std::vector<int> wall{ seed };
            used[seed] = 1;
            for (size_t i = 0; i < wall.size(); ++i)
                for (int k = 0; k < 3; ++k)
                    if (const int n = neighbors[wall[i]][k]; n >= 0 && wraps(wall[i], n, axis)) {
                        used[n] = 1;
                        wall.emplace_back(n);
                    }
            const Vec3d u = axis.unitOrthogonal(), v = axis.cross(u);
            Vec2ds      rim;
            double      lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
            for (int facet : wall)
                for (int k = 0; k < 3; ++k) {
                    const Vec3d p = corner(facet, k);
                    rim.emplace_back(p.dot(u), p.dot(v));
                    lo = std::min(lo, p.dot(axis));
                    hi = std::max(hi, p.dot(axis));
                }
            const Geometry::Circled circle = Geometry::circle_taubin_newton(rim);
            std::vector<double>     angles;
            bool                    round = circle.radius > 0.75 && circle.radius < 6.;
            for (const Vec2d &p : rim) {
                const Vec2d d = p - circle.center;
                round &= std::abs(d.norm() - circle.radius) < 0.03;
                angles.emplace_back(std::atan2(d.y(), d.x()));
            }
            std::sort(angles.begin(), angles.end());
            for (size_t i = 0; i < angles.size(); ++i)
                round &= (i + 1 < angles.size() ? angles[i + 1] : angles.front() + 2. * PI) - angles[i] < 0.5 * PI;
            if (round)
                found.push_back({ u * circle.center.x() + v * circle.center.y() + axis * lo, u * circle.center.x() + v * circle.center.y() + axis * hi, circle.radius });
            else
                for (int facet : wall)
                    used[facet] = facet == seed || wall.size() > 8;
        }
}

std::vector<RoundHole> find_round_holes(const PrintObject &object)
{
    std::vector<RoundHole> holes;
    for (const ModelVolume *volume : object.model_object()->volumes)
        if (volume->is_model_part() || volume->is_negative_volume())
            find_round_holes(*volume, object.trafo_centered(), holes);
    return holes;
}

} // namespace Slic3r
