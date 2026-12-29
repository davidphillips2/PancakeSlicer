#include "../ClipperUtils.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "FillBase.hpp"
#include "FillCornerSmoothing.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/libslic3r.h"
#include "libslic3r/Polyline.hpp"
#include "FillCrossHatch.hpp"
#include "libslic3r/Polygon.hpp"

namespace Slic3r {

static Pointfs generate_one_cycle(double progress, coordf_t period)
{
    Pointfs out;
    double  offset = progress * 1. / 8. * period;
    out.reserve(4);
    out.push_back(Vec2d(0.25 * period - offset, offset));
    out.push_back(Vec2d(0.25 * period + offset, offset));
    out.push_back(Vec2d(0.75 * period - offset, -offset));
    out.push_back(Vec2d(0.75 * period + offset, -offset));
    return out;
}

static Polylines generate_transform_pattern(double inprogress, int direction, coordf_t ingrid_size, coordf_t inwidth, coordf_t inheight)
{
    coordf_t  width     = inwidth;
    coordf_t  height    = inheight;
    coordf_t  grid_size = ingrid_size * 2;
    double    progress  = inprogress;
    Polylines out_polylines;

    Pointfs one_cycle_points = generate_one_cycle(progress, grid_size);

    Polyline one_cycle;
    one_cycle.points.reserve(one_cycle_points.size());
    for (size_t i = 0; i < one_cycle_points.size(); i++) one_cycle.points.push_back(Point(one_cycle_points[i]));

    if (direction < 0) {
        width  = height;
        height = inwidth;
    }

    Polyline  odd_poly;
    int       num_of_cycle = width / grid_size + 2;
    odd_poly.points.reserve(size_t(num_of_cycle) * one_cycle.size());

    for (size_t i = 0; i < size_t(num_of_cycle); i++) {
        const Point shift(i * grid_size, 0.0);
        for (const Point &pt : one_cycle.points)
            odd_poly.points.emplace_back(pt + shift);
    }

    int num_of_lines = height / grid_size + 2;
    out_polylines.reserve(size_t(num_of_lines) * 2);
    for (size_t i = 0; i < size_t(num_of_lines); i++) {
        Polyline poly = odd_poly;
        poly.translate(Point(0.0, grid_size * i));
        out_polylines.emplace_back(std::move(poly));
    }

    for (size_t i = 0; i < size_t(num_of_lines); i++) {
        Polyline even = odd_poly;
        even.translate(Point(-0.5 * grid_size, (i + 0.5) * grid_size));
        out_polylines.emplace_back(std::move(even));
    }

    if (direction < 0) {
        for (Polyline &poly : out_polylines) {
            for (Point &p : poly) { std::swap(p.x(), p.y()); }
        }
    }

    return out_polylines;
}

static Polylines generate_repeat_pattern(int direction, coordf_t grid_size, coordf_t inwidth, coordf_t inheight)
{
    coordf_t  width  = inwidth;
    coordf_t  height = inheight;
    Polylines out_polylines;

    if (direction < 0) {
        width  = height;
        height = inwidth;
    }

    int num_of_lines = height / grid_size + 1;
    out_polylines.reserve(num_of_lines);

    for (int i = 0; i < num_of_lines; i++) {
        Polyline poly;
        poly.points.reserve(2);
        poly.append(Point(coordf_t(0), coordf_t(grid_size * i)));
        poly.append(Point(width, coordf_t(grid_size * i)));
        out_polylines.emplace_back(std::move(poly));
    }

    if (direction < 0) {
        for (Polyline &poly : out_polylines) {
            for (Point &p : poly) { std::swap(p.x(), p.y()); }
        }
    }

    return out_polylines;
}

static Polylines generate_infill_layers(coordf_t z_height, double repeat_ratio, coordf_t grid_size, coordf_t width, coordf_t height)
{
    Polylines result;
    coordf_t  trans_layer_size  = grid_size * 0.4;
    coordf_t  repeat_layer_size = grid_size * repeat_ratio;
    z_height                    += repeat_layer_size / 2 + trans_layer_size;
    coordf_t  period            = trans_layer_size + repeat_layer_size;
    coordf_t  remains           = z_height - std::floor(z_height / period) * period;
    coordf_t  trans_z           = remains - repeat_layer_size;
    coordf_t  repeat_z          = remains;

    int phase     = fmod(z_height, period * 2) - (period - 1);
    int direction = phase <= 0 ? -1 : 1;

    if (trans_z < 0) {
        result = generate_repeat_pattern(direction, grid_size, width, height);
    }
    else {
        double progress = fmod(trans_z, trans_layer_size) / trans_layer_size;

        if (progress < 0.5)
            result = generate_transform_pattern((progress + 0.1) * 2, direction, grid_size, width, height);
        else
            result = generate_transform_pattern((1.1 - progress) * 2, -1 * direction, grid_size, width, height);
    }

    return result;
}

void FillCrossHatch ::_fill_surface_single(
    const FillParams &params, unsigned int thickness_layers, const std::pair<float, Point> &direction, ExPolygon expolygon, Polylines &polylines_out)
{
    auto infill_angle = float(this->angle);
    if (std::abs(infill_angle) >= EPSILON) expolygon.rotate(-infill_angle);

    BoundingBox bb = expolygon.contour.bounding_box();

    double density_adjusted = params.density / params.multiline;
    coord_t line_spacing = coord_t(scale_(this->spacing) / density_adjusted);

    if (params.density < 0.999) line_spacing *= 1.08;

    bb.merge(align_to_grid(bb.min, Point(line_spacing * 4, line_spacing * 4)));

    double repeat_ratio = 1.0;
    if (params.density < 0.3)
        repeat_ratio = std::clamp(1.0 - std::exp(-5 * params.density), 0.2, 1.0);

    Polylines polylines = generate_infill_layers(scale_(this->z), repeat_ratio, line_spacing, bb.size()(0), bb.size()(1));

    for (Polyline &pl : polylines) { pl.translate(bb.min); }

    smooth_polylines_corners(polylines, params.smooth_factor, scaled<double>(params.resolution));

    multiline_fill(polylines, params, spacing);

    polylines = intersection_pl(std::move(polylines), expolygon);

    if (!polylines.empty()) {
        const double minlength = scale_(0.8 * this->spacing);
        polylines.erase(std::remove_if(polylines.begin(), polylines.end(), [minlength](const Polyline &pl)
            { return pl.length() < minlength; }), polylines.end());
    }

    if (!polylines.empty()) {
        int infill_start_idx = polylines_out.size();
        chain_or_connect_infill(std::move(polylines), expolygon, polylines_out, this->spacing, params);

        if (std::abs(infill_angle) >= EPSILON) {
            for (auto it = polylines_out.begin() + infill_start_idx; it != polylines_out.end(); ++it) it->rotate(infill_angle);
        }
    }
}

}