#include "HiddenPurge.hpp"

#include "AABBTreeLines.hpp"
#include "ClipperUtils.hpp"
#include "Color.hpp"
#include "ColourBands.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "FilamentMixer.hpp"
#include "FlushVolPredictor.hpp"
#include "GCode/ToolOrdering.hpp"
#include "Layer.hpp"
#include "Line.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Surface.hpp"
#include "VaseSlopes.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace Slic3r {

using Channels  = std::array<double, 3>;
using Distances = AABBTreeLines::LinesDistancer<Line>;

static constexpr double light_reach = 7., gap_worth = 0.15, deepest = 2.5, far_down = 5., behind_far_gap = 1.6, no_seen_change = 1., nearly_clean = 4., thinnest = 0.55, washout = 0.5, margin = 1.1;
static constexpr double smallest_purge = 100.;

struct Pigment
{
    Channels absorbs, scatters;
    double   covers;
};

static double linear(double c) { return c > 0.04045 ? std::pow((c + 0.055) / 1.055, 2.4) : c / 12.92; }
static double display(double c) { return 255. * (c > 0.0031308 ? 1.055 * std::pow(c, 1. / 2.4) - 0.055 : 12.92 * c); }

static FlushPredict::LABColor lab(const Channels &c)
{
    auto byte = [](double v) { return (unsigned char)(std::clamp(std::lround(display(v)), 0l, 255l)); };
    return FlushPredict::RGB2LAB({ byte(c[0]), byte(c[1]), byte(c[2]) });
}

static Channels solid_colour(const Channels &absorbs, const Channels &scatters)
{
    Channels out;
    for (size_t i = 0; i < 3; ++i) {
        const double a = 1. + absorbs[i] / scatters[i];
        out[i]         = a - std::sqrt(a * a - 1.);
    }
    return out;
}

static Pigment pigment(const std::string &hex)
{
    const auto [r, g, b, a] = decode_color(hex).value_or(RGBA{ 1.f, 1.f, 1.f, 1.f });
    Channels reflects{ linear(r), linear(g), linear(b) }, ratio;
    const double lightness = FlushPredict::RGB2LAB({ (unsigned char)(255.f * r), (unsigned char)(255.f * g), (unsigned char)(255.f * b) }).l;
    size_t brightest = 0;
    for (size_t i = 0; i < 3; ++i) {
        const double r = std::clamp(reflects[i], 0.015, 0.92);
        ratio[i]       = (1. - r) * (1. - r) / (2. * r);
        if (ratio[i] < ratio[brightest])
            brightest = i;
    }
    const double decay   = 4.6 / light_reach;
    const double scatter = lightness > 35. ? decay / std::sqrt(ratio[brightest] * (ratio[brightest] + 2.)) : decay / 0.127;
    Pigment out;
    for (size_t i = 0; i < 3; ++i) {
        out.scatters[i] = scatter;
        out.absorbs[i]  = ratio[i] * scatter;
    }
    out.covers = lightness > 35. ? 1. : std::min(20., 1. / std::max(0.05, lightness * lightness / (35. * 35.)));
    return out;
}

static double seen_change(const Pigment &stain, const Pigment &base, double share, double cover)
{
    Channels absorbs, scatters;
    for (size_t i = 0; i < 3; ++i) {
        absorbs[i]  = share * stain.absorbs[i] + (1. - share) * base.absorbs[i];
        scatters[i] = share * stain.scatters[i] + (1. - share) * base.scatters[i];
    }
    const Channels clean = solid_colour(base.absorbs, base.scatters);
    Channels       seen  = solid_colour(absorbs, scatters);
    if (const double depth = cover / base.covers; depth > 0.)
        for (size_t i = 0; i < 3; ++i) {
            const double a = 1. + base.absorbs[i] / base.scatters[i], b = std::sqrt(a * a - 1.), c = b / std::tanh(b * base.scatters[i] * depth);
            seen[i]        = (1. - seen[i] * (a - c)) / (a - seen[i] + c);
        }
    return FlushPredict::calc_color_distance(lab(seen), lab(clean));
}

