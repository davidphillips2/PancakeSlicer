#include "TearOffBraces.hpp"

#include "ClipperUtils.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Geometry.hpp"
#include "Geometry/ConvexHull.hpp"
#include "Layer.hpp"
#include "Model.hpp"
#include "Print.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace Slic3r {

static constexpr double Stiffness = 2000.;
static constexpr double MaxGive   = 0.5;
static constexpr double TabPitch  = 4.;

using Tower = std::vector<std::pair<size_t, size_t>>;

struct Section
{
    Vec2d  centre{ Vec2d::Zero() };
    Vec2d  weak{ Vec2d::UnitX() };
    double weak_inertia{ 0. };
    double strong_inertia{ 0. };
    int    below{ -1 };
    double m0{ 0. }, m1{ 0. }, m2{ 0. };
    bool   seen{ false };

    double give(double z) const { return z * z * m0 - 2. * z * m1 + m2; }
};

static Section section_of(const ExPolygon &island)
{
    double area = 0., x = 0., y = 0., xx = 0., yy = 0., xy = 0.;
    for (const Polygon &loop : to_polygons(island))
        for (size_t i = 0; i < loop.points.size(); ++i) {
            const Vec2d  a = unscaled<double>(loop.points[i]), b = unscaled<double>(loop.points[(i + 1) % loop.points.size()]);
            const double c = cross2(a, b);
            area += c / 2.;
            x += (a.x() + b.x()) * c / 6.;
            y += (a.y() + b.y()) * c / 6.;
            xx += (a.x() * a.x() + a.x() * b.x() + b.x() * b.x()) * c / 12.;
            yy += (a.y() * a.y() + a.y() * b.y() + b.y() * b.y()) * c / 12.;
            xy += (a.x() * b.y() + 2. * a.x() * a.y() + 2. * b.x() * b.y() + b.x() * a.y()) * c / 24.;
        }
    Section s;
    if (area < 0.01)
        return s;
    s.centre = Vec2d(x, y) / area;
    xx -= area * s.centre.x() * s.centre.x();
    yy -= area * s.centre.y() * s.centre.y();
    xy -= area * s.centre.x() * s.centre.y();
    const double mean = (xx + yy) / 2., spread = std::hypot((xx - yy) / 2., xy);
    const double angle = 0.5 * std::atan2(2. * xy, xx - yy) + PI / 2.;
    s.weak           = Vec2d(std::cos(angle), std::sin(angle));
    s.weak_inertia   = std::max(mean - spread, 1e-3);
    s.strong_inertia = mean + spread;
    return s;
}

static Point to_point(const Vec2d &p)
{
    return Point(scale_(p.x()), scale_(p.y()));
}

struct Room
{
    Polygons                 beds;
    BoundingBox              own;
    std::vector<BoundingBox> others;
    double                   clearance{ 0. };

    static double distance(const BoundingBox &box, const Point &p)
    {
        const Vec2d out = (box.min - p).cwiseMax(p - box.max).cwiseMax(Point(0, 0)).cast<double>();
        return out.norm();
    }
    bool fits(const Polygon &hull) const
    {
        for (const Polygon &bed : beds)
            if (!diff_ex(offset(hull, float(scale_(1.))), Polygons{ bed }).empty())
                return false;
        for (const Point &p : hull.equally_spaced_points(scale_(1.)))
            for (const BoundingBox &other : others)
                if (distance(own, p) + std::max(scale_(0.5), clearance) > distance(other, p))
                    return false;
        return true;
    }
};

