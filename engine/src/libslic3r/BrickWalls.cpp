#include "BrickWalls.hpp"

#include "AABBTreeLines.hpp"
#include "ExtrusionEntity.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Layer.hpp"
#include "Line.hpp"
#include "Nonplanar/BeadModel.hpp"
#include "Nonplanar/ConformalShells.hpp"
#include "Point.hpp"
#include "Polyline.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Slicing.hpp"
#include "format.hpp"
#include "libslic3r.h"

#include <boost/log/trivial.hpp>

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <typeinfo>
#include <utility>
#include <vector>

namespace Slic3r {

namespace {

constexpr double SampleStep  = 1.;
constexpr double Reach       = 0.15;
constexpr double RampSlope   = 0.025;
constexpr double MinRun      = 5.;
constexpr double MaxLeftover = 1.;
constexpr double NozzleTip   = 0.35;
constexpr int    SameWall    = 8;
constexpr double PatchClear  = 1.;
constexpr double TallestBead = 0.6;
constexpr double Flat        = 1e-4;

struct Link
{
    int   wall = -1;
    int   at   = 0;
    float t    = 0.f;
};

struct Sample
{
    Vec2d  p;
    size_t path;
    bool   corner;
    bool   free  = false;
    bool   laid  = false;
    double raise = 0.;
    Link   below, above;
};

struct Wall
{
    ExtrusionEntityCollection *owner;
    ExtrusionLoop             *loop;
    std::vector<Sample>        samples;

    size_t next(size_t i) const { return i + 1 == samples.size() ? 0 : i + 1; }
    size_t prev(size_t i) const { return i == 0 ? samples.size() - 1 : i - 1; }
    double span(size_t i) const { return (samples[next(i)].p - samples[i].p).norm(); }
};

struct Course
{
    std::vector<Wall>                   walls;
    std::vector<std::pair<int, int>>    refs;
    std::vector<std::array<int, 4>>     close;
    AABBTreeLines::LinesDistancer<Line> tree;

    void index()
    {
        Lines lines;
        for (size_t w = 0; w < walls.size(); ++w)
            for (size_t i = 0; i < walls[w].samples.size(); ++i) {
                lines.emplace_back(Point::new_scale(walls[w].samples[i].p), Point::new_scale(walls[w].samples[walls[w].next(i)].p));
                refs.emplace_back(int(w), int(i));
            }
        tree = AABBTreeLines::LinesDistancer<Line>(std::move(lines));
    }

    Link find(const Vec2d &p, double reach) const
    {
        if (refs.empty())
            return {};
        const auto [distance, line, foot] = tree.distance_from_lines_extra<false>(Point::new_scale(p));
        if (line >= refs.size() || distance > scale_(reach))
            return {};
        const Line  &l      = tree.get_line(line);
        const double length = l.length();
        return { refs[line].first, refs[line].second, length > 0. ? float(std::clamp((foot - l.a.cast<double>()).norm() / length, 0., 1.)) : 0.f };
    }

    double raise(const Link &link) const
    {
        if (link.wall < 0)
            return 0.;
        const Wall &wall = walls[link.wall];
        return lerp(wall.samples[link.at].raise, wall.samples[wall.next(link.at)].raise, double(link.t));
    }
};

struct Stack
{
    PrintObject                       &object;
    size_t                             region_id;
    double                             flow;
    double                             min_height, max_height;
    std::vector<char>                  open;
    std::vector<std::array<Course, 2>> courses;

