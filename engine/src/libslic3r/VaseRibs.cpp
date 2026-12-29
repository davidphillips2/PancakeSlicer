#include "VaseRibs.hpp"

#include "ExtrusionEntity.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Nonplanar/WaveVase.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace Slic3r {

struct VaseRib
{
    double along = 0.;
    double depth = 0.;
    int    way   = 1;
    int    held  = 0;
    Vec2d  root  = Vec2d::Zero();
    Vec2d  tip   = Vec2d::Zero();
};

struct VaseWall
{
    std::vector<Vec2d>  points;
    std::vector<size_t> path;
    std::vector<double> at;
    double              length = 0.;

    explicit VaseWall(const ExtrusionLoop &loop)
    {
        for (size_t i = 0; i < loop.paths.size(); ++i)
            for (size_t j = 0; j + 1 < loop.paths[i].polyline.points.size(); ++j) {
                const Vec2d p = unscale(loop.paths[i].polyline.points[j].to_point());
                if (!points.empty() && (p - points.back()).norm() < 1e-6)
                    continue;
                points.emplace_back(p);
                path.emplace_back(i);
            }
        measure();
    }

    void measure()
    {
        at.assign(1, 0.);
        for (size_t i = 0; i < points.size(); ++i)
            at.emplace_back(at.back() + (points[(i + 1) % points.size()] - points[i]).norm());
        length = at.back();
    }

    double wrap(double s) const { s = std::fmod(s, length); return s < 0. ? s + length : s; }

    size_t segment(double s) const
    {
        return std::min(size_t(std::upper_bound(at.begin(), at.end(), s) - at.begin()) - 1, points.size() - 1);
    }

    Vec2d point(double s) const
    {
        s = wrap(s);
        const size_t i = segment(s);
        const double l = at[i + 1] - at[i];
        return points[i] + (points[(i + 1) % points.size()] - points[i]) * (l > 0. ? (s - at[i]) / l : 0.);
    }

    double distance(const Vec2d &p, double *along = nullptr) const
    {
        double best = std::numeric_limits<double>::max();
        for (size_t i = 0; i < points.size(); ++i) {
            const Vec2d  d = points[(i + 1) % points.size()] - points[i];
            const double t = std::clamp((p - points[i]).dot(d) / std::max(d.squaredNorm(), 1e-18), 0., 1.);
            const double q = (points[i] + t * d - p).squaredNorm();
            if (q < best) {
                best = q;
                if (along != nullptr)
                    *along = at[i] + t * (at[i + 1] - at[i]);
            }
        }
        return std::sqrt(best);
    }

    double across(const Vec2d &p, const Vec2d &way, bool &facing) const
    {
        double best = std::numeric_limits<double>::max();
        for (size_t i = 0; i < points.size(); ++i) {
            const Vec2d  d   = points[(i + 1) % points.size()] - points[i], r = points[i] - p;
            const double det = way.x() * d.y() - way.y() * d.x();
            if (std::abs(det) < 1e-12)
                continue;
            const double t = (r.x() * d.y() - r.y() * d.x()) / det, u = (r.x() * way.y() - r.y() * way.x()) / det;
            if (u >= 0. && u <= 1. && t > 0.05 && t < best) {
                best   = t;
                facing = std::abs(det) > 0.8 * d.norm();
            }
        }
        return best;
    }
};

static double point_to_line(const Vec2d &p, const Vec2d &a, const Vec2d &b)
{
    const Vec2d d = b - a;
    return (a + d * std::clamp((p - a).dot(d) / std::max(d.squaredNorm(), 1e-18), 0., 1.) - p).norm();
}

static double rib_gap(const VaseRib &a, const VaseRib &b)
{
    const Vec2d  u = a.tip - a.root, v = b.tip - b.root, r = b.root - a.root;
    const double det = u.x() * v.y() - u.y() * v.x();
    if (std::abs(det) > 1e-12) {
        const double t = (r.x() * v.y() - r.y() * v.x()) / det, s = (r.x() * u.y() - r.y() * u.x()) / det;
        if (t >= 0. && t <= 1. && s >= 0. && s <= 1.)
            return 0.;
    }
    return std::min({ point_to_line(a.root, b.root, b.tip), point_to_line(a.tip, b.root, b.tip),
                      point_to_line(b.root, a.root, a.tip), point_to_line(b.tip, a.root, a.tip) });
}

