#include "SharedWalls.hpp"

#include "AABBTreeLines.hpp"
#include "ClipperUtils.hpp"
#include "Color.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntity.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "Flow.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "libslic3r.h"

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace Slic3r {

static constexpr double shortest_mm = 0.5, shown_mm2 = 1.5, cover_mm = 1.;

static bool enabled(const PrintObject &object)
{
    return object.config().one_piece_colors && !object.config().interface_shells && !object.config().interlocking_beam && !object.print()->config().spiral_mode;
}

static int only_filament(const PrintRegionConfig &config)
{
    const int filament = config.outer_wall_filament_id.value;
    for (int other : { config.inner_wall_filament_id.value, config.sparse_infill_filament_id.value, config.internal_solid_filament_id.value,
                       config.top_surface_filament_id.value, config.bottom_surface_filament_id.value })
        if (other != filament)
            return 0;
    return filament;
}

static bool differs_only_in_filament(PrintRegionConfig a, const PrintRegionConfig &b)
{
    a.outer_wall_filament_id.value     = b.outer_wall_filament_id.value;
    a.inner_wall_filament_id.value     = b.inner_wall_filament_id.value;
    a.sparse_infill_filament_id.value  = b.sparse_infill_filament_id.value;
    a.internal_solid_filament_id.value = b.internal_solid_filament_id.value;
    a.top_surface_filament_id.value    = b.top_surface_filament_id.value;
    a.bottom_surface_filament_id.value = b.bottom_surface_filament_id.value;
    return a == b;
}

static bool can_share(const Print &print, const PrintRegion &a, const PrintRegion &b)
{
    const PrintConfig &config = print.config();
    const int fa = only_filament(a.config()), fb = only_filament(b.config());
    if (fa < 1 || fb < 1 || fa == fb || a.gradient_volume_id() != b.gradient_volume_id())
        return false;
    for (int f : { fa - 1, fb - 1 })
        if (config.filament_is_support.get_at(f) || config.filament_soluble.get_at(f))
            return false;
    if (nozzle_diameter_for_filament(config, fa, print.is_BBL_printer()) != nozzle_diameter_for_filament(config, fb, print.is_BBL_printer()))
        return false;
    return config.filament_type.get_at(fa - 1) == config.filament_type.get_at(fb - 1) && differs_only_in_filament(a.config(), b.config());
}

static double brightness(const PrintConfig &config, const PrintRegion &region)
{
    const auto colour = decode_color(config.filament_colour.get_at(only_filament(region.config()) - 1));
    return colour ? 0.3 * (*colour)[0] + 0.59 * (*colour)[1] + 0.11 * (*colour)[2] : 0.5;
}

static bool see_through(const PrintConfig &config, const PrintRegion &region)
{
    const int filament = only_filament(region.config());
    const auto colour = filament > 0 ? decode_color(config.filament_colour.get_at(filament - 1)) : std::nullopt;
    return colour && (*colour)[3] < 0.99f;
}

struct Owner
{
    LayerRegion *layerm;
    ExPolygons   area;
    BoundingBox  box;
    double       light;
};

struct Span
{
    double from, to;
    size_t owner;
    double length() const { return to - from; }
};

class ColourCutter
{
public:
    ColourCutter(std::vector<Owner> owners, ExPolygons hidden, double lap, size_t layer_id)
        : m_owners(std::move(owners)), m_hidden(std::move(hidden)), m_lap(lap), m_layer_id(layer_id)
    {
        for (const ExPolygon &area : m_hidden)
            m_hidden_boxes.emplace_back(get_extents(area));
        Lines lines;
        for (const Owner &owner : m_owners)
            append(lines, to_lines(owner.area));
        m_borders = AABBTreeLines::LinesDistancer<Line>(std::move(lines));
    }

    std::vector<Owner> &owners() { return m_owners; }

    std::vector<std::pair<size_t, ExtrusionPaths>> cut(const ExtrusionPaths &paths, bool closed, int inset)
    {
        this->flatten(paths);
        std::vector<std::pair<size_t, ExtrusionPaths>> out;
        if (m_points.size() < 2)
            return out;
        std::vector<Span> spans = this->spans();
        this->tidy(spans, closed, scale_(shortest_mm));
        if (inset > 0 && m_lap > 0. && spans.size() > 1) {
            this->lap(spans, closed, m_lap * (1 + (size_t(inset) + m_layer_id) % 2));
            this->tidy(spans, closed, scale_(shortest_mm));
        }
        if (spans.size() == 1)
            out.emplace_back(spans.front().owner, paths);
        else
            for (const Span &span : spans)
                out.emplace_back(span.owner, this->piece(paths, span));
        return out;
    }

private:
    std::vector<Owner>                     m_owners;
    ExPolygons                             m_hidden;
    std::vector<BoundingBox>               m_hidden_boxes;
    double                                 m_lap;
    AABBTreeLines::LinesDistancer<Line>    m_borders;
    size_t                                 m_layer_id;
    Points3                                m_points;
    std::vector<double>                    m_at;
    std::vector<size_t>                    m_path;

    double total() const { return m_at.back(); }

    void flatten(const ExtrusionPaths &paths)
    {
        m_points.clear();
        m_at.clear();
        m_path.clear();
        for (size_t p = 0; p < paths.size(); ++p)
            for (const Point3 &point : paths[p].polyline.points) {
                const double step = m_points.empty() ? 0. : (point.to_point() - m_points.back().to_point()).cast<double>().norm();
                if (!m_points.empty() && step == 0.)
                    continue;
                if (!m_points.empty())
                    m_path.emplace_back(p);
                m_at.emplace_back(m_at.empty() ? 0. : m_at.back() + step);
                m_points.emplace_back(point);
            }
    }

    Point3 point_at(double at) const
    {
        const size_t i = std::clamp<size_t>(std::upper_bound(m_at.begin(), m_at.end(), at) - m_at.begin(), 1, m_at.size() - 1);
        const double t = std::clamp((at - m_at[i - 1]) / (m_at[i] - m_at[i - 1]), 0., 1.);
        const Point3 &a = m_points[i - 1], &b = m_points[i];
        return Point3(coord_t(a.x() + t * (b.x() - a.x())), coord_t(a.y() + t * (b.y() - a.y())), coord_t(a.z() + t * (b.z() - a.z())));
    }

    size_t owner_at(const Point &point) const
    {
        for (size_t i = 0; i < m_owners.size(); ++i)
            if (m_owners[i].box.contains(point))
                for (const ExPolygon &area : m_owners[i].area)
                    if (area.contains(point))
                        return i;
        size_t best = 0;
        double best_d = std::numeric_limits<double>::max();
        for (size_t i = 0; i < m_owners.size(); ++i)
            for (const ExPolygon &area : m_owners[i].area)
                if (const double d = (area.point_projection(point) - point).cast<double>().squaredNorm(); d < best_d)
                    best_d = d, best = i;
        return best;
    }

    std::vector<Span> spans() const
    {
        std::vector<double> stops{ 0. };
        for (size_t i = 1; i < m_points.size(); ++i) {
            const Point a = m_points[i - 1].to_point();
            for (const auto &hit : m_borders.intersections_with_line<true>(Line(a, m_points[i].to_point())))
                if (const double at = m_at[i - 1] + (hit.first.template cast<double>() - a.cast<double>()).norm(); at > stops.back() + scale_(0.01))
                    stops.emplace_back(at);
        }
        stops.emplace_back(this->total());
        std::vector<Span> out;
        for (size_t i = 1; i < stops.size(); ++i)
            if (stops[i] > stops[i - 1])
                out.push_back({ stops[i - 1], stops[i], this->owner_at(this->point_at(0.5 * (stops[i - 1] + stops[i])).to_point()) });
        return out;
    }

    void merge(std::vector<Span> &spans, bool closed) const
    {
        std::vector<Span> out;
        for (const Span &span : spans)
            if (!out.empty() && out.back().owner == span.owner)
                out.back().to = span.to;
            else
                out.emplace_back(span);
        if (closed && out.size() > 1 && out.front().owner == out.back().owner) {
            out.back().to = out.front().to + this->total();
            out.erase(out.begin());
        }
        spans = std::move(out);
    }

    void tidy(std::vector<Span> &spans, bool closed, double shortest) const
    {
        this->merge(spans, closed);
        while (spans.size() > 1) {
            const size_t i = std::min_element(spans.begin(), spans.end(), [](const Span &a, const Span &b) { return a.length() < b.length(); }) - spans.begin();
            if (spans[i].length() >= shortest)
                break;
            const size_t n    = spans.size();
            const Span  *prev = i > 0 || closed ? &spans[(i + n - 1) % n] : nullptr;
            const Span  *next = i + 1 < n || closed ? &spans[(i + 1) % n] : nullptr;
            spans[i].owner = prev == nullptr || (next != nullptr && next->length() > prev->length()) ? next->owner : prev->owner;
            this->merge(spans, closed);
        }
    }

    bool lighter(size_t a, size_t b) const
    {
        return m_owners[a].light != m_owners[b].light ? m_owners[a].light > m_owners[b].light : a < b;
    }

    bool hidden(double from, double to) const
    {
        const double total = this->total();
        for (double t : { 0., 0.5, 1. }) {
            const double at    = std::fmod(from + t * (to - from) + total, total);
            const Point  point = this->point_at(at).to_point();
            bool         inside = false;
            for (size_t i = 0; i < m_hidden.size() && !inside; ++i)
                inside = m_hidden_boxes[i].contains(point) && m_hidden[i].contains(point);
            if (!inside)
                return false;
        }
        return true;
    }

    void lap(std::vector<Span> &spans, bool closed, double by) const
    {
        const size_t           n = spans.size();
        const std::vector<Span> old = spans;
        for (size_t i = 0; i < n; ++i) {
            const Span *prev = i > 0 || closed ? &old[(i + n - 1) % n] : nullptr;
            const Span *next = i + 1 < n || closed ? &old[(i + 1) % n] : nullptr;
            const bool  yields_front = prev != nullptr && this->lighter(prev->owner, old[i].owner);
            const bool  yields_back  = next != nullptr && this->lighter(next->owner, old[i].owner);
            const double give = std::min(by, old[i].length() / (int(yields_front) + int(yields_back) + 1e-9));
            if (yields_front && this->hidden(old[i].from, old[i].from + give)) {
                spans[i].from += give;
                spans[(i + n - 1) % n].to += give;
            }
            if (yields_back && this->hidden(old[i].to - give, old[i].to)) {
                spans[i].to -= give;
                spans[(i + 1) % n].from -= give;
            }
        }
        const size_t before = spans.size();
        spans.erase(std::remove_if(spans.begin(), spans.end(), [](const Span &span) { return span.length() < scale_(0.01); }), spans.end());
        if (spans.size() == 1 && before > 1 && closed)
            spans.front() = { 0., this->total(), spans.front().owner };
    }

    ExtrusionPaths piece(const ExtrusionPaths &paths, const Span &span) const
    {
        ExtrusionPaths out;
        const double   total = this->total();
        double         from  = span.from, to = span.to;
        if (from < 0.) from += total, to += total;
        if (from >= total) from -= total, to -= total;
        for (int turn = 0; turn < 2; ++turn) {
            const double a = std::max(from - turn * total, 0.), b = std::min(to - turn * total, total);
            if (b - a < SCALED_EPSILON)
                continue;
            size_t i = std::clamp<size_t>(std::upper_bound(m_at.begin(), m_at.end(), a) - m_at.begin(), 1, m_at.size() - 1);
            Point3 last = this->point_at(a);
            for (size_t source = size_t(-1); i < m_at.size() && m_at[i - 1] < b; ++i) {
                const Point3 next = m_at[i] <= b ? m_points[i] : this->point_at(b);
                if ((next.to_point() - last.to_point()).cast<double>().norm() < SCALED_EPSILON)
                    continue;
                if (m_path[i - 1] != source) {
                    source = m_path[i - 1];
                    ExtrusionPath path = paths[source];
                    path.polyline.points.assign(1, last);
                    path.polyline.fitting_result.clear();
                    out.emplace_back(std::move(path));
                }
                out.back().polyline.points.emplace_back(next);
                last = next;
            }
        }
        return out;
    }
};

struct Piece
{
    std::unique_ptr<ExtrusionEntity> line;
    size_t                           loop;
    BoundingBox                      box;
    Points                           points;
};

static bool beside(const Piece &a, const Piece &b, double reach)
{
    BoundingBox box = a.box;
    box.offset(reach);
    if (!box.overlap(b.box))
        return false;
    for (const Point &p : b.points)
        if (box.contains(p))
            for (size_t i = 1; i < a.points.size(); ++i)
                if (Line::distance_to_squared(p, a.points[i - 1], a.points[i]) < reach * reach)
                    return true;
    return false;
}

static void print_side_by_side(std::vector<Piece> &pieces, double reach, ExtrusionEntityCollection &out)
{
    const size_t                     n = pieces.size();
    std::vector<std::vector<size_t>> after(n);
    std::vector<size_t>              waits(n, 0);
    for (size_t a = 0; a < n; ++a)
        for (size_t b = 0; b < n; ++b)
            if (pieces[a].loop < pieces[b].loop && (beside(pieces[a], pieces[b], reach) || beside(pieces[b], pieces[a], reach))) {
                after[a].emplace_back(b);
                ++waits[b];
            }
    std::vector<char> done(n, false);
    for (size_t k = 0; k < n; ++k) {
        size_t best = n;
        bool   flip = false;
        double best_d = std::numeric_limits<double>::max();
        for (size_t i = 0; i < n; ++i) {
            if (done[i] || waits[i] > 0)
                continue;
            if (out.entities.empty()) {
                best = i;
                break;
            }
            const Point last = out.entities.back()->last_point();
            const double front = (pieces[i].line->first_point() - last).cast<double>().squaredNorm();
            const double back  = pieces[i].line->is_loop() ? front : (pieces[i].line->last_point() - last).cast<double>().squaredNorm();
            if (std::min(front, back) < best_d)
                best_d = std::min(front, back), best = i, flip = back < front;
        }
        done[best] = true;
        for (size_t b : after[best])
            --waits[b];
        if (flip)
            pieces[best].line->reverse();
        out.entities.emplace_back(pieces[best].line.release());
    }
}

static std::vector<ExtrusionPaths> connected_runs(const ExtrusionPaths &paths)
{
    std::vector<ExtrusionPaths> runs;
    for (const ExtrusionPath &path : paths) {
        if (path.polyline.points.empty())
            continue;
        if (runs.empty() || (runs.back().back().last_point() - path.first_point()).cast<double>().norm() > SCALED_EPSILON)
            runs.emplace_back();
        runs.back().emplace_back(path);
    }
    return runs;
}

static void hand_out(ExtrusionEntityCollection &from, ColourCutter &cutter, bool walls, double reach)
{
    std::vector<Owner> &owners = cutter.owners();
    for (ExtrusionEntity *island : from.entities) {
        const auto *collection = dynamic_cast<const ExtrusionEntityCollection *>(island);
        const ExtrusionEntitiesPtr      alone{ island };
        const ExtrusionEntitiesPtr     &entities = collection ? collection->entities : alone;
        std::vector<std::vector<Piece>> split(owners.size());
        for (size_t e = 0; e < entities.size(); ++e) {
            const ExtrusionEntity *entity = entities[e];
            std::vector<std::pair<size_t, ExtrusionPaths>> pieces;
            const int inset = walls ? std::max(entity->inset_idx, 0) : 0;
            if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(entity))
                pieces = cutter.cut(loop->paths, true, inset);
            else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(entity))
                for (const ExtrusionPaths &run : connected_runs(multi->paths))
                    append(pieces, cutter.cut(run, false, inset));
            else if (const auto *path = dynamic_cast<const ExtrusionPath *>(entity))
                pieces = cutter.cut(ExtrusionPaths{ *path }, false, inset);
            if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(entity); multi != nullptr && pieces.size() > 1 &&
                std::all_of(pieces.begin(), pieces.end(), [&pieces](const auto &piece) { return piece.first == pieces.front().first; }))
                pieces.resize(1);
            for (auto &[owner, paths] : pieces) {
                if (paths.empty())
                    continue;
                Piece piece;
                piece.line.reset(pieces.size() == 1 ? entity->clone() : new ExtrusionMultiPath(std::move(paths)));
                piece.line->inset_idx = entity->inset_idx;
                piece.loop            = e;
                piece.line->collect_points(piece.points);
                piece.box = BoundingBox(piece.points);
                split[owner].emplace_back(std::move(piece));
            }
        }
        for (size_t o = 0; o < owners.size(); ++o) {
            if (split[o].empty())
                continue;
            ExtrusionEntityCollection mine;
            print_side_by_side(split[o], reach, mine);
            ExtrusionEntityCollection &to = walls ? owners[o].layerm->perimeters : owners[o].layerm->thin_fills;
            if (collection) {
                mine.no_sort   = collection->no_sort;
                mine.inset_idx = collection->inset_idx;
                to.append(std::move(mine));
            } else
                to.append(std::move(mine.entities));
        }
    }
}

