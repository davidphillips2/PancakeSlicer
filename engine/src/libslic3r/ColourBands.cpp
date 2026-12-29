#include "ColourBands.hpp"

#include "ClipperUtils.hpp"
#include "CustomGCode.hpp"
#include "Exception.hpp"
#include "ExPolygon.hpp"
#include "ExtrusionEntityCollection.hpp"
#include "FilamentMixer.hpp"
#include "GCode/ClearanceVerifier.hpp"
#include "GCode/GCodeProcessor.hpp"
#include "GCode/ToolOrdering.hpp"
#include "Geometry/ConvexHull.hpp"
#include "I18N.hpp"
#include "Layer.hpp"
#include "Line.hpp"
#include "Model.hpp"
#include "Nonplanar/CurvedTopsSurface.hpp"
#include "Nonplanar/HeadEnvelope.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "format.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r {

static constexpr unsigned int no_filament = 0, many_filaments = (unsigned int)(-1);

static double flat_until(const PrintObject &object)
{
    double z = std::numeric_limits<double>::max();
    if (curved_tops_mode(object.config().nonplanar_mode.value))
        for (const NonplanarSurface &surface : object.nonplanar_surfaces())
            z = object.config().raft_layers > 0 ? 0. :
                std::min(z, surface.stats.min.z - 1. - (curved_top_layers(object) + 2) * object.config().layer_height.value);
    return z;
}

static bool curved(const PrintObject &object, const Layer *layer)
{
    return layer != nullptr && (!layer->conformal_patches_before.empty() || !layer->conformal_patches_after.empty() || layer->print_z > flat_until(object));
}

unsigned int own_filament(const PrintObject &object, const Layer *layer, const SupportLayer *support_layer)
{
    std::set<unsigned int> used;
    if (curved(object, layer))
        return many_filaments;
    if (layer != nullptr)
        for (const LayerRegion *layerm : layer->regions()) {
            const PrintRegionConfig &config = layerm->region().config();
            if (!layerm->perimeters.entities.empty())
                used.insert({ (unsigned int)(config.outer_wall_filament_id.value), (unsigned int)(config.inner_wall_filament_id.value) });
            for (const ExtrusionEntity *fill : layerm->fills.entities)
                used.insert(LayerTools(0.).extruder(*static_cast<const ExtrusionEntityCollection *>(fill), layerm->region()) + 1);
        }
    if (support_layer != nullptr)
        for (const ExtrusionEntity *path : support_layer->support_fills.entities)
            used.insert((unsigned int)(path->role() == erSupportMaterialInterface ? object.config().support_interface_filament.value :
                                                                                    object.config().support_filament.value));
    used.erase(no_filament);
    return used.empty() ? no_filament : used.size() == 1 ? *used.begin() : many_filaments;
}

static bool real_head(const PrintConfig &config, Nonplanar::HeadEnvelope &head)
{
    std::string warning;
    head = Nonplanar::resolve_full_head_envelope(config, &warning);
    return warning.empty() && !head.empty() && head.id != Nonplanar::HeadLibrary::generic_conservative().id;
}