static ExtrusionLoop *single_wall(Layer &layer)
{
    if (layer.regions().size() != 1)
        return nullptr;
    LayerRegion             &layerm = *layer.regions().front();
    const PrintRegionConfig &config = layerm.region().config();
    if (layer.id() < size_t(config.bottom_shell_layers.value) || layer.print_z < config.bottom_shell_thickness.value - EPSILON ||
        layerm.perimeters.items_count() != 1)
        return nullptr;
    ExtrusionEntity *entity = &layerm.perimeters;
    while (auto *collection = dynamic_cast<ExtrusionEntityCollection *>(entity)) {
        if (collection->entities.size() != 1)
            return nullptr;
        entity = collection->entities.front();
    }
    return dynamic_cast<ExtrusionLoop *>(entity);
}

bool vase_ribs_enabled(const PrintObject &object)
{
    const PrintConfig &config = object.print()->config();
    if (!config.spiral_mode.value || !config.spiral_ribs.value || Nonplanar::WaveVase::requested(object))
        return false;
    for (size_t i = 0; i < object.num_printing_regions(); ++i)
        if (const FuzzySkinType fuzzy = object.printing_region(i).config().fuzzy_skin.value; fuzzy != FuzzySkinType::None && fuzzy != FuzzySkinType::Disabled_fuzzy)
            return false;
    const ModelVolumePtrs &volumes = object.model_object()->volumes;
    return std::none_of(volumes.begin(), volumes.end(), [](const ModelVolume *volume) { return volume->is_fuzzy_skin_painted(); });
}