struct Hotend
{
    double volume, leftover;
};

static Hotend hotend(const PrintConfig &config, unsigned int from)
{
    const double volume = config.nozzle_volume.values.empty() || config.nozzle_volume.is_nil(0) || config.nozzle_volume.get_at(0) <= 0. ? 110. : config.nozzle_volume.get_at(0);
    double       pulled = 0.;
    if (config.long_retractions_when_cut.get_at(from))
        pulled = config.retraction_distances_when_cut.get_at(from) * PI * 1.75 * 1.75 / 4.;
    return { volume, std::max(0., volume - pulled) };
}

static double most_seen(const Pigment &stain, const Pigment &base, double cover)
{
    double most = 0.;
    for (double share = 1.; share > 1e-4; share *= 0.8)
        most = std::max(most, seen_change(stain, base, share, cover));
    return most;
}

static double old_share(const Hotend &hotend, double pushed)
{
    return pushed <= hotend.leftover ? 1. : std::exp(-(pushed - hotend.leftover) / (washout * hotend.volume));
}

static double pushed_before(const Pigment &stain, const Pigment &base, const Hotend &hotend, double cover)
{
    double share = 1e-5;
    while (share < 1. && seen_change(stain, base, share, cover) <= no_seen_change)
        share *= 1.25;
    return share >= 1. ? 0. : hotend.leftover + washout * hotend.volume * std::log(1.25 / share);
}

struct Silhouette
{
    Distances edges;
    Points    corners;
    bool      empty = true;
    explicit Silhouette(const ExPolygons &area) : edges(to_lines(area)), corners(to_points(area)), empty(area.empty()) {}
};

class Covers
{
public:
    explicit Covers(const PrintObject &object) : m_object(object) {}

    double optical(const LayerRegion &layerm, size_t layer, const Point &inside, bool sparse, int filament, const std::vector<Pigment> &pigments)
    {
        const ExPolygons &islands = m_object.layers()[layer]->lslices;
        const auto        island  = std::find_if(islands.begin(), islands.end(), [&inside](const ExPolygon &shape) { return shape.contains(inside); });
        if (island == islands.end())
            return 0.;
        const auto [known, fresh] = m_known.try_emplace({ &layerm, size_t(island - islands.begin()), sparse, filament }, 0.);
        if (!fresh)
            return known->second;
        ExPolygons area;
        for (const Surface &surface : layerm.fill_surfaces.surfaces)
            if (surface.surface_type == (sparse ? stInternal : stInternalSolid) && island->contains(surface.expolygon.contour.points.front()))
                area.emplace_back(surface.expolygon);
        if (area.empty())
            return 0.;
        for (auto it = m_silhouettes.begin(); it != m_silhouettes.end();)
            it = it->first.first + 60 < layer ? m_silhouettes.erase(it) : std::next(it);
        const double all = this->thickness(area, layer, 0), own = this->single_filament(filament) ? all : this->thickness(area, layer, filament);
        if (all < thinnest)
            return 0.;
        return known->second = own * pigments[filament - 1].covers + std::max(0., all - own);
    }

private:
    bool single_filament(int filament) const
    {
        for (size_t i = 0; i < m_object.num_printing_regions(); ++i)
            if (m_object.printing_region(i).config().outer_wall_filament_id.value != filament)
                return false;
        return true;
    }

    const Silhouette &silhouette(size_t layer, int filament)
    {
        std::unique_ptr<Silhouette> &out = m_silhouettes[{ layer, filament }];
        if (out == nullptr) {
            const Layer &l = *m_object.layers()[layer];
            if (filament == 0)
                out = std::make_unique<Silhouette>(l.lslices);
            else {
                ExPolygons area;
                for (const LayerRegion *layerm : l.regions())
                    if (layerm->region().config().outer_wall_filament_id.value == filament)
                        append(area, to_expolygons(layerm->slices.surfaces));
                out = std::make_unique<Silhouette>(closing_ex(area, float(scale_(0.05))));
            }
        }
        return *out;
    }