static bool shows_a_border(const Layer &layer, const ExPolygon &island, const std::vector<Owner> &owners, double depth)
{
    const ExPolygons inner = offset_ex(island, -float(depth));
    if (inner.empty())
        return false;
    const float near = float(scale_(0.25));
    ExPolygons  band;
    for (size_t a = 0; a < owners.size(); ++a)
        for (size_t b = a + 1; b < owners.size(); ++b)
            if (owners[a].box.overlap(owners[b].box))
                append(band, intersection_ex(offset_ex(owners[a].area, near), offset_ex(owners[b].area, near)));
    band = intersection_ex(union_ex(band), inner);
    if (band.empty())
        return false;
    const double most = shown_mm2 / SCALING_FACTOR / SCALING_FACTOR;
    for (const Layer *next : { layer.upper_layer, layer.lower_layer })
        for (const ExPolygon &shown : next == nullptr ? band : diff_ex(band, next->lslices))
            if (shown.area() > most)
                return true;
    return false;
}

void share_walls(Layer &layer, std::vector<unsigned char> &done)
{
    const Print       &print  = *layer.object()->print();
    const PrintConfig &config = print.config();
    if (layer.regions().size() < 2 || !enabled(*layer.object()))
        return;
    const LayerRegionPtrs &regions = layer.regions();
    for (size_t first = 0; first < regions.size(); ++first) {
        if (done[first] || regions[first]->slices.empty())
            continue;
        LayerRegionPtrs     group{ regions[first] };
        std::vector<size_t> ids{ first };
        for (size_t other = first + 1; other < regions.size(); ++other)
            if (!done[other] && !regions[other]->slices.empty() && can_share(print, regions[first]->region(), regions[other]->region())) {
                group.emplace_back(regions[other]);
                ids.emplace_back(other);
            }
        if (group.size() < 2)
            continue;
        bool               plain = true;
        std::vector<Owner> owners;
        ExPolygons         all;
        for (LayerRegion *layerm : group) {
            for (const Surface &surface : layerm->slices.surfaces)
                plain &= !surface.is_nonplanar() && surface.extra_perimeters == 0;
            owners.push_back({ layerm, to_expolygons(layerm->slices.surfaces), BoundingBox(), brightness(config, layerm->region()) });
            owners.back().box = get_extents(owners.back().area);
            append(all, offset_ex(owners.back().area, ClipperSafetyOffset));
        }
        for (const LayerRegion *other : regions)
            if (!other->slices.empty() && std::find(group.begin(), group.end(), other) == group.end())
                for (const LayerRegion *layerm : group)
                    plain &= !Layer::is_perimeter_compatible(print, layerm->region(), other->region());
        if (!plain)
            continue;
        all = union_ex(all);

        const Flow   outer = group.front()->flow(frExternalPerimeter), inner = group.front()->flow(frPerimeter);
        const double depth = outer.scaled_width() + std::max(0, group.front()->region().config().wall_loops.value - 1) * inner.scaled_spacing();
        SurfaceCollection shared;
        ExPolygons        apart;
        for (const ExPolygon &island : all) {
            const BoundingBox  box = get_extents(island);
            std::vector<Owner> here;
            for (const Owner &owner : owners)
                if (owner.box.overlap(box))
                    if (ExPolygons part = intersection_ex(owner.area, ExPolygons{ island }); !part.empty())
                        here.push_back({ owner.layerm, std::move(part), BoundingBox(), owner.light }), here.back().box = get_extents(here.back().area);
            if (here.size() > 1 && !shows_a_border(layer, island, here, depth))
                shared.surfaces.emplace_back(stInternal, island);
            else
                apart.emplace_back(island);
        }
        if (shared.empty())
            continue;

        for (LayerRegion *layerm : group) {
            layerm->perimeters.clear();
            layerm->fills.clear();
            layerm->thin_fills.clear();
            layerm->fill_surfaces.surfaces.clear();
            layerm->fill_no_overlap_expolygons.clear();
        }
        SurfaceCollection         fill_surfaces;
        ExPolygons                fill_no_overlap;
        LayerRegion              *maker = group.front();
        maker->make_perimeters(reach_neighbours(layer, group, shared), group, &fill_surfaces, &fill_no_overlap);
        ExtrusionEntityCollection walls = std::move(maker->perimeters), thin = std::move(maker->thin_fills);
        maker->perimeters.clear();
        maker->thin_fills.clear();
        for (size_t i = 0; i < group.size(); ++i) {
            LayerRegion *layerm = group[i];
            if (!apart.empty()) {
                SurfaceCollection own;
                own.append(intersection_ex(owners[i].area, apart), stInternal);
                if (!own.empty())
                    layerm->make_perimeters(reach_neighbours(layer, { layerm }, own), { layerm }, &layerm->fill_surfaces, &layerm->fill_no_overlap_expolygons);
            }
            if (!fill_surfaces.empty()) {
                layerm->fill_surfaces.append(intersection_ex(fill_surfaces.surfaces, owners[i].area), fill_surfaces.surfaces.front());
                append(layerm->fill_no_overlap_expolygons, intersection_ex(owners[i].area, fill_no_overlap));
            }
            layerm->fill_expolygons = to_expolygons(layerm->fill_surfaces.surfaces);
        }
        if (!fill_surfaces.empty() && maker->region().config().counterbore_hole_bridging.value != chbNone) {
            ExPolygons owned;
            for (const Owner &owner : owners)
                append(owned, owner.area);
            if (ExPolygons over_holes = diff_ex(to_expolygons(fill_surfaces.surfaces), owned, ApplySafetyOffset::Yes); !over_holes.empty()) {
                append(maker->fill_expolygons, over_holes);
                maker->fill_expolygons = union_ex(maker->fill_expolygons);
                maker->fill_surfaces.append(std::move(over_holes), fill_surfaces.surfaces.front());
            }
        }
        ExPolygons hidden;
        if (layer.upper_layer != nullptr && layer.lower_layer != nullptr)
            hidden = offset_ex(intersection_ex(layer.upper_layer->lslices, layer.lower_layer->lslices), -0.75f * outer.scaled_width());
        ColourCutter cutter(std::move(owners), std::move(hidden), double(outer.scaled_width()), layer.id());
        hand_out(walls, cutter, true, 1.5 * outer.scaled_width());
        hand_out(thin, cutter, false, 1.5 * outer.scaled_width());
        for (size_t id : ids)
            done[id] = true;
    }
}