std::string colour_bands_blocked_by(const Print &print)
{
    const PrintConfig &config = print.config();
    auto any = [&print](auto test) { return std::any_of(print.objects().begin(), print.objects().end(), test); };
    Nonplanar::HeadEnvelope head;
    if (config.print_sequence != PrintSequence::ByLayer)
        return _u8L("parts are printed one after another");
    if (config.nozzle_diameter.size() != 1)
        return _u8L("this printer has several nozzles");
    if (config.belt_printer || config.spiral_mode)
        return _u8L("belt printers and vase prints cannot use it");
    if (!real_head(config, head))
        return _u8L("the shape of this printer's print head is not known");
    if (config.gcode_flavor != gcfMarlinFirmware || (head.id != "prusa-mk4-nextruder" && head.id != "prusa-core-one" && head.id != "prusa-mini"))
        return _u8L("it is not known that this printer lifts over taller parts when it pauses and resumes");
    if (any([](const PrintObject *object) { return object->config().nonplanar_mode.value != NonplanarMode::Off && !curved_tops_mode(object->config().nonplanar_mode.value); }))
        return _u8L("it only works with flat layers and curved tops");
    if (!print.model().get_curr_plate_custom_gcodes().gcodes.empty() || any([](const PrintObject *object) { return object->config().pause_for_inserts.value; }))
        return _u8L("the print has a pause, a color change or custom G-code at a layer");
    if (config.timelapse_type == TimelapseType::tlSmooth || config.enable_wrapping_detection)
        return _u8L("smooth timelapse and clumping detection need the prime tower on every layer");
    if ((config.skirt_loops > 0 && config.skirt_height > 1) || print.has_infinite_skirt())
        return _u8L("the skirt is taller than one layer");
    if (config.wipe_tower_no_sparse_layers || config.wipe_tower_sparse_layers_combination || config.wipe_tower_filament > 0)
        return _u8L("the prime tower skips layers, merges layers or has its own filament");
    if (config.toolchange_ordering != ToolChangeOrderingType::Default || config.other_layers_print_sequence_nums > 0)
        return _u8L("the order of the filaments is set by hand");
    if (has_any_mixed_filament(config.filament_is_mixed.values))
        return _u8L("a mixed color is used");
    if (print.calib_mode() != CalibMode::Calib_None)
        return _u8L("this is a calibration print");
    if (any([](const PrintObject *object) {
            return object->config().flush_into_objects || (object->config().flush_into_infill && object->num_printing_regions() > 0 &&
                                                           object->printing_region(0).config().wall_loops == 0); }))
        return _u8L("the nozzle is flushed into a part");
    return {};
}

bool colour_bands_enabled(const Print &print)
{
    return print.config().fewer_filament_changes && colour_bands_blocked_by(print).empty();
}

template<typename Layers> static bool has_bands(const Print &print, const Layers &layers)
{
    if (!colour_bands_enabled(print))
        return false;
    for (const LayerTools &layer : layers)
        for (const PrintObject *object : print.objects()) {
            const unsigned int filament = own_filament(*object, object->get_layer_at_printz(layer.print_z, EPSILON),
                                                       object->get_support_layer_at_printz(layer.print_z, EPSILON));
            if (filament != no_filament && filament != many_filaments && !layer.has_extruder(filament - 1))
                return true;
        }
    return false;
}

bool prints_colour_bands(const Print &print)
{
    return has_bands(print, print.tool_ordering());
}

void refuse_colour_bands(const Print &print, const std::string &hits)
{
    if (prints_colour_bands(print))
        throw RuntimeError(hits + " " + _u8L("Turn off Fewer filament changes or move the parts farther apart."));
}

void refuse_colour_band_contacts(const Print &print, const GCodeProcessorResult &result)
{
    if (!prints_colour_bands(print))
        return;
    const double             rod  = print.config().extruder_clearance_height_to_rod.value;
    Nonplanar::HeadEnvelope head = Nonplanar::resolve_full_head_envelope(print.config());
    Nonplanar::HeadBox      gantry;
    gantry.min         = Vec3d(0., -20., rod);
    gantry.max         = Vec3d(0., 20., rod + 100.);
    gantry.infinite_x  = true;
    head.tip_allowance = {};
    head.boxes.emplace_back(gantry);
    const MaterialColumns::PreparedHead prepared = MaterialColumns::prepare(head);

    BoundingBoxf area;
    for (size_t i = 0; i < result.moves.size(); ++i)
        area.merge(Vec2d(result.moves[i].position.head<2>().cast<double>()));
    area.offset(2.);
    MaterialColumns printed(area, 0.25);
    double          tolerance = 0.;
    for (const PrintObject *object : print.objects())
        tolerance = std::max(tolerance, 0.5 * object->config().layer_height.value + 0.05);

    size_t contacts = 0, last = 0;
    float  highest  = 0.f;
    for (size_t i = 1; i < result.moves.size(); ++i) {
        const auto &move = result.moves[i];
        if (move.timing_only)
            continue;
        const Vec3d from = result.moves[last].position.cast<double>(), to = move.position.cast<double>();
        const float z    = result.state(move).print_z;
        last             = i;
        highest          = std::max(highest, z);
        const bool extrudes = move.type == EMoveType::Extrude && move.width > 0.f, below = z < highest - EPSILON;
        const int  steps    = extrudes || below ? std::max(1, int(std::ceil((to - from).norm() / 0.25))) : 0;
        bool       touches  = false;
        for (int step = 0; step < steps; ++step) {
            const Vec3d a = from + (to - from) * double(step) / steps, b = from + (to - from) * double(step + 1) / steps;
            touches = touches || (below && printed.swept_clearance(a, b, prepared, -tolerance) < -tolerance);
            if (extrudes)
                printed.deposit(a, b, move.width);
        }
        contacts += touches;
    }
    if (contacts > 0)
        refuse_colour_bands(print, Slic3r::format(_u8L("%1% moves would hit a taller part."), contacts));
}