    double height(size_t k) const { return object.layers()[k]->height; }
};

bool plain(const ExtrusionPath &path)
{
    return typeid(path) == typeid(ExtrusionPath) && !path.z_contoured && !path.nonplanar_source && !path.is_force_no_extrusion() &&
           !path.wave_overhang && !path.wave_overhang_floor && !path.wave_overhang_perimeter && !path.wave_overhang_floor_perimeter;
}

void collect(ExtrusionEntityCollection &owner, std::array<Course, 2> &out)
{
    for (ExtrusionEntity *ee : owner.entities) {
        if (auto *nested = dynamic_cast<ExtrusionEntityCollection *>(ee)) {
            collect(*nested, out);
            continue;
        }
        if (typeid(*ee) != typeid(ExtrusionLoop) || ee->inset_idx < 1)
            continue;
        auto *loop = static_cast<ExtrusionLoop *>(ee);
        if (!std::all_of(loop->paths.begin(), loop->paths.end(), plain))
            continue;
        Wall wall{ &owner, loop, {} };
        for (size_t p = 0; p < loop->paths.size(); ++p) {
            const Points3 &pts = loop->paths[p].polyline.points;
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const Vec2d  a = unscale(pts[i].to_point()), b = unscale(pts[i + 1].to_point());
                const double length = (b - a).norm();
                if (length < EPSILON)
                    continue;
                const int n = std::max(1, int(std::ceil(length / SampleStep)));
                for (int j = 0; j < n; ++j)
                    wall.samples.push_back(Sample{ a + (b - a) * (double(j) / n), p, j == 0 });
            }
        }
        if (wall.samples.size() < 3)
            continue;
        for (size_t i = 0; i < wall.samples.size(); ++i)
            for (size_t p : { wall.samples[i].path, wall.samples[wall.prev(i)].path })
                wall.samples[i].free = loop->paths[p].role() == erPerimeter && loop->paths[p].mm3_per_mm > 0. &&
                                       (p == wall.samples[i].path || wall.samples[i].free);
        out[loop->inset_idx % 2].walls.emplace_back(std::move(wall));
    }
}

double reach_of(const Wall &wall, size_t i) { return Reach * double(wall.loop->paths[wall.samples[i].path].width); }

template<class Fn> void each_layer(const Stack &stack, Fn &&fn)
{
    tbb::parallel_for(tbb::blocked_range<size_t>(0, stack.courses.size()), [&fn](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k)
            fn(k);
    });
}

void limit_ramps(Wall &wall)
{
    std::vector<Sample> &s = wall.samples;
    for (int lap = 0; lap < 2; ++lap)
        for (size_t i = 0; i < s.size(); ++i)
            s[wall.next(i)].raise = std::min(s[wall.next(i)].raise, s[i].raise + RampSlope * wall.span(i));
    for (int lap = 0; lap < 2; ++lap)
        for (size_t i = s.size(); i-- > 0;)
            s[i].raise = std::min(s[i].raise, s[wall.next(i)].raise + RampSlope * wall.span(i));
}

void find_close(Course &course)
{
    for (size_t w = 0; w < course.walls.size(); ++w) {
        const Wall &wall = course.walls[w];
        for (size_t i = 0; i < wall.samples.size(); ++i) {
            const double radius = NozzleTip + 0.5 * double(wall.loop->paths[wall.samples[i].path].width);
            for (size_t line : course.tree.all_lines_in_radius(Point::new_scale(wall.samples[i].p), scale_(radius))) {
                const auto [v, j] = course.refs[line];
                const int apart   = std::abs(int(i) - j);
                if (v != int(w) || std::min(apart, int(wall.samples.size()) - apart) > SameWall)
                    for (int end : { j, int(course.walls[v].next(j)) })
                        course.close.push_back({ int(w), int(i), v, end });
            }
        }
    }
}

void settle(Course &course)
{
    for (int lap = 0; lap < 2; ++lap) {
        for (const auto &[w, i, v, j] : course.close) {
            Sample      &a     = course.walls[w].samples[i];
            Sample      &b     = course.walls[v].samples[j];
            const double limit = std::min(a.raise, b.raise) + RampSlope * (a.p - b.p).norm();
            a.raise            = std::min(a.raise, limit);
            b.raise            = std::min(b.raise, limit);
        }
        for (Wall &wall : course.walls)
            limit_ramps(wall);
    }
}

ExtrusionPath brick_piece(const ExtrusionPath &path, Points3 &&points, double height, double mm3_per_mm, double flow)
{
    ExtrusionPath piece(Polyline3(std::move(points)), path);
    piece.height     = float(height);
    piece.width      = float(mm3_per_mm / height + height * (1. - 0.25 * PI));
    piece.mm3_per_mm = mm3_per_mm * flow;
    return piece;
}

Point3 at_height(const Sample &s) { return { scaled<coord_t>(s.p.x()), scaled<coord_t>(s.p.y()), scaled<coord_t>(s.raise) }; }