    bool hollow(size_t layer, const Points &around, const Distances &edges) const
    {
        for (const LayerRegion *layerm : m_object.layers()[layer]->regions())
            for (const Surface &surface : layerm->fill_surfaces.surfaces)
                if (surface.surface_type == stInternal) {
                    if (edges.outside(surface.expolygon.contour.points.front()) < 0)
                        return true;
                    for (size_t i = 0; i < around.size(); i += std::max<size_t>(1, around.size() / 24))
                        if (surface.expolygon.contains(around[i]))
                            return true;
                }
        return false;
    }

    double thickness(const ExPolygons &area, size_t layer, int filament)
    {
        Points around;
        for (const Polygon &ring : to_polygons(area))
            append(around, ring.equally_spaced_points(scale_(0.6)));
        append(around, to_points(area));
        const Distances   edges(to_lines(area));
        const BoundingBox box  = get_extents(area);
        const double      reach = scale_(deepest);
        auto sideways = [&](size_t k) {
            const Silhouette &shape = this->silhouette(k, filament);
            if (shape.empty)
                return -1.;
            double nearest = reach;
            for (const Point &point : around) {
                if (shape.edges.outside(point) > 0)
                    return -1.;
                nearest = std::min(nearest, shape.edges.distance_from_lines<false>(point));
            }
            const BoundingBox near_box = box.inflated(coord_t(reach));
            for (const Point &corner : shape.corners)
                if (near_box.contains(corner)) {
                    if (box.contains(corner) && edges.outside(corner) < 0)
                        return -1.;
                    nearest = std::min(nearest, edges.distance_from_lines<false>(corner));
                }
            return unscale<double>(nearest);
        };
        double best = std::max(0., sideways(layer));
        const auto layers = m_object.layers();
        for (int step : { 1, -1 }) {
            double above = 0., gone = 0.;
            for (int k = int(layer) + step;; k += step) {
                const double beside = k < 0 || k >= int(layers.size()) ? -1. : sideways(size_t(k));
                if (beside < 0.) {
                    best = std::min(best, above);
                    break;
                }
                best = std::min(best, std::hypot(beside, above));
                if (above >= best)
                    break;
                const double height = layers[k]->height;
                above += height * (this->hollow(size_t(k), around, edges) ? gap_worth : 1.);
                if ((gone += height) >= far_down) {
                    best = std::min(best, std::max(above, behind_far_gap));
                    break;
                }
            }
        }
        return best;
    }

    const PrintObject                                                          &m_object;
    std::map<std::pair<size_t, int>, std::unique_ptr<Silhouette>>               m_silhouettes;
    std::map<std::tuple<const LayerRegion *, size_t, bool, int>, double>        m_known;
};

struct Plan
{
    std::map<const PrintObject *, Covers>          covers;
    std::map<std::pair<long, unsigned int>, float> purges;
};

static Plan &plan_of(const Print &print)
{
    static std::mutex                    mutex;
    static std::map<const Print *, Plan> plans;
    std::lock_guard<std::mutex>          lock(mutex);
    return plans[&print];
}

static bool ordinary(const PrintConfig &config, unsigned int filament)
{
    return !config.filament_is_support.get_at(filament) && !config.filament_soluble.get_at(filament);
}

bool hidden_purge_enabled(const Print &print)
{
    const PrintConfig &config = print.config();
    return config.print_sequence == PrintSequence::ByLayer && config.nozzle_diameter.size() == 1 && config.filament_diameter.size() > 1 &&
           !config.belt_printer && !config.spiral_mode && !has_any_mixed_filament(config.filament_is_mixed.values) &&
           (print.has_wipe_tower() || config.change_filament_gcode.value.find("flush_length") != std::string::npos) &&
           std::any_of(print.objects().begin(), print.objects().end(), [](const PrintObject *object) { return object->config().purge_inside_part.value; }) &&
           std::all_of(print.objects().begin(), print.objects().end(), [](const PrintObject *object) {
               const auto mode = object->config().nonplanar_mode.value;
               return !object->config().flush_into_objects && (mode == NonplanarMode::Off || curved_tops_mode(mode));
           });
}