void add_vase_ribs(PrintObject &object)
{
    constexpr double lean = 0.5, touching = 1., spread = 5., probe = 2.;

    std::vector<VaseRib> ribs;
    bool                 started = false, connected = false;
    for (Layer *layer : object.layers()) {
        ExtrusionLoop *loop = single_wall(*layer);
        const float normal = layer->regions().empty() ? 0.f : layer->regions().front()->flow(frExternalPerimeter).width();
        if (loop == nullptr || std::any_of(loop->paths.begin(), loop->paths.end(), [normal](const ExtrusionPath &path) { return path.width > 1.05f * normal; })) {
            connected = false;
            ribs.clear();
            continue;
        }
        loop->make_counter_clockwise();
        VaseWall     wall(*loop);
        const Flow   flow = layer->regions().front()->flow(frExternalPerimeter);
        const double width = flow.width(), leg = flow.spacing(), height = layer->height, full_depth = 7. * width, widest_span = 8. * full_depth;
        if (wall.points.size() < 3) {
            connected = false;
            ribs.clear();
            continue;
        }

        auto inward = [&](double along) {
            const Vec2d t = (wall.point(along + width) - wall.point(along - width)).normalized();
            return Vec2d(-t.y(), t.x());
        };
        auto longest = [&](double span, bool facing) {
            return facing && span <= widest_span ? span - leg : std::min(full_depth, 0.5 * span - leg);
        };
        auto reach = [&](double along) {
            bool         facing = false;
            const double span   = wall.across(wall.point(along), inward(along), facing);
            return longest(span, facing);
        };
        const int           probes = std::max(8, int(wall.length / probe));
        std::vector<double> share(1, 0.);
        for (int i = 0; i < probes; ++i)
            share.emplace_back(share.back() + wall.length / probes / (spread * std::max(full_depth, reach((i + 0.5) * wall.length / probes))));
        auto share_at = [&](double along) {
            const double x = wall.wrap(along) / wall.length * probes;
            const int    i = std::min(int(x), probes - 1);
            return share[i] + (x - i) * (share[i + 1] - share[i]);
        };
        auto at_share = [&](double wanted) {
            const size_t i = std::clamp<size_t>(std::upper_bound(share.begin(), share.end(), wanted) - share.begin(), 1, probes) - 1;
            return (i + (wanted - share[i]) / (share[i + 1] - share[i])) * wall.length / probes;
        };
        if (share.back() < 1.5) {
            connected = false;
            ribs.clear();
            continue;
        }

        auto place = [&](VaseRib &rib, double along, double depth) {
            rib.along = wall.wrap(along);
            rib.depth = depth;
            rib.root  = wall.point(along);
            rib.tip   = rib.root + depth * inward(along);
        };
        auto fits = [&](const VaseRib &rib, const VaseRib *below, double span, const ExPolygons *floor) {
            const Vec2d way = (rib.tip - rib.root) / rib.depth;
            for (double t = std::min(rib.depth, leg); ; t = std::min(rib.depth, t + leg)) {
                const Vec2d p = rib.root + t * way;
                if (wall.distance(p) < std::min({ 0.9 * t, 0.9 * (span - t), 1.5 * leg - 0.01 }))
                    return false;
                if (floor != nullptr && std::none_of(floor->begin(), floor->end(), [at = Point(scaled<coord_t>(p.x()), scaled<coord_t>(p.y()))](const ExPolygon &solid) { return solid.contains(at); }))
                    return false;
                if (below != nullptr && t > width) {
                    const Vec2d under = below->depth > 0. ? Vec2d((below->tip - below->root) / below->depth) : way;
                    if (point_to_line(p, below->root, below->tip + 0.5 * width * under) > 0.6 * width)
                        return false;
                }
                if (t >= rib.depth)
                    return true;
            }
        };
        auto deepest = [&](double along, double wanted, const VaseRib *below, const ExPolygons *floor = nullptr) {
            VaseRib rib;
            place(rib, along, wanted);
            if (wanted < leg)
                return rib;
            bool         facing = false;
            const double span   = wall.across(rib.root, (rib.tip - rib.root).normalized(), facing);
            for (double depth = std::min(wanted, longest(span, facing)); depth >= leg; depth -= 0.2) {
                place(rib, along, depth);
                if (fits(rib, below, span, floor))
                    return rib;
            }
            place(rib, along, 0.);
            return rib;
        };

        if (!connected) {
            Layer     *low      = layer->lower_layer;
            const bool on_solid = !started && (low == nullptr || single_wall(*low) == nullptr);
            const int  count = 2 * std::max(1, int(std::lround(0.5 * share.back())));
            ribs.assign(count, VaseRib());
            for (int i = 0; i < count; ++i) {
                const double along = at_share((i + 0.5) * share.back() / count);
                place(ribs[i], along, 0.);
                if (on_solid)
                    ribs[i] = deepest(along, widest_span, nullptr, low != nullptr ? &low->lslices : nullptr);
                for (int j = 0; j < i; ++j)
                    if (ribs[i].depth >= leg && ribs[j].depth >= leg && rib_gap(ribs[i], ribs[j]) < 2. * leg - 0.01)
                        place(ribs[i], along, 0.);
                ribs[i].way = i % 2 ? -1 : 1;
            }
            started = connected = true;
        } else {
            const std::vector<VaseRib> below = ribs;
            for (VaseRib &rib : ribs)
                wall.distance(rib.root, &rib.along);
            const size_t n    = ribs.size();
            auto         free = [&](const VaseRib &rib, size_t i) {
                for (size_t j = 0; j < n; ++j)
                    if (j != i && rib.depth >= leg && ribs[j].depth >= leg && rib_gap(rib, ribs[j]) < 2. * leg - 0.01)
                        return false;
                return true;
            };
            std::vector<char> blocked(n, 0);
            for (size_t i = 0; i < n; ++i) {
                VaseRib     &rib    = ribs[i];
                const double wanted = rib.depth + height;
                VaseRib      stay   = deepest(rib.along, wanted, &below[i]);
                while (!free(stay, i))
                    if (stay.depth - 0.2 < leg)
                        place(stay, rib.along, 0.);
                    else
                        place(stay, rib.along, stay.depth - 0.2);
                VaseRib next = stay;
                blocked[i]   = 1;
                for (double step = lean * height; step > 0.1 * lean * height; step *= 0.5) {
                    VaseRib moved = deepest(rib.along + rib.way * step, wanted, &below[i]);
                    if (moved.depth >= stay.depth - 0.3 && free(moved, i)) {
                        next       = moved;
                        blocked[i] = step < lean * height;
                        break;
                    }
                }
                next.way  = rib.way;
                next.held = rib.held;
                rib       = next;
            }
            auto middle = [](const VaseRib &rib) { return Vec2d(0.5 * (rib.root + rib.tip)); };
            auto turn   = [&](VaseRib &rib, const VaseRib *from) {
                const Vec2d in = inward(rib.along), t(in.y(), -in.x());
                rib.way  = from != nullptr ? ((middle(rib) - middle(*from)).dot(t) < 0. ? -1 : 1) : -rib.way;
                rib.held = 0;
            };
            for (size_t i = 0; i < n; ++i)
                if (blocked[i])
                    ++ribs[i].held;
                else
                    ribs[i].held = 0;
            for (size_t i = 0; i < n; ++i)
                if (ribs[i].held > int(std::ceil(touching / height))) {
                    const VaseRib *other = nullptr;
                    for (size_t j = 0; j < n; ++j)
                        if (j != i && ribs[i].depth >= leg && ribs[j].depth >= leg && rib_gap(ribs[i], ribs[j]) < 2.5 * leg) {
                            other = &ribs[j];
                            turn(ribs[j], &ribs[i]);
                        }
                    turn(ribs[i], other);
                }
            auto room_after = [&](size_t i) {
                const double from = share_at(ribs[i].along), to = share_at(ribs[(i + 1) % ribs.size()].along);
                return to >= from ? to - from : to - from + share.back();
            };
            for (size_t i = 0; i < ribs.size(); ++i)
                if (room_after(i) > 2.6) {
                    const VaseRib &a = ribs[i];
                    VaseRib        extra;
                    place(extra, a.along + 0.5 * wall.wrap(ribs[(i + 1) % ribs.size()].along - a.along), 0.);
                    extra.way = -a.way;
                    ribs.insert(ribs.begin() + i + 1, extra);
                    ++i;
                }
            while (ribs.size() > 2 && ribs.size() > 1.1 * share.back() + 1.) {
                size_t crowded = 0;
                double least   = std::numeric_limits<double>::max();
                for (size_t i = 0; i < ribs.size(); ++i)
                    if (const double room = room_after(i) + room_after((i + ribs.size() - 1) % ribs.size()); room < least) {
                        least   = room;
                        crowded = i;
                    }
                ribs.erase(ribs.begin() + crowded);
            }
        }

        std::vector<const VaseRib *> drawn;
        for (const VaseRib &rib : ribs)
            if (rib.depth >= leg)
                drawn.emplace_back(&rib);
        if (drawn.empty())
            continue;
        std::sort(drawn.begin(), drawn.end(), [](const VaseRib *a, const VaseRib *b) { return a->along < b->along; });
        size_t widest = 0;
        double most   = 0.;
        for (size_t i = 0; i < drawn.size(); ++i)
            if (const double gap = i == 0 ? drawn[0]->along + wall.length - drawn.back()->along : drawn[i]->along - drawn[i - 1]->along; gap > most) {
                most   = gap;
                widest = i;
            }
        std::rotate(drawn.begin(), drawn.begin() + widest, drawn.end());
        const double begin = drawn.front()->along - 0.5 * most;

        std::vector<std::pair<Vec2d, size_t>> line;
        auto wall_to = [&](double from, double to) {
            line.emplace_back(wall.point(from), wall.path[wall.segment(wall.wrap(from))]);
            double       s = wall.wrap(from);
            const double run = to - from;
            for (size_t i = wall.segment(s) + 1, k = 0; k < wall.points.size(); ++i, ++k) {
                const size_t j    = i % wall.points.size();
                const double done = wall.wrap(wall.at[j] - s);
                if (done >= run - 1e-4)
                    break;
                if (done > 1e-4)
                    line.emplace_back(wall.points[j], wall.path[j]);
            }
        };
        double from = begin;
        for (const VaseRib *rib : drawn) {
            const double at = begin + wall.wrap(rib->along - begin);
            wall_to(from, at - 0.25 * leg);
            const Vec2d  n = (rib->tip - rib->root) / rib->depth, t(n.y(), -n.x());
            const size_t path = wall.path[wall.segment(wall.wrap(at))];
            const double d = rib->depth, r = 0.5 * leg, neck = std::min(0.6, 0.4 * d);
            line.emplace_back(wall.point(at - 0.25 * leg), path);
            for (const auto &[in, side] : { std::pair{ neck, -r }, std::pair{ d - r, -r }, std::pair{ d - 0.293 * r, -0.707 * r }, std::pair{ d, 0. },
                                            std::pair{ d - 0.293 * r, 0.707 * r }, std::pair{ d - r, r }, std::pair{ neck, r } })
                line.emplace_back(rib->root + in * n + side * t, path);
            from = at + 0.25 * leg;
        }
        wall_to(from, begin + wall.length);
        line.emplace_back(line.front());

        ExtrusionPaths paths;
        for (size_t i = 0; i + 1 < line.size(); ++i) {
            if (paths.empty() || line[i].second != line[i - 1].second) {
                paths.emplace_back(loop->paths[line[i].second]);
                paths.back().polyline = Polyline3();
                paths.back().polyline.points.emplace_back(scaled<coord_t>(line[i].first.x()), scaled<coord_t>(line[i].first.y()));
            }
            paths.back().polyline.points.emplace_back(scaled<coord_t>(line[i + 1].first.x()), scaled<coord_t>(line[i + 1].first.y()));
        }
        loop->paths = std::move(paths);
    }
}

} // namespace Slic3r