size_t raise_courses(Stack &stack)
{
    std::vector<std::array<Course, 2>> &courses = stack.courses;
    const size_t                        layers  = courses.size();
    each_layer(stack, [&](size_t k) {
        for (Wall &wall : courses[k][1].walls)
            for (size_t i = 0; i < wall.samples.size(); ++i) {
                Sample &s = wall.samples[i];
                if (k > 0)
                    s.below = courses[k - 1][1].find(s.p, reach_of(wall, i));
                if (k + 1 < layers)
                    s.above = courses[k + 1][1].find(s.p, reach_of(wall, i));
                if (k > 0 && s.free && s.above.wall >= 0 && stack.open[k] && stack.open[k + 1])
                    s.raise = 0.5 * std::min(stack.height(k), stack.height(k + 1));
            }
        find_close(courses[k][1]);
    });
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t k = 1; k < layers; ++k) {
            for (Wall &wall : courses[k][1].walls)
                for (Sample &s : wall.samples)
                    s.raise = std::clamp(courses[k - 1][1].raise(s.below) + stack.max_height - stack.height(k), 0., s.raise);
            settle(courses[k][1]);
        }
        for (size_t k = layers - 1; k-- > 1;) {
            for (Wall &wall : courses[k][1].walls)
                for (Sample &s : wall.samples)
                    s.raise = std::clamp(courses[k + 1][1].raise(s.above) + stack.height(k + 1) - stack.min_height, 0., s.raise);
            settle(courses[k][1]);
        }
    }

    std::atomic<size_t> raised{ 0 };
    each_layer(stack, [&](size_t k) {
        for (Wall &wall : courses[k][1].walls) {
            const std::vector<Sample> &s = wall.samples;
            std::vector<double>        under(s.size(), 0.);
            double                     top = 0., low = 0.;
            for (size_t i = 0; i < s.size(); ++i) {
                under[i] = k > 0 ? courses[k - 1][1].raise(s[i].below) : 0.;
                top      = std::max(top, s[i].raise);
                low      = std::max(low, under[i]);
            }
            if (top < Flat && low < Flat)
                continue;
            const double   h = stack.height(k);
            ExtrusionPaths out;
            for (size_t i = 0; i < s.size();) {
                const ExtrusionPath &path   = wall.loop->paths[s[i].path];
                auto                 rise   = [&](size_t j) { return 0.5 * (s[j].raise + s[wall.next(j)].raise - under[j] - under[wall.next(j)]); };
                const double         height = h + rise(i);
                Points3              points{ at_height(s[i]) };
                size_t               j = i;
                for (; j < s.size() && s[j].path == s[i].path && std::abs(h + rise(j) - height) < 10. * Flat; ++j) {
                    const size_t e = wall.next(j);
                    const bool   last = j + 1 == s.size() || s[e].path != s[i].path || std::abs(h + rise(e) - height) >= 10. * Flat;
                    if (last || s[e].corner || std::abs(s[e].raise - s[j].raise) > Flat || std::abs(s[wall.next(e)].raise - s[e].raise) > Flat)
                        points.emplace_back(at_height(s[e]));
                }
                const bool changed = std::abs(height - h) > Flat || s[i].raise > Flat;
                out.emplace_back(changed ? brick_piece(path, std::move(points), height, path.mm3_per_mm * height / h, stack.flow) :
                                           ExtrusionPath(Polyline3(std::move(points)), path));
                out.back().z_contoured  = top >= Flat;
                out.back().contour_base = 1.f;
                i = j;
            }
            wall.loop->paths = std::move(out);
            wall.loop->brick = true;
            if (top >= Flat) {
                wall.loop->brick_raise        = float(top);
                wall.loop->print_after_infill = true;
                ++raised;
            }
        }
    });
    return raised;
}

void keep_runs(Wall &wall, bool value, double min_length)
{
    std::vector<Sample> &s     = wall.samples;
    size_t               start = s.size();
    for (size_t i = 0; i < s.size() && start == s.size(); ++i)
        if (s[i].laid != value)
            start = i;
    if (start == s.size())
        return;
    for (size_t n = 0; n < s.size();) {
        const size_t first = (start + n) % s.size();
        if (s[first].laid != value) {
            ++n;
            continue;
        }
        size_t count  = 0;
        double length = 0.;
        while (count < s.size() && s[(first + count) % s.size()].laid == value)
            length += wall.span((first + count++) % s.size());
        if (length < min_length)
            for (size_t i = 0; i < count; ++i)
                s[(first + i) % s.size()].laid = !value;
        n += count;
    }
}

std::vector<ExtrusionEntity *> remaining(const Wall &wall)
{
    const std::vector<Sample>     &s = wall.samples;
    std::vector<ExtrusionEntity *> out;
    size_t                         start = 0;
    while (start < s.size() && !s[start].laid)
        ++start;
    for (size_t n = 0; n < s.size();) {
        size_t i = (start + n) % s.size();
        if (s[i].laid) {
            ++n;
            continue;
        }
        ExtrusionPaths paths;
        for (; n < s.size() && !s[i].laid; ++n, i = wall.next(i)) {
            const size_t e = wall.next(i);
            if (paths.empty() || s[wall.prev(i)].path != s[i].path)
                paths.emplace_back(Polyline3(Points3{ at_height(s[i]) }), wall.loop->paths[s[i].path]);
            Points3 &points = paths.back().polyline.points;
            if (points.size() > 1 && !s[i].corner)
                points.pop_back();
            points.emplace_back(at_height(s[e]));
        }
        auto *piece      = new ExtrusionMultiPath(std::move(paths));
        piece->inset_idx = wall.loop->inset_idx;
        out.emplace_back(piece);
    }
    return out;
}