const LayerTools &layer_after_swap(const Print &print, const LayerTools &swap, unsigned int to)
{
    const ToolOrdering &ordering = print.has_wipe_tower() ? print.wipe_tower_data().tool_ordering : print.tool_ordering();
    auto prints = [&print, to](const LayerTools &tools) {
        for (const PrintObject *object : print.objects())
            if (const Layer *layer = object->get_layer_at_printz(tools.print_z, EPSILON))
                for (const LayerRegion *layerm : layer->regions())
                    if (!(layerm->perimeters.empty() && layerm->fills.empty()) && tools.wall_extruder_id(layerm->region()) == to)
                        return true;
        return false;
    };
    const LayerTools *first = &swap;
    for (const LayerTools *tools = &swap; tools != &ordering.front() && !(tools - 1)->has_extruder(to);)
        if (--tools; prints(*tools))
            first = tools;
    return *first;
}

static bool see_through(const PrintObject &object)
{
    const ConfigOptionStrings &colours = object.print()->config().filament_colour;
    for (size_t i = 0; i < object.num_printing_regions(); ++i) {
        const PrintRegionConfig &region = object.printing_region(i).config();
        for (int filament : { region.outer_wall_filament_id.value, region.inner_wall_filament_id.value, region.top_surface_filament_id.value, region.bottom_surface_filament_id.value })
            if (const auto colour = filament > 0 ? decode_color(colours.get_at(filament - 1)) : std::nullopt; colour && (*colour)[3] < 0.99f)
                return true;
    }
    return false;
}

static double purge_with_tower(const Print &print, const ToolOrdering &ordering, const LayerTools &swap, unsigned int from, unsigned int to)
{
    const PrintConfig &config = print.config();
    const size_t       at     = from * config.filament_colour.values.size() + to;
    const double       table  = at < config.flush_volumes_matrix.values.size() ? config.flush_volumes_matrix.values[at] * config.flush_multiplier.get_at(0) : 0.;
    const double       tall   = std::max(0., ordering.back().print_z - 150.);
    const auto         layer  = &layer_after_swap(print, swap, to) - &ordering.front();
    double             tower  = ordering.all_extruders().size() < 3 && ordering.back().print_z <= 100. ? 44. : 48. + 0.1 * tall;
    if (print.wipe_tower_type() == WipeTowerType::Type2)
        tower = std::max(tower, config.prime_volume.value + 15.);
    const double foot = 18. * std::max(0., 6. - double(layer)) + (layer == 0 ? 1.4 * tall : 0.);
    return std::max(smallest_purge, table) + std::max(tower, config.filament_prime_volume.get_at(to)) + foot;
}