static double gap_between(const Polygon &a, const Polygon &b)
{
    if (a.points.size() < 3 || b.points.size() < 3 || !intersection(Polygons{ a }, Polygons{ b }).empty())
        return 0.;
    double gap = std::numeric_limits<double>::max();
    for (const auto &[from, to] : { std::pair(&a, &b), std::pair(&b, &a) })
        for (const Line &line : to->lines())
            for (const Point &point : from->points)
                gap = std::min(gap, line.distance_to(point));
    return unscale<double>(gap);
}

static double clear_height(const Nonplanar::HeadEnvelope &head, const PrintConfig &config, double gap)
{
    constexpr double unmeasured = 1., deepest = 3.;
    double height = std::min({ deepest + head.margin + unmeasured, config.extruder_clearance_height_to_rod.value, config.extruder_clearance_height_to_lid.value });
    for (const Nonplanar::HeadBox &box : head.boxes) {
        const double reach = std::hypot(std::max(std::abs(box.min.x()), std::abs(box.max.x())), std::max(std::abs(box.min.y()), std::abs(box.max.y())));
        if (box.infinite_x || box.infinite_y || reach + head.lateral_margin + unmeasured > gap)
            height = std::min(height, box.min.z());
    }
    return height - head.margin - unmeasured;
}

static Polygon outline(const PrintObject &object)
{
    Points hull;
    auto   add = [&hull](const ExtrusionEntityCollection &paths) {
        paths.collect_points(hull);
        if (hull.size() > 10000)
            hull = Geometry::convex_hull(std::move(hull)).points;
    };
    for (const Layer *layer : object.layers())
        for (const LayerRegion *layerm : layer->regions()) {
            add(layerm->perimeters);
            add(layerm->fills);
        }
    for (const SupportLayer *layer : object.support_layers())
        add(layer->support_fills);
    if (hull.size() < 3)
        return Polygon();
    const Polygons grown = offset(Geometry::convex_hull(std::move(hull)), float(scale_(object.print()->config().nozzle_diameter.get_at(0))));
    return grown.empty() ? Polygon() : grown.front();
}

void keep_loaded_filament_first(const Print &print, std::vector<LayerTools> &layers)
{
    if (!has_bands(print, layers))
        return;
    for (size_t i = 1; i < layers.size(); ++i) {
        std::vector<unsigned int> &filaments = layers[i].extruders;
        if (layers[i - 1].extruders.empty() || std::any_of(print.objects().begin(), print.objects().end(), [&](const PrintObject *object) {
                return curved(*object, object->get_layer_at_printz(layers[i].print_z, EPSILON)); }))
            continue;
        const auto loaded = std::find(filaments.begin(), filaments.end(), layers[i - 1].extruders.back());
        if (loaded != filaments.end())
            std::rotate(filaments.begin(), loaded, loaded + 1);
    }
}