size_t double_courses(Stack &stack)
{
    std::vector<std::array<Course, 2>> &courses = stack.courses;
    auto closing = [&](size_t k) -> Course & { return courses[k][k % 2]; };
    auto waiting = [&](size_t k) -> Course & { return courses[k][(k + 1) % 2]; };
    auto fits    = [&](size_t k) {
        return k >= 2 && stack.open[k] && stack.open[k - 1] && stack.height(k) + stack.height(k - 1) <= stack.max_height + EPSILON;
    };
    auto covers = [](const Course &course, const Link &link) { return link.wall >= 0 && course.walls[link.wall].samples[link.at].laid; };

    each_layer(stack, [&](size_t k) {
        if (!fits(k))
            return;
        for (Wall &wall : closing(k).walls) {
            for (size_t i = 0; i < wall.samples.size(); ++i) {
                Sample &s = wall.samples[i];
                s.below   = waiting(k - 1).find(s.p, reach_of(wall, i));
                s.laid    = s.free && wall.samples[wall.next(i)].free && s.below.wall >= 0 && waiting(k - 1).walls[s.below.wall].samples[s.below.at].free;
            }
            keep_runs(wall, false, MaxLeftover);
            keep_runs(wall, true, MinRun);
        }
        for (Wall &wall : waiting(k - 1).walls) {
            for (size_t i = 0; i < wall.samples.size(); ++i) {
                Sample     &s    = wall.samples[i];
                const Vec2d half = 0.5 * (s.p + wall.samples[wall.next(i)].p);
                s.above          = closing(k).find(half, reach_of(wall, i));
                s.laid           = covers(closing(k), s.above);
            }
            keep_runs(wall, false, MaxLeftover);
            keep_runs(wall, true, MinRun);
        }
        for (Wall &wall : closing(k).walls)
            for (size_t i = 0; i < wall.samples.size(); ++i) {
                Sample     &s    = wall.samples[i];
                const Vec2d half = 0.5 * (s.p + wall.samples[wall.next(i)].p);
                s.below          = waiting(k - 1).find(half, 2. * reach_of(wall, i));
                s.laid           = covers(waiting(k - 1), s.below);
            }
    });

    std::atomic<size_t> doubled{ 0 };
    each_layer(stack, [&](size_t k) {
        if (fits(k))
            for (Wall &wall : closing(k).walls) {
                const std::vector<Sample> &s = wall.samples;
                if (std::none_of(s.begin(), s.end(), [](const Sample &x) { return x.laid; }))
                    continue;
                auto below = [&](size_t i) -> const ExtrusionPath * {
                    if (!s[i].laid)
                        return nullptr;
                    const Wall &under = waiting(k - 1).walls[s[i].below.wall];
                    return &under.loop->paths[under.samples[s[i].below.at].path];
                };
                ExtrusionPaths out;
                for (size_t i = 0; i < s.size();) {
                    const ExtrusionPath &path  = wall.loop->paths[s[i].path];
                    const ExtrusionPath *under = below(i);
                    Points3              points{ at_height(s[i]) };
                    size_t               j = i;
                    for (; j < s.size() && s[j].path == s[i].path && below(j) == under; ++j) {
                        const size_t e = wall.next(j);
                        if (j + 1 == s.size() || s[e].corner || s[e].path != s[i].path || below(e) != under)
                            points.emplace_back(at_height(s[e]));
                    }
                    out.emplace_back(under != nullptr ?
                                         brick_piece(path, std::move(points), stack.height(k) + stack.height(k - 1), path.mm3_per_mm + under->mm3_per_mm, stack.flow) :
                                         ExtrusionPath(Polyline3(std::move(points)), path));
                    i = j;
                }
                wall.loop->paths = std::move(out);
                wall.loop->brick = true;
                ++doubled;
            }
    });
    each_layer(stack, [&](size_t k) {
        std::map<ExtrusionEntityCollection *, std::map<ExtrusionEntity *, std::vector<ExtrusionEntity *>>> swaps;
        for (const Wall &wall : waiting(k).walls)
            if (std::any_of(wall.samples.begin(), wall.samples.end(), [](const Sample &x) { return x.laid; }))
                swaps[wall.owner][wall.loop] = remaining(wall);
        for (auto &[owner, pieces] : swaps) {
            ExtrusionEntitiesPtr entities;
            for (ExtrusionEntity *ee : owner->entities)
                if (const auto it = pieces.find(ee); it == pieces.end())
                    entities.emplace_back(ee);
                else {
                    append(entities, it->second);
                    delete ee;
                }
            owner->entities = std::move(entities);
        }
    });
    return doubled;
}

} // namespace

