#include "InterfaceSwaps.hpp"

#include "ClipperUtils.hpp"
#include "Fill/FillBase.hpp"
#include "Layer.hpp"
#include "Print.hpp"
#include "Support/SupportParameters.hpp"

#include <atomic>
#include <tbb/parallel_for.h>

namespace Slic3r {

namespace {

constexpr double FlatWidth    = 2.;
constexpr double FlatArea     = 20.;
constexpr double PlainSpacing = 0.5;

struct Contact
{
    double     bottom = 0.;
    double     top    = 0.;
    size_t     rests  = 0;
    ExPolygons area;
};

template<typename Fn> void each_path(ExtrusionEntity &entity, const Fn &fn)
{
    if (auto *collection = dynamic_cast<ExtrusionEntityCollection *>(&entity))
        for (ExtrusionEntity *child : collection->entities)
            each_path(*child, fn);
    else if (auto *loop = dynamic_cast<ExtrusionLoop *>(&entity))
        for (ExtrusionPath &path : loop->paths)
            fn(path);
    else if (auto *multi = dynamic_cast<ExtrusionMultiPath *>(&entity))
        for (ExtrusionPath &path : multi->paths)
            fn(path);
    else if (auto *path = dynamic_cast<ExtrusionPath *>(&entity))
        fn(*path);
}

ExPolygons interface_cover(SupportLayer &layer, double spacing)
{
    Polygons beads;
    each_path(layer.support_fills, [&](ExtrusionPath &path) {
        if (path.role() == erSupportMaterialInterface)
            path.polygons_covered_by_width(beads, float(SCALED_EPSILON));
    });
    return beads.empty() ? ExPolygons() : closing_ex(beads, float(scale_(0.6 * spacing)));
}

double flat_area(const ExPolygons &polygons)
{
    double sum = 0.;
    for (const ExPolygon &polygon : polygons)
        sum += polygon.area();
    return sum * SCALING_FACTOR * SCALING_FACTOR;
}

} // namespace

FlatInterface flat_interface(const PrintObject &object)
{
    const PrintObjectConfig &config    = object.config();
    const int                interface = config.support_interface_filament.value;
    const auto               body      = object.object_extruders();
    if (!config.support_interface_flat_only.value || !object.has_support() || interface == 0 || interface == config.support_filament.value ||
        (body.size() == 1 && int(body.front()) == interface - 1) || config.support_interface_top_layers.value == 0 ||
        config.support_style.value == smsNative || object.print()->config().belt_printer.value)
        return FlatInterface::Off;
    const SlicingParameters &slicing = object.slicing_parameters();
    if (slicing.gap_support_object < 0.25 * slicing.layer_height &&
        (config.thick_bridges.value || (slicing.raft_layers() > 0 && config.support_interface_spacing.value < PlainSpacing)))
        return FlatInterface::Off;
    return slicing.gap_support_object < 0.25 * slicing.layer_height ? FlatInterface::Fill :
           slicing.gap_support_object > 0.75 * slicing.layer_height ? FlatInterface::Keep : FlatInterface::Off;
}

bool takes_flat_interface(const ExPolygon &underside)
{
    return flat_area(opening_ex(ExPolygons{ underside }, float(scale_(0.5 * FlatWidth)))) >= FlatArea;
}

bool has_thin_slot(const PrintObject &object)
{
    const auto       &layers = object.layers();
    std::atomic<bool> found{ false };
    tbb::parallel_for(size_t(1), layers.size(), [&](size_t i) {
        if (found)
            return;
        const ExPolygons flat = opening_ex(diff_ex(layers[i]->lslices, layers[i - 1]->lslices), float(scale_(0.5 * FlatWidth)));
        if (flat_area(flat) < FlatArea)
            return;
        ExPolygons under = i < 3 ? flat : intersection_ex(flat, layers[i - 2]->lslices);
        if (i >= 3)
            append(under, intersection_ex(flat, layers[i - 3]->lslices));
        if (flat_area(under) >= FlatArea)
            found = true;
    });
    return found;
}

PlainSupport::PlainSupport(PrintObjectConfig &config, SlicingParameters &slicing) :
    m_config(config), m_slicing(slicing), m_filament(config.support_interface_filament.value), m_spacing(config.support_interface_spacing.value),
    m_bottom_spacing(config.support_bottom_interface_spacing.value), m_top_distance(config.support_top_z_distance.value),
    m_bottom_distance(config.support_bottom_z_distance.value), m_top_gap(slicing.gap_support_object), m_bottom_gap(slicing.gap_object_support),
    m_zero_top(slicing.zero_gap_interface_top), m_zero_bottom(slicing.zero_gap_interface_bottom), m_strips(config.support_strips.value)
{
    config.support_strips.value                   = false;
    config.support_interface_filament.value       = config.support_filament.value;
    config.support_interface_spacing.value        = std::max(m_spacing, PlainSpacing);
    config.support_bottom_interface_spacing.value = std::max(m_bottom_spacing, PlainSpacing);
    config.support_top_z_distance.value           = slicing.layer_height;
    config.support_bottom_z_distance.value        = std::max(m_bottom_distance, slicing.layer_height);
    slicing.zero_gap_interface_top                = false;
    slicing.zero_gap_interface_bottom             = false;
    slicing.gap_support_object                    = slicing.layer_height;
    slicing.gap_object_support                    = std::max(m_bottom_gap, slicing.layer_height);
}

PlainSupport::~PlainSupport()
{
    m_config.support_strips.value                   = m_strips;
    m_config.support_interface_filament.value       = m_filament;
    m_config.support_interface_spacing.value        = m_spacing;
    m_config.support_bottom_interface_spacing.value = m_bottom_spacing;
    m_config.support_top_z_distance.value           = m_top_distance;
    m_config.support_bottom_z_distance.value        = m_bottom_distance;
    m_slicing.zero_gap_interface_top                = m_zero_top;
    m_slicing.zero_gap_interface_bottom             = m_zero_bottom;
    m_slicing.gap_support_object                    = m_top_gap;
    m_slicing.gap_object_support                    = m_bottom_gap;
}

void lay_flat_interface(PrintObject &object, FlatInterface mode)
{
    const auto  &layers   = object.layers();
    auto        &supports = object.support_layers();
    const size_t raft     = object.slicing_parameters().raft_layers();
    if (layers.empty() || supports.size() <= raft)
        return;

    const SupportParameters params(object);
    const double            height       = object.slicing_parameters().layer_height;
    const double            near_z       = 0.25 * height;
    const double            thick        = object.config().thick_bridges.value ? params.support_material_interface_flow.nozzle_diameter() : 0.;
    const double            reach        = std::max(1.5 * height, object.slicing_parameters().gap_support_object + 0.5 * height) + thick + EPSILON;
    const double            spacing      = std::max(object.config().support_interface_spacing.value, PlainSpacing);
    const float             bead         = 0.5f * float(params.support_material_interface_flow.scaled_width());
    const size_t            special      = params.num_top_interface_layers_only();

    std::vector<Contact> tops(layers.size()), feet(layers.size());
    auto                 rest = [&](const ExPolygons &facing, const ExPolygons &beside, SupportLayer &support, Contact &contact) {
        const ExPolygons bare = diff_ex(facing, beside);
        const ExPolygons flat = opening_ex(bare, float(scale_(0.5 * FlatWidth)));
        if (flat.empty())
            return;
        const ExPolygons cover = interface_cover(support, spacing);
        if (flat_area(flat) >= FlatArea && !intersection_ex(flat, cover).empty())
            contact.area = opening_ex(diff_ex(intersection_ex(offset_ex(bare, bead), cover), offset_ex(beside, float(scale_(params.gap_xy)))), 0.9f * bead);
    };
    tbb::parallel_for(size_t(0), layers.size(), [&](size_t i) {
        if (object.print()->canceled())
            return;
        const double z = layers[i]->print_z;
        for (size_t s = supports.size(); i + 1 < layers.size() && tops[i].area.empty() && s-- > raft;) {
            const double top = supports[s]->print_z;
            if (top < z - reach)
                break;
            if (top < z - near_z) {
                tops[i] = { top, z, s, {} };
                rest(layers[i + 1]->lslices, layers[i]->lslices, *supports[s], tops[i]);
            }
        }
        for (size_t s = raft; params.num_bottom_interface_layers > 0 && feet[i].area.empty() && s < supports.size(); ++s) {
            const double bottom = supports[s]->print_z - supports[s]->height;
            if (bottom > z + reach)
                break;
            if (bottom > z + near_z) {
                feet[i] = { z, bottom, s, {} };
                rest(layers[i]->lslices, i + 1 < layers.size() ? layers[i + 1]->lslices : ExPolygons(), *supports[s], feet[i]);
            }
        }
    });

    std::vector<bool> keep(supports.size(), false);
    const size_t      under = mode == FlatInterface::Keep ? special : special - 1;
    for (const Contact &contact : tops)
        for (size_t t = 0; !contact.area.empty() && t < under && contact.rests >= raft + t; ++t)
            keep[contact.rests - t] = true;
    if (mode == FlatInterface::Keep)
        for (const Contact &contact : feet)
            if (!contact.area.empty())
                keep[contact.rests] = true;
    for (size_t s = raft; s < supports.size(); ++s)
        if (!keep[s])
            each_path(supports[s]->support_fills, [](ExtrusionPath &path) {
                if (path.role() == erSupportMaterialInterface)
                    path.set_extrusion_role(erSupportMaterial);
            });
    if (mode == FlatInterface::Keep)
        return;

    const BoundingBox box  = get_extents(layers.front()->lslices);
    const auto        type = supports.back()->support_type;
    tops.insert(tops.end(), std::make_move_iterator(feet.begin()), std::make_move_iterator(feet.end()));
    for (Contact &contact : tops) {
        if (contact.area.empty())
            continue;
        auto at = std::lower_bound(supports.begin(), supports.end(), contact.top, [](const SupportLayer *layer, double z) { return layer->print_z < z - EPSILON; });
        if (at == supports.end() || (*at)->print_z > contact.top + EPSILON) {
            at = object.insert_support_layer(at, size_t(-1), 0, contact.top - contact.bottom, contact.top, 0.5 * (contact.top + contact.bottom));
            (*at)->support_type = type;
        }
        SupportLayer         &layer = **at;
        const Flow            flow  = params.support_material_interface_flow.with_height(float(contact.top - contact.bottom));
        std::unique_ptr<Fill> filler(Fill::new_from_type(ipRectilinear));
        FillParams            fill;
        fill.density            = float(params.top_interface_density);
        fill.dont_adjust        = true;
        filler->set_bounding_box(box);
        filler->angle           = params.support_interface_angle(0) + float(M_PI_2);
        filler->spacing         = flow.spacing();
        filler->link_max_length = coord_t(scale_(3. * filler->spacing / fill.density));
        for (const ExPolygon &island : contact.area) {
            Surface   surface(stInternal, island);
            Polylines lines;
            try {
                lines = filler->fill_surface(&surface, fill);
            } catch (InfillFailedException &) {
            }
            extrusion_entities_append_paths(layer.support_fills.entities, std::move(lines), erSupportMaterialInterface, flow.mm3_per_mm(), flow.width(), flow.height());
        }
        layer.support_islands = union_ex(layer.support_islands, contact.area);
    }
}

} // namespace Slic3r