static Room room_around(const PrintObject &object)
{
    Room          room;
    const Print  &print  = *object.print();
    const Vec3d   origin = print.get_plate_origin();
    const Polygon bed    = Model::getBedPolygon();
    room.own = object.bounding_box();
    if (print.config().print_sequence == PrintSequence::ByObject)
        room.clearance = scale_(print.config().extruder_clearance_radius.value);
    BoundingBox tower;
    if (const WipeTowerData &data = print.wipe_tower_data(print.extruders(true).size()); print.has_wipe_tower() && data.depth > 0.f) {
        const PrintConfig &config = print.config();
        const size_t       plate  = size_t(print.get_plate_index());
        const Vec2d        corner(config.wipe_tower_x.get_at(plate) + origin.x(), config.wipe_tower_y.get_at(plate) + origin.y());
        Polygon            rect({ to_point(corner), to_point(corner + Vec2d(data.width, 0.)), to_point(corner + Vec2d(data.width, data.depth)),
                                  to_point(corner + Vec2d(0., data.depth)) });
        rect.rotate(Geometry::deg2rad(config.wipe_tower_rotation_angle.value), to_point(corner));
        tower = get_extents(rect).inflated(scale_(std::max(0.f, data.brim_width)));
    }
    for (const PrintObject *copy : print.objects()) {
        if (copy != &object && copy->get_shared_object() != &object)
            continue;
        for (const PrintInstance &instance : copy->instances()) {
            if (!bed.empty()) {
                room.beds.emplace_back(bed);
                room.beds.back().translate(Point(scale_(origin.x()), scale_(origin.y())) - instance.shift);
            }
            if (tower.defined) {
                BoundingBox box = tower;
                box.translate(-instance.shift);
                room.others.emplace_back(box);
            }
            for (const PrintObject *other : print.objects())
                for (const PrintInstance &neighbour : other->instances())
                    if (&neighbour != &instance) {
                        BoundingBox box = other->bounding_box();
                        box.translate(neighbour.shift - instance.shift);
                        room.others.emplace_back(box);
                    }
        }
    }
    return room;
}

struct Brace
{
    std::vector<ExPolygons> pieces;
    std::vector<ExPolygons> tabs;
    std::vector<char>       on_feet;
    size_t                  bottom{ 0 };
};

struct BraceSite
{
    Vec2d  start;
    Vec2d  ahead;
    double far;
    double face;
};

static Polygon wedge(const BraceSite &site, double reach)
{
    const Vec2d side(-site.ahead.y(), site.ahead.x()), end = site.start + (site.far + reach) * site.ahead;
    const Vec2d face = site.start + site.far * site.ahead;
    const double wide = std::max(site.face / 2., 0.75 * reach);
    return Polygon(Points{ to_point(site.start - site.face / 2. * side), to_point(face - site.face / 2. * side), to_point(end - wide * side),
                           to_point(end + wide * side), to_point(face + site.face / 2. * side), to_point(site.start + site.face / 2. * side) });
}

static ExPolygons printable(ExPolygons &&pieces, float inset)
{
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [inset](const ExPolygon &p) { return offset_ex(p, -inset).empty() || p.area() < scale_(1.) * scale_(1.); }),
                 pieces.end());
    return std::move(pieces);
}

static ExPolygons plastic_around(const Layer &layer, int own, const Point &start)
{
    ExPolygons filled;
    for (size_t i = 0; i < layer.lslices.size(); ++i) {
        ExPolygon &island = filled.emplace_back(layer.lslices[i].contour);
        if (int(i) != own)
            for (const Polygon &hole : layer.lslices[i].holes)
                if (hole.contains(start))
                    island.holes.emplace_back(hole);
    }
    return union_ex(filled);
}

static bool build_brace(const LayerPtrs &layers, const Tower &tower, const BraceSite &site, float line, Brace &brace)
{
    const size_t top    = tower.front().first;
    const double height = layers[top]->print_z;
    const auto   shape  = [&](size_t l) { return wedge(site, std::clamp(0.12 * height, 4., 15.) * (1. - 0.75 * layers[l]->print_z / height) + 0.5); };
    const auto   own    = [&](size_t l) { return ExPolygon(layers[l]->lslices[tower[top - l].second].contour); };
    const auto   around = [&](size_t l) { return plastic_around(*layers[l], top - l < tower.size() ? int(tower[top - l].second) : -1, to_point(site.start)); };
    const float  gap    = float(scale_(0.3));
    brace.pieces.assign(top + 1, {});
    brace.tabs.assign(top + 1, {});
    brace.on_feet.assign(top + 1, false);
    brace.bottom = top + 1;
    for (size_t l = top + 1; l-- > 0;) {
        ExPolygons piece = printable(diff_ex(Polygons{ shape(l) }, offset(around(l), gap)), line / 2.f);
        if (top - l < tower.size() && area(piece) < 0.95 * area(diff_ex(Polygons{ shape(l) }, offset(own(l), gap))))
            return false;
        if (piece.empty())
            break;
        brace.on_feet[l] = l > 0 && area(intersection_ex(piece, layers[l - 1]->lslices)) > scale_(1.) * scale_(1.);
        brace.pieces[l]  = std::move(piece);
        brace.bottom     = l;
    }
    if (brace.bottom + 1 >= top)
        return false;
    size_t last = top;
    if (top + 1 < layers.size() && !intersection_ex(brace.pieces[top], layers[top + 1]->lslices).empty())
        brace.pieces[last--].clear();
    double tab_z = -TabPitch;
    for (size_t l = brace.bottom; l <= last; ++l)
        if (layers[l]->print_z - tab_z > TabPitch - EPSILON || l == last) {
            tab_z = layers[l]->print_z;
            Polygons    tabs;
            const Vec2d side(-site.ahead.y(), site.ahead.x());
            const double out = std::max(0., site.face / 2. - 0.45);
            for (const double at : { -out, out })
                tabs.emplace_back(Points{ to_point(site.start + (at - 0.45) * side), to_point(site.start + (at - 0.45) * side + 200. * site.ahead),
                                          to_point(site.start + (at + 0.45) * side + 200. * site.ahead), to_point(site.start + (at + 0.45) * side) });
            const Polygons reach = top - l < tower.size() ? offset(own(l), 1.5f * gap) : Polygons{ shape(l) };
            brace.tabs[l] = diff_ex(intersection(intersection(union_(tabs), Polygons{ shape(l) }), reach), offset(around(l), -float(scale_(0.05))));
        }
    return true;
}