bool brick_walls_enabled(const PrintObject &object)
{
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id)
        if (object.printing_region(region_id).config().brick_walls.value != BrickWalls::None)
            return true;
    return false;
}

BrickReport lay_brick_walls(PrintObject &object)
{
    const PrintConfig &print = object.print()->config();
    if (!brick_walls_enabled(object) || object.brick_walls_laid() || object.layers().size() < 3 || print.spiral_mode.value || print.belt_printer.value)
        return {};
    object.set_brick_walls_laid(true);

    double ceiling = std::numeric_limits<double>::max();
    for (const Nonplanar::ConformalPatch &patch : object.conformal().patches)
        ceiling = std::min(ceiling, patch.z_min - PatchClear);
    for (const NonplanarSurface &surface : object.nonplanar_surfaces())
        ceiling = std::min(ceiling, double(surface.stats.min.z) - PatchClear);

    BrickReport report;
    for (size_t region_id = 0; region_id < object.num_printing_regions(); ++region_id) {
        const PrintRegionConfig &config = object.printing_region(region_id).config();
        const BrickWalls         style  = config.brick_walls.value;
        if (style == BrickWalls::None)
            continue;
        if (style == BrickWalls::HalfLayer && object.print()->extruders().size() > 1) {
            report.skipped = "half-layer brick walls need a print with one filament, so its walls print normally";
            continue;
        }
        const SlicingParameters &slicing = object.slicing_parameters();
        const double nozzle  = print.nozzle_diameter.get_at(std::max(1u, object.printing_region(region_id).extruder(frPerimeter)) - 1);
        const double ramp    = style == BrickWalls::HalfLayer ? 1.2 * object.config().layer_height.value : 0.;
        const double tallest = std::min(slicing.max_layer_height, std::max(TallestBead * nozzle, ramp));
        Stack stack{ object, region_id, 0.01 * config.brick_wall_flow.value, slicing.min_layer_height, tallest, {}, {} };
        stack.open.resize(object.layers().size());
        stack.courses.resize(object.layers().size());
        each_layer(stack, [&](size_t k) {
            Layer       &layer  = *object.layers()[k];
            LayerRegion *region = layer.get_region(int(region_id));
            if (region == nullptr)
                return;
            const ExtrusionEntitiesPtr &fills = region->fills.entities;
            stack.open[k]       = layer.print_z <= ceiling &&
                            (style != BrickWalls::HalfLayer || std::none_of(fills.begin(), fills.end(), [](const ExtrusionEntity *ee) { return ee->role() == erIroning; }));
            collect(region->perimeters, stack.courses[k]);
            for (Course &course : stack.courses[k])
                course.index();
        });
        const size_t laid = style == BrickWalls::HalfLayer ? raise_courses(stack) : double_courses(stack);
        BOOST_LOG_TRIVIAL(info) << "Brick walls: " << object.model_object()->name << " staggered " << laid << " walls";
        const bool   curved = ceiling < object.layers().back()->print_z;
        if (curved && laid > 0)
            report.limited = format("brick walls stop at %1$.1f mm, below its lowest curved top surface", std::max(0., ceiling));
        if (laid > 0 || config.wall_loops.value < 2)
            continue;
        if (style == BrickWalls::DoubleHeight && 2. * object.config().layer_height.value > tallest + EPSILON)
            report.skipped = format("double-height walls need two layers within %1% mm on this nozzle, and two %2% mm layers are taller, so its walls print normally",
                         tallest, object.config().layer_height.value);
        else if (const double h = object.config().layer_height.value;
                 style == BrickWalls::HalfLayer && std::min(h - slicing.min_layer_height, slicing.max_layer_height - h) < EPSILON)
            report.skipped = format("%1% mm layers leave no room to raise walls within this printer's %2% to %3% mm layer heights, so its walls print normally", h,
                         slicing.min_layer_height, slicing.max_layer_height);
        else if (curved)
            report.skipped = "its curved top surfaces start too low for brick walls, so its walls print normally";
    }
    return report;
}

} // namespace Slic3r