void share_hidden_infill(PrintObject &object)
{
    const PrintConfig &config = object.print()->config();
    const size_t       count  = object.num_printing_regions();
    if (count < 2 || !enabled(object))
        return;
    std::vector<double> volume(count, 0.);
    for (const Layer *layer : object.layers())
        for (size_t r = 0; r < count; ++r)
            for (const Surface &surface : layer->get_region(int(r))->slices.surfaces)
                volume[r] += surface.area() * layer->height;
    std::vector<size_t> order(count);
    for (size_t r = 0; r < count; ++r)
        order[r] = r;
    std::stable_sort(order.begin(), order.end(), [&volume](size_t a, size_t b) { return volume[a] > volume[b]; });

    std::vector<double> light(count);
    std::vector<char>   clear(count, 0);
    for (size_t r = 0; r < count; ++r)
        clear[r] = see_through(config, object.printing_region(r));
    for (size_t r = 0; r < count; ++r)
        light[r] = only_filament(object.printing_region(r).config()) > 0 ? brightness(config, object.printing_region(r)) : 0.;

    auto buried = [&object](size_t k) {
        const LayerPtrs &layers = object.layers();
        ExPolygons       out    = layers[k]->lslices;
        for (int step : { -1, 1 }) {
            double covered = 0.;
            for (size_t j = k; covered < cover_mm - EPSILON;) {
                if (out.empty() || (step < 0 ? j == 0 : j + 1 == layers.size()))
                    return ExPolygons();
                j += step;
                covered += layers[j]->height;
                out = intersection_ex(out, layers[j]->lslices);
            }
        }
        return out;
    };

    tbb::parallel_for(tbb::blocked_range<size_t>(0, object.layers().size()), [&](const tbb::blocked_range<size_t> &range) {
        for (size_t k = range.begin(); k < range.end(); ++k) {
            Layer &layer = *object.get_layer(int(k));
            if (std::count_if(layer.regions().begin(), layer.regions().end(), [](const LayerRegion *layerm) { return !layerm->slices.empty(); }) < 2)
                continue;
            std::vector<ExPolygons>               areas(count);
            std::vector<std::vector<BoundingBox>> boxes(count);
            for (size_t r = 0; r < count; ++r) {
                areas[r] = to_expolygons(layer.get_region(int(r))->slices.surfaces);
                for (const ExPolygon &area : areas[r])
                    boxes[r].emplace_back(get_extents(area));
            }
            const auto on_island = [&](size_t r, const ExPolygons &here, const BoundingBox &box) {
                ExPolygons near;
                for (size_t i = 0; i < areas[r].size(); ++i)
                    if (box.overlap(boxes[r][i]))
                        near.emplace_back(areas[r][i]);
                return !near.empty() && !intersection_ex(here, near).empty();
            };
            for (SurfaceType type : { stInternal, stInternalSolid }) {
                const ExPolygons zone = type == stInternal ? layer.lslices : buried(k);
                for (const ExPolygon &island : zone) {
                    const ExPolygons    here{ island };
                    const BoundingBox   box = get_extents(island);
                    std::vector<size_t> present;
                    size_t              into = count;
                    for (size_t r : order) {
                        const LayerRegion *layerm = layer.get_region(int(r));
                        if (layerm->slices.empty() || !on_island(r, here, box))
                            continue;
                        present.emplace_back(r);
                        if (!layerm->perimeters.entities.empty() && (into == count || light[r] > light[into] + 0.1))
                            into = r;
                    }
                    if (into == count || present.size() < 2 || std::any_of(present.begin(), present.end(), [&clear](size_t r) { return clear[r]; }))
                        continue;
                    LayerRegion &whole = *layer.get_region(int(into));
                    ExPolygons   moved;
                    for (size_t r : present) {
                        LayerRegion &from = *layer.get_region(int(r));
                        if (r == into || !can_share(*object.print(), whole.region(), from.region()))
                            continue;
                        ExPolygons mine;
                        for (const Surface &surface : from.fill_surfaces.surfaces)
                            if (surface.surface_type == type)
                                mine.emplace_back(surface.expolygon);
                        const ExPolygons taken = opening_ex(intersection_ex(mine, here), float(scale_(0.05)));
                        if (taken.empty())
                            continue;
                        append(moved, taken);
                        append(whole.fill_no_overlap_expolygons, from.fill_no_overlap_expolygons);
                        from.fill_surfaces.remove_type(type);
                        from.fill_surfaces.append(opening_ex(diff_ex(mine, taken), float(scale_(0.05))), type);
                    }
                    if (moved.empty())
                        continue;
                    for (const Surface &surface : whole.fill_surfaces.surfaces)
                        if (surface.surface_type == type)
                            moved.emplace_back(surface.expolygon);
                    whole.fill_surfaces.remove_type(type);
                    whole.fill_surfaces.append(closing_ex(moved, float(scale_(0.02))), type);
                    whole.fill_no_overlap_expolygons = union_ex(whole.fill_no_overlap_expolygons);
                }
            }
        }
    });
}

}