static void lay_brace(Layer &layer, const ExPolygons &pieces, const ExPolygons &tabs, bool on_feet)
{
    const LayerRegionPtrs &regions = layer.regions();
    const auto region = std::find_if(regions.begin(), regions.end(), [](const LayerRegion *r) { return !r->slices.empty(); });
    if (region == regions.end())
        return;
    const Flow          flow = (*region)->flow(frExternalPerimeter);
    const ExtrusionPath line(erExternalPerimeter, flow.mm3_per_mm(), flow.width(), flow.height());
    Polygons            outline = to_polygons(pieces);
    append(outline, to_polygons(tabs));
    for (const ExPolygon &piece : printable(union_ex(outline), 0.5f * float(flow.scaled_width()))) {
        ExtrusionEntityCollection loops;
        for (Polygons path = offset(piece, -0.5f * float(flow.scaled_width())); !path.empty(); path = offset(path, -float(flow.scaled_spacing()))) {
            for (const Polygon &loop : path) {
                if (!on_feet) {
                    ExtrusionPath whole = line;
                    whole.polyline      = Polyline3(loop.split_at_first_point());
                    loops.append(ExtrusionLoop(std::move(whole)));
                    continue;
                }
                const Points points = loop.equally_spaced_points(scale_(0.6));
                for (size_t i = 0; i + 2 < points.size(); i += 5) {
                    ExtrusionPath foot = line;
                    foot.polyline      = Polyline3(Polyline(Points{ points[i], points[i + 1], points[i + 2] }));
                    loops.append(foot);
                }
            }
            if (layer.id() > 0 || on_feet)
                break;
        }
        if (!loops.empty())
            (*region)->perimeters.append(std::move(loops));
    }
    append(layer.lslices, pieces);
}