float hide_purge(const Print &print, const LayerTools &tools, unsigned int from, unsigned int to, float needed, const std::function<bool(const HiddenLines &)> &taken, std::vector<HiddenLines> &chosen)
{
    const PrintConfig &config = print.config();
    auto usable = [&config, to](unsigned int filament) {
        return ordinary(config, filament) && config.filament_type.get_at(filament) == config.filament_type.get_at(to);
    };
    if (needed <= 0.f || !usable(from) || !usable(to))
        return std::max(0.f, needed);
    if (print.has_wipe_tower() && print.wipe_tower_type() != WipeTowerType::Type2)
        needed = std::max(needed, float(smallest_purge));
    std::vector<Pigment> pigments;
    for (const std::string &colour : config.filament_colour.values)
        pigments.emplace_back(pigment(colour));
    const Hotend nozzle        = hotend(config, from);
    const bool   band          = !tools.has_extruder(to) || colour_bands_enabled(print);
    const double first_visible = needed + (print.has_wipe_tower() ? config.filament_prime_volume.get_at(to) : 0.);
    const bool   own_infill    = seen_change(pigments[from], pigments[to], old_share(nozzle, first_visible), 0.) <= nearly_clean;

    struct Candidate { double pushed, volume; HiddenLines lines; };
    std::vector<Candidate> candidates;
    for (const PrintObject *object : print.objects()) {
        if (!object->config().purge_inside_part)
            continue;
        const double copies = double(object->instances().size());
        if (const SupportLayer *support = band ? nullptr : object->get_support_layer_at_printz(tools.print_z, EPSILON);
            support != nullptr && support->id() > 0 && object->config().support_filament.value == 0 && !taken({ nullptr, object, 0 })) {
            double volume = 0.;
            for (const ExtrusionEntity *entity : support->support_fills.entities)
                if (entity->role() == erSupportMaterial || entity->role() == erSupportTransition)
                    volume += entity->total_volume();
            if (volume > 0.)
                candidates.push_back({ 0., copies * volume / margin, { nullptr, object, 0 } });
        }
        const Layer *layer = object->get_layer_at_printz(tools.print_z, EPSILON);
        if (layer == nullptr || layer->id() == 0 || meets_curved_top(*layer) || see_through(*object))
            continue;
        const auto   layers = object->layers();
        const size_t k      = size_t(std::find(layers.begin(), layers.end(), layer) - layers.begin());
        Covers      &covers = plan_of(print).covers.try_emplace(object, *object).first->second;
        for (const LayerRegion *layerm : layer->regions()) {
            const PrintRegion &region = layerm->region();
            const unsigned int walls  = tools.wall_extruder_id(region);
            if (walls == to ? region.config().wall_loops.value < 2 : band || !tools.is_extruder_order(walls, to))
                continue;
            for (const ExtrusionEntity *entity : layerm->fills.entities) {
                const auto         *infill = static_cast<const ExtrusionEntityCollection *>(entity);
                const ExtrusionRole role   = infill->role();
                const unsigned int  base   = tools.extruder(*infill, region);
                if (infill->entities.empty() || (role != erInternalInfill && role != erSolidInfill) || base >= pigments.size() || !usable(base) || (band && base != to))
                    continue;
                const double cover  = covers.optical(*layerm, k, infill->first_point(), role == erInternalInfill, int(base) + 1, pigments);
                double       pushed = base == from ? 0. : pushed_before(pigments[from], pigments[base], nozzle, cover);
                if (base == to ? !own_infill : most_seen(pigments[to], pigments[base], cover) > no_seen_change)
                    pushed = needed;
                if (pushed >= needed)
                    continue;
                for (size_t copy = 0; copy < object->instances().size(); ++copy)
                    if (const HiddenLines lines{ infill, object, copy }; !taken(lines))
                        candidates.push_back({ std::ceil(pushed), infill->total_volume() / margin, lines });
            }
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) { return a.pushed < b.pushed; });
    double best = needed, flushed = 0.;
    size_t count = 0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        flushed += candidates[i].volume;
        if (const double purge = std::max({ candidates[i].pushed, needed - flushed, 0. }); purge < best - 1e-6) {
            best  = purge;
            count = i + 1;
        }
    }
    for (size_t i = 0; i < count; ++i)
        chosen.emplace_back(candidates[i].lines);
    return float(best);
}

void forget_hidden_purges(const Print &print)
{
    plan_of(print) = Plan();
}

static std::pair<long, unsigned int> swap_at(double print_z, unsigned int to) { return { std::lround(print_z * 1000.), to }; }

void plan_hidden_purges(const Print &print, ToolOrdering &ordering)
{
    if (!hidden_purge_enabled(print))
        return;
    Plan        &plan   = plan_of(print);
    unsigned int loaded = ordering.first_extruder();
    for (LayerTools &tools : ordering.layer_tools())
        for (unsigned int filament : tools.extruders)
            if (filament != loaded) {
                plan.purges[swap_at(tools.print_z, filament)] =
                    tools.wiping_extrusions().mark_wiping_extrusions(print, loaded, filament, float(purge_with_tower(print, ordering, tools, loaded, filament)));
                loaded = filament;
            }
}

std::optional<float> planned_purge(const Print &print, double print_z, unsigned int to)
{
    const Plan &plan    = plan_of(print);
    const auto  planned = plan.purges.find(swap_at(print_z, to));
    return planned == plan.purges.end() ? std::nullopt : std::optional<float>(planned->second);
}

} // namespace Slic3r