bool gather_colour_bands(const Print &print, ToolOrdering &ordering, const Polygon &tower)
{
    std::vector<LayerTools> &layers = ordering.layer_tools();
    if (!colour_bands_enabled(print) || ordering.all_extruders().size() < 2 || layers.size() < 3)
        return false;

    const Nonplanar::HeadEnvelope head  = Nonplanar::resolve_full_head_envelope(print.config());
    const size_t                  count = print.objects().size();
    std::vector<std::vector<Polygon>> outlines(count);
    for (size_t i = 0; i < count; ++i) {
        const Polygon own = outline(*print.objects()[i]);
        for (const PrintInstance &instance : print.objects()[i]->instances()) {
            outlines[i].emplace_back(own);
            outlines[i].back().translate(instance.shift);
        }
    }
    auto clear_between = [&head, &print](const std::vector<Polygon> &a, const std::vector<Polygon> &b) {
        double gap = std::numeric_limits<double>::max();
        for (const Polygon &p : a)
            for (const Polygon &q : b)
                gap = std::min(gap, gap_between(p, q));
        return clear_height(head, print.config(), gap);
    };
    std::vector<std::vector<double>> clear(count, std::vector<double>(count, 0.));
    std::vector<double>              clear_of_tower(count, clear_height(head, print.config(), std::numeric_limits<double>::max()));
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < i; ++j)
            clear[i][j] = clear[j][i] = clear_between(outlines[i], outlines[j]);
        if (!tower.empty())
            clear_of_tower[i] = clear_between(outlines[i], { tower });
    }

    std::vector<std::vector<unsigned int>> filaments_at(layers.size());
    for (size_t k = 0; k < layers.size(); ++k) {
        const coordf_t             z         = layers[k].print_z;
        std::vector<unsigned int> &filaments = filaments_at[k];
        filaments.assign(count, no_filament);
        for (size_t i = 0; i < count; ++i) {
            const PrintObject  &object  = *print.objects()[i];
            const Layer        *layer   = object.get_layer_at_printz(z, EPSILON);
            const SupportLayer *support = object.get_support_layer_at_printz(z, EPSILON);
            filaments[i]                = own_filament(object, layer, support);
            if (filaments[i] == no_filament && support != nullptr && support->has_extrusions())
                filaments[i] = (unsigned int)(object.printing_region(0).config().outer_wall_filament_id.value);
        }
    }

    bool gathered = false;
    for (size_t first = 1; first < layers.size();) {
        const std::vector<unsigned int> &start = filaments_at[first];
        const unsigned int               loaded = layers[first - 1].extruders.empty() ? no_filament : layers[first - 1].extruders.back() + 1;
        const auto lead_object = std::find(start.begin(), start.end(), loaded);
        const unsigned int lead = lead_object != start.end() && loaded != no_filament ? loaded :
            *std::max_element(start.begin(), start.end(), [](unsigned int a, unsigned int b) { return (a == many_filaments ? 0 : a) < (b == many_filaments ? 0 : b); });
        std::vector<unsigned int> filaments(count, no_filament);
        size_t                    last = first;
        for (size_t k = first; k < layers.size(); ++k) {
            const std::vector<unsigned int> &now = filaments_at[k];
            bool   fits   = std::find(now.begin(), now.end(), lead) != now.end();
            double height = std::numeric_limits<double>::max();
            for (size_t i = 0; i < count && fits; ++i)
                if (now[i] != no_filament) {
                    fits         = now[i] != many_filaments && (filaments[i] == no_filament || filaments[i] == now[i]);
                    filaments[i] = now[i];
                }
            for (size_t i = 0; i < count && fits; ++i)
                if (filaments[i] != no_filament) {
                    height = std::min(height, clear_of_tower[i]);
                    for (size_t j = 0; j < i; ++j)
                        if (filaments[j] != no_filament && filaments[j] != filaments[i])
                            height = std::min(height, clear[i][j]);
                }
            if (!fits || layers[k].print_z - layers[first].print_z > height)
                break;
            const std::set<unsigned int> here(now.begin(), now.end());
            if (std::all_of(filaments.begin(), filaments.end(), [&here](unsigned int filament) { return filament == no_filament || here.count(filament) > 0; }))
                last = k;
        }

        std::set<unsigned int> colours;
        for (size_t k = first; k <= last; ++k)
            for (unsigned int filament : filaments_at[k])
                colours.insert(filament);
        colours.erase(no_filament);
        if (last == first || colours.size() < 2) {
            ++first;
            continue;
        }

        colours.erase(lead);
        unsigned int closing = *colours.rbegin();
        if (last + 1 < layers.size()) {
            const std::vector<unsigned int> &next = filaments_at[last + 1];
            for (unsigned int filament : colours)
                if (std::find(next.begin(), next.end(), filament) != next.end())
                    closing = filament;
        }
        colours.erase(closing);
        for (size_t k = first; k <= last; ++k) {
            LayerTools plain(layers[k].print_z);
            plain.has_object  = layers[k].has_object;
            plain.has_support = layers[k].has_support;
            plain.has_skirt   = layers[k].has_skirt;
            plain.extruders   = { lead - 1 };
            layers[k]         = std::move(plain);
        }
        for (unsigned int filament : colours)
            layers[last].extruders.emplace_back(filament - 1);
        layers[last].extruders.emplace_back(closing - 1);
        gathered = true;
        first    = last + 1;
    }
    return gathered;
}

} // namespace Slic3r