bool add_tear_off_braces(PrintObject &object)
{
    LayerPtrs &layers = object.layers();
    for (Layer *layer : layers) {
        Polygons solid;
        for (const LayerRegion *region : layer->regions())
            append(solid, to_polygons(region->slices.surfaces));
        layer->lslices.erase(std::remove_if(layer->lslices.begin(), layer->lslices.end(), [&solid](const ExPolygon &island) { return intersection_ex(ExPolygons{ island }, solid).empty(); }),
                             layer->lslices.end());
    }
    std::vector<std::vector<Section>> sections(layers.size());
    for (size_t k = 0; k < layers.size(); ++k) {
        const double height = layers[k]->height, middle = layers[k]->print_z - height / 2.;
        for (const ExPolygon &island : layers[k]->lslices) {
            Section           s   = section_of(island);
            const BoundingBox box = get_extents(island);
            int               touching = 0;
            for (size_t p = 0; k > 0 && p < sections[k - 1].size(); ++p)
                if (box.overlap(get_extents(layers[k - 1]->lslices[p])) && !intersection_ex(island, layers[k - 1]->lslices[p]).empty()) {
                    ++touching;
                    s.below = int(p);
                }
            if (touching == 1) {
                const Section &below = sections[k - 1][size_t(s.below)];
                s.m0 = below.m0; s.m1 = below.m1; s.m2 = below.m2;
            } else
                s.below = -1;
            if (s.weak_inertia > 0.) {
                const double w = height / (Stiffness * s.weak_inertia);
                s.m0 += w; s.m1 += w * middle; s.m2 += w * middle * middle;
            }
            sections[k].emplace_back(s);
        }
    }

    const Room         room = room_around(object);
    bool               crowded = false;
    Polygons         taken;
    std::vector<Brace> braces;
    for (size_t k = layers.size(); k-- > 0;)
        for (size_t i = 0; i < sections[k].size(); ++i) {
            const double tip = layers[k]->print_z;
            if (sections[k][i].seen || sections[k][i].give(tip) < MaxGive)
                continue;
            Tower  chain;
            size_t key = 0;
            double worst = 0.;
            for (size_t l = k, j = i;; --l) {
                Section &s = sections[l][j];
                s.seen = true;
                const double bend = (tip - layers[l]->print_z) * (tip - layers[l]->print_z) / std::max(s.weak_inertia, 1e-3);
                if (bend > worst) { worst = bend; key = chain.size(); }
                chain.emplace_back(l, j);
                if (s.below < 0 || l == 0)
                    break;
                j = size_t(s.below);
            }
            auto at = [&](size_t c) -> const Section & { return sections[chain[c].first][chain[c].second]; };
            const Section slim = at(key);
            size_t        head = key, foot = key;
            while (head > 0 && at(head - 1).weak_inertia < 10. * slim.weak_inertia) --head;
            while (foot + 1 < chain.size() && at(foot + 1).weak_inertia < 10. * slim.weak_inertia) ++foot;
            const Tower tower(chain.begin() + head, chain.begin() + foot + 1);
            const float line = float(layers[tower.front().first]->regions().front()->flow(frExternalPerimeter).scaled_width());
            const Vec2d flat(-slim.weak.y(), slim.weak.x());
            const auto  extent = [&](const Vec2d &from, const Vec2d &towards, bool widest) {
                double found = widest ? 0. : std::numeric_limits<double>::max();
                for (const auto &[l, j] : tower) {
                    double out = 0.;
                    for (const Point &p : layers[l]->lslices[j].contour.points)
                        out = std::max(out, (unscaled<double>(p) - from).dot(towards));
                    found = widest ? std::max(found, out) : std::min(found, out);
                }
                return found;
            };
            const double       wide       = extent(slim.centre, flat, false);
            const int          count      = std::max(1, int(std::lround(2. * wide / std::clamp(0.36 * tip, 14., 45.))));
            std::vector<Vec2d> directions = { slim.weak, -slim.weak };
            if (sections[k][i].give(tip) * slim.weak_inertia / slim.strong_inertia > MaxGive)
                append(directions, std::vector<Vec2d>{ flat, -flat, (slim.weak + flat).normalized(), (slim.weak - flat).normalized(),
                                                       (flat - slim.weak).normalized(), -(slim.weak + flat).normalized() });
            for (int n = 0; n < count; ++n) {
                const Vec2d start = slim.centre + (2. * n + 1. - count) / count * wide * flat;
                Brace       best;
                Polygons    footprint;
                bool        on_part = true;
                for (const Vec2d &ahead : directions) {
                    const Vec2d side(-ahead.y(), ahead.x());
                    const double face = std::clamp(1.4 * std::min(extent(start, side, false), extent(start, -side, false)), 1., 5.);
                    Brace brace;
                    if (!on_part || !build_brace(layers, tower, { start, ahead, extent(start, ahead, true), face }, line, brace))
                        continue;
                    const bool stands_on_part = std::any_of(brace.on_feet.begin(), brace.on_feet.end(), [](char f) { return f != 0; });
                    if (!best.pieces.empty() && stands_on_part)
                        continue;
                    Points outline;
                    for (const ExPolygons &piece : brace.pieces)
                        append(outline, to_points(piece));
                    const Polygon hull = Geometry::convex_hull(std::move(outline));
                    if (!room.fits(hull) || !intersection(offset(hull, float(scale_(1.))), taken).empty())
                        continue;
                    best      = std::move(brace);
                    footprint = { hull };
                    on_part   = stands_on_part;
                }
                append(taken, footprint);
                if (best.pieces.empty())
                    crowded = true;
                else
                    braces.emplace_back(std::move(best));
            }
        }

    for (const Brace &brace : braces)
        for (size_t l = brace.bottom; l < brace.pieces.size(); ++l)
            if (!brace.pieces[l].empty())
                lay_brace(*layers[l], brace.pieces[l], brace.tabs[l], brace.on_feet[l]);
    for (Layer *layer : layers) {
        layer->lslices_bboxes.clear();
        for (const ExPolygon &island : layer->lslices)
            layer->lslices_bboxes.emplace_back(get_extents(island));
    }
    return !crowded;
}

} // namespace Slic3r
